#!/usr/bin/env python3
"""Paired, interleaved A/B timing of MixerEngine builds (TRS-116).

Each measured round runs every configuration against both executables, with the
A/B order shuffled per configuration and round (seeded), so drift and thermal
or scheduler effects hit both sides equally. Warm-up rounds are discarded. The
per-run figure is the median of the in-process repetitions (mixer_bench.cpp),
and the paired per-round ratio B/A - 1 is the unit of inference.

Run an A/A control by passing the same tree twice under two labels (e.g. the
base build and an identical copy of it). Its ratio distribution is the noise
floor: a difference counts only when its bootstrap 95% CI excludes zero and its
median exceeds the 95th percentile of |A/A ratio| for the same configuration.

Subcommands:
  run      --a LABEL=EXE --b LABEL=EXE --out DIR [options]   writes DIR/raw.csv
  analyze  --raw DIR/raw.csv [--aa DIR/raw.csv] --out DIR     writes DIR/summary.md
"""
import argparse
import csv
import os
import random
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
DOMAINS = ["real", "complex"]
TONES = [1, 16]
LOS = ["aligned", "half"]
STAGES = [1, 2]
KV = re.compile(r"(\w+)=([^\s]+)")
METRICS = ["median_ns", "min_ns", "max_ns", "cv_pct", "allocs_total", "frees_total",
           "bytes_total", "allocs_per_iter", "bytes_per_iter", "cxx_allocs", "c_allocs",
           "peak_ws_MB", "out_tones", "out_bins", "checksum"]


def configs(modes):
    for mode in modes:
        for d in DOMAINS:
            for t in TONES:
                for lo in LOS:
                    for s in STAGES:
                        yield (d, t, lo, mode, s)


def run_one(exe, cfg, reps, warm, iters, cpu):
    d, t, lo, mode, s = cfg
    env = dict(os.environ, MIXER_BENCH_CPU=str(cpu))
    out = subprocess.run([exe, d, str(t), lo, mode, str(s), str(reps), str(iters), str(warm)],
                         capture_output=True, text=True, env=env, check=True).stdout.strip()
    return {k: v for k, v in KV.findall(out)}


def cmd_run(a):
    (la, pa), (lb, pb) = [x.split("=", 1) for x in (a.a, a.b)]
    modes = a.modes.split(",")
    rng = random.Random(a.seed)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    rows = []
    total_rounds = a.warmup_rounds + a.rounds
    cfgs = list(configs(modes))
    if a.only:
        want = tuple(int(x) if x.isdigit() else x for x in a.only.split(","))
        cfgs = [c for c in cfgs if c == want]
        if not cfgs:
            sys.exit(f"--only {a.only} matches no configuration")
    for rnd in range(total_rounds):
        measured = rnd >= a.warmup_rounds
        for cfg in cfgs:
            iters = a.clean_iters if cfg[3] == "clean" else a.dirty_iters
            order = [(la, pa), (lb, pb)]
            rng.shuffle(order)
            for label, exe in order:
                m = run_one(exe, cfg, a.reps, a.warm_reps, iters, a.cpu)
                if measured:
                    rows.append({"round": rnd - a.warmup_rounds, "label": label, "domain": cfg[0],
                                 "tones": cfg[1], "lo": cfg[2], "mode": cfg[3], "stages": cfg[4],
                                 "iters": iters, "order_first": order[0][0], **{k: m[k] for k in METRICS}})
        print(f"round {rnd + 1}/{total_rounds} done", file=sys.stderr, flush=True)
    raw = out / "raw.csv"
    with raw.open("w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    meta = out / "meta.txt"
    meta.write_text("\n".join([
        f"timestamp={time.strftime('%Y-%m-%d %H:%M:%S')}",
        f"A={la} {pa}", f"B={lb} {pb}", f"rounds={a.rounds} warmup_rounds={a.warmup_rounds}",
        f"reps={a.reps} warm_reps={a.warm_reps} clean_iters={a.clean_iters} dirty_iters={a.dirty_iters}",
        f"modes={','.join(modes)} seed={a.seed} cpu={a.cpu}", f"raw={raw}"]) + "\n")
    print(f"wrote {raw}", file=sys.stderr)


def bootstrap_median_ci(xs, n=10000, seed=12345):
    rng = random.Random(seed)
    meds = sorted(statistics.median(rng.choices(xs, k=len(xs))) for _ in range(n))
    return meds[int(0.025 * n)], meds[int(0.975 * n)]


def load(path):
    data = {}
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            key = (r["domain"], int(r["tones"]), r["lo"], r["mode"], int(r["stages"]))
            data.setdefault(key, {}).setdefault(r["label"], {})[int(r["round"])] = r
    return data


def paired_ratios(by_label, la, lb):
    ratios, a_med, b_med = [], [], []
    for rnd in sorted(by_label.get(la, {})):
        ra = by_label[la][rnd]; rb = by_label.get(lb, {}).get(rnd)
        if rb is None:
            continue
        a = float(ra["median_ns"]); b = float(rb["median_ns"])
        ratios.append((b - a) / a * 100.0); a_med.append(a); b_med.append(b)
    return ratios, a_med, b_med


def cmd_analyze(a):
    raw = load(a.raw)
    aa = load(a.aa) if a.aa else None
    labels = sorted({lab for k in raw for lab in raw[k]})
    la, lb = a.labels.split(",") if a.labels else labels[:2]
    lines = ["# Mixer A/B summary", "",
             f"A = `{la}`, B = `{lb}`. Ratio = B/A - 1 per measured round (paired, interleaved); "
             "each run value is the median of its timed repetitions.", ""]
    if aa:
        lines += ["A/A control: 95th percentile of absolute paired ratios, by configuration. "
                  "The CI and A/A p95 describe different properties; neither alone proves equivalence.", ""]
    lines += ["| Domain | Tones | LO | Mode | Stages | A median ns | B median ns | B vs A % | 95% CI of median % | A/A p95 abs % | Verdict | Allocs/iter A / B | Out tones A / B | Checksum equal |",
              "|---|---:|---|---|---:|---:|---:|---:|---|---:|---|---|---|---|---|"]
    for key in sorted(raw, key=lambda k: (k[3], DOMAINS.index(k[0]), k[1], LOS.index(k[2]), k[4])):
        d, t, lo, mode, s = key
        ratios, am, bm = paired_ratios(raw[key], la, lb)
        if not ratios:
            continue
        med_ratio = statistics.median(ratios)
        ci_lo, ci_hi = bootstrap_median_ci(ratios)
        noise_v = None
        if aa and key in aa:
            aa_b = next(lab for lab in {x for k in aa for x in aa[k]} if lab != la)
            aar, _, _ = paired_ratios(aa[key], la, aa_b)
            if aar:
                abs_sorted = sorted(abs(x) for x in aar)
                noise_v = abs_sorted[min(len(abs_sorted) - 1, int(0.95 * len(abs_sorted)))]
        sig = ci_lo > 0 or ci_hi < 0
        if noise_v is None:
            noise = "n/a"
        else:
            noise = f"{noise_v:.2f}"
        if len(ratios) < 5:
            verdict = "insufficient samples"
        elif noise_v is None:
            verdict = "CI excludes 0" if sig else "CI spans 0"
        else:
            verdict = "above A/A p95" if sig and abs(med_ratio) > noise_v else "below A/A p95"
        any_a = next(iter(raw[key][la].values()))
        any_b = next(iter(raw[key][lb].values()))
        allocs = f"{float(any_a['allocs_per_iter']):.6f} / {float(any_b['allocs_per_iter']):.6f}"
        tones = f"{any_a['out_tones']} / {any_b['out_tones']}"
        ck = "yes" if any_a["checksum"] == any_b["checksum"] else "no"
        lines.append(f"| {d} | {t} | {lo} | {mode} | {s} | {statistics.median(am):.3f} | {statistics.median(bm):.3f} | "
                     f"{med_ratio:+.3f} | [{ci_lo:+.3f}, {ci_hi:+.3f}] | {noise} | {verdict} | {allocs} | {tones} | {ck} |")
    Path(a.out).mkdir(parents=True, exist_ok=True)
    (Path(a.out) / "summary.md").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--a", required=True, help="LABEL=PATH to executable A (base)")
    r.add_argument("--b", required=True, help="LABEL=PATH to executable B (candidate)")
    r.add_argument("--out", required=True)
    r.add_argument("--rounds", type=int, default=15)
    r.add_argument("--warmup-rounds", type=int, default=2)
    r.add_argument("--modes", default="clean", help="clean, dirty or clean,dirty")
    r.add_argument("--reps", type=int, default=7, help="timed repetitions per run")
    r.add_argument("--warm-reps", type=int, default=2, help="untimed in-process warm-up repetitions")
    r.add_argument("--clean-iters", type=int, default=20_000_000)
    r.add_argument("--dirty-iters", type=int, default=200)
    r.add_argument("--seed", type=int, default=116)
    r.add_argument("--cpu", type=int, default=2)
    r.add_argument("--only", help="single config domain,tones,lo,mode,stages (e.g. complex,1,aligned,clean,1)")
    r.set_defaults(fn=cmd_run)
    z = sub.add_parser("analyze")
    z.add_argument("--raw", required=True)
    z.add_argument("--aa", help="raw.csv of the A/A control run")
    z.add_argument("--labels", help="A,B labels; default first two sorted")
    z.add_argument("--out", required=True)
    z.set_defaults(fn=cmd_analyze)
    a = p.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
