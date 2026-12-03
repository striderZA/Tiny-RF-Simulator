#!/usr/bin/env python3
"""Generate per-part <part>.json library definitions for the rf-component-library repo.

Usage:
    python gen_library_json.py --repo <data-repo-root> [--check]

Reads <root>/team-library.json (category->type map, per-part overrides) and
writes one <part>.json inside every mapped category's part directory.
Deterministic output: fixed key order, 2-space indent, trailing newline.
--check re-generates in memory and exits 1 on any difference.
"""
import argparse
import json
import math
import pathlib
import re
import sys

COL_MAP = [("NF", "NF_dB"), ("OIP3", "OIP3_dBm"),
           ("OIP2", "OIP2_dBm"), ("OP1dB", "OP1dB_dBm")]


def load_config(repo: pathlib.Path) -> dict:
    path = repo / "team-library.json"
    with path.open(encoding="utf-8") as f:
        return json.load(f)


def read_touchstone_header(path: pathlib.Path):
    """Return (num_ports, ref_impedance) from the # option line; None if absent.

    Port count comes from a full 1+2N^2 data line (continuation lines of
    multi-row Touchstone rows are shorter and give nothing).
    """
    n = None
    r = 50.0
    acc = []  # numeric fields accumulated toward one full 1+2N^2 point
    with path.open(encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if s and not s.startswith("!") and not s.startswith("#"):
                acc.extend(s.split())
                if len(acc) >= 5 and len(acc) % 2 == 1:
                    n = ports_from_columns(acc)
                    if n and len(acc) == 1 + 2 * n * n:
                        acc = []  # complete point consumed; next point starts fresh
                        continue
                    n = None
            if s.startswith("#"):
                m = re.match(r"^#\s*\S+\s+S\s+(?:DB|MA|RI)\s+R\s+([\d.]+)", s, re.I)
                if m:
                    # ports are not in the option line; count data columns instead
                    r = float(m.group(1))
    return (n, r) if n else None


def ports_from_columns(fields):
    """1 + 2*N^2 columns on a one-row line -> N."""
    if not fields:
        return None
    k = len(fields) - 1
    if k <= 0 or k % 2:
        return None
    n2 = k // 2
    n = int(math.isqrt(n2))
    return n if n * n == n2 else None


def read_s21_db(path: pathlib.Path, num_ports: int):
    """Return sorted [(freq_Hz?, S21_dB)] rows for the forward transmission parameter.

    The dB value follows the file's own parameter order: 2-port Touchstone pairs
    read S11, S21, S12, S22 (pair index 1), N>2 ports read row-major (pair
    index N). Frequencies are returned in file units — scale by the caller.
    """
    pair_idx = 1 if num_ports == 2 else num_ports
    per_point = 1 + 2 * num_ports * num_ports
    rows = []
    acc = []
    with path.open(encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if not s or s.startswith("!") or s.startswith("#"):
                continue
            acc.extend(s.split())
            while len(acc) >= per_point:
                point, acc = acc[:per_point], acc[per_point:]
                try:
                    freq = float(point[0])
                    db = float(point[1 + 2 * pair_idx])
                except ValueError:
                    continue
                rows.append((freq, db))
    return rows


def classify_filter(rows):
    """Return (filter_type, cutoff_Hz or None, note) from S21(dB) vs freq (assumed Hz rows)."""
    if not rows:
        return (None, None, "no data rows")
    rows.sort()
    lo, hi = rows[0][0], rows[-1][0]
    pass_start = next((f for f, d in rows if d > -3.0), None)
    pass_end = next((f for f, d in reversed(rows) if d > -3.0), None)
    if pass_start is None:
        return (None, None, "no 3 dB passband found")
    # "band present below the passband" = there are rows below it and they fall
    # at least 20 dB; no rows below (or all in-band) means the passband reaches DC.
    lowband = any(d < -20.0 for f, d in rows if f < pass_start)
    highband = any(d < -20.0 for f, d in rows if f > pass_end)
    if lowband and highband:
        return ("BPF", (pass_start, pass_end), None)
    if not lowband and not highband:
        return (None, None, f"no rejection on either side (rows {lo:g}..{hi:g})")
    if not lowband:
        return ("LPF", (pass_end, pass_end), None)
    return ("HPF", (pass_start, pass_start), None)


def parse_ampf(path: pathlib.Path):
    """Parse Cadence RF Component Creator ampf table.

    Returns list of blocks {cond_T: verbatim-token, rows: [(freq_GHz, NF, OIP3, OIP2, OP1dB)]}
    or None if the header/table does not match the expected format.
    """
    blocks = []
    current = None
    header_ok = False
    with path.open(encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if not s:
                continue
            if s.lower().startswith("var t="):
                current = {"cond_T": s.split("=", 1)[1].strip(),
                           "rows": []}
                blocks.append(current)
                continue
            if s.startswith("FREQ"):
                if not re.match(r"^FREQ\(,GHz\)\s+NF\(,dB\)\s+OIP3\(,dBm\)\s+OIP2\(,dBm\)\s+OP1dB\(,dBm\)\s*$", s):
                    return None
                header_ok = True
                continue
            if current is None or not header_ok:
                continue
            parts = s.split()
            if len(parts) != 5:
                return None
            try:
                vals = [float(p) for p in parts]
            except ValueError:
                return None
            current["rows"].append(tuple(vals))
    if not header_ok or not all(b["rows"] for b in blocks):
        return None
    return blocks


def fmt(v: float) -> str:
    if math.isnan(v):
        return "NaN"
    if v == int(v):
        return f"{v:.1f}"
    return f"{v:g}"


def write_ampf_v1(repo: pathlib.Path, part_dir: pathlib.Path, part_number: str, blocks):
    out = part_dir / f"{part_dir.name.lower()}_ampf_v1.txt"
    lines = ["# amp-f v1",
             f"DEVICE {part_number} FREQ_UNITS=GHz",
             "# COLUMNS: NF_dB OIP3_dBm OIP2_dBm OP1dB_dBm"]
    for b in blocks:
        lines.append(f"COND T={b['cond_T']}")
        lines.append("BEGIN")
        for freq, nf, oip3, oip2, p1db in b["rows"]:
            lines.append(f"{fmt(freq)} {fmt(nf)} {fmt(oip3)} {fmt(oip2)} {fmt(p1db)}")
        lines.append("END")
    if not out.exists() or out.read_text(encoding="utf-8") != "\n".join(lines) + "\n":
        out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return out.name


def cond_value(token: str) -> float:
    try:
        return float(token)
    except ValueError:
        return float("nan")


def default_block(blocks, override):
    if override is not None:
        return override
    best = min(blocks, key=lambda b: abs(cond_value(b["cond_T"]) - 25.0))
    return {"T": cond_value(best["cond_T"])}


def emit(repo: pathlib.Path, config: dict, category: str, part: pathlib.Path, report: list,
         warned: set = None):
    part_name = part.name
    if warned is None:
        warned = set()
    key = f"{category}/{part_name}"
    overrides = config.get("parts", {}).get(key, {})
    if overrides.get("emit") is False:
        report.append(f"SKIP  {key}: {overrides.get('reason', 'emit disabled')}")
        return None
    ptype = config.get("category_types", {}).get(category)
    if not ptype:
        if f"WARN  {category}/" not in warned:
            warned.add(f"WARN  {category}/")
            report.append(f"WARN  {category}/: no category_types mapping; no JSON emitted")
        return None

    files = overrides.get("files")
    if files is None:
        files = sorted(p.name for p in part.iterdir()
                       if p.is_file() and re.match(r"\.(s\d?p)$", p.suffix, re.I))
    existing = {p.name.lower(): p.name for p in part.iterdir() if p.is_file()}
    missing = [f for f in files if f.lower() not in existing]
    if missing:
        report.append(f"ERROR {key}: files not found: {missing}")
        return None

    default_file = overrides.get("default_file")
    if not default_file:
        plus = [f for f in files if re.search(r"plus25", f, re.I)]
        default_file = sorted(plus)[0] if plus else sorted(files)[0]

    notes = overrides.get("notes", "")
    sparam_ref = None
    for f in files:
        hdr = read_touchstone_header(part / f)
        if hdr:
            sparam_ref = hdr
            break
    if not sparam_ref:
        report.append(f"ERROR {key}: no parseable Touchstone header")
        return None
    num_ports, ref = sparam_ref
    extra_notes = []
    if abs(ref - 50.0) > 1e-9:
        extra_notes.append(f"reference impedance {ref:g} ohm (renormalised on load)")

    parameters = dict(overrides.get("parameters", {}))
    data_files = []
    ampf_path = part / f"{part_name}_ampf.txt"
    if ptype == "amplifier" and ampf_path.exists():
        blocks = parse_ampf(ampf_path)
        if blocks:
            converted = write_ampf_v1(repo, part, overrides.get("part_number", part_name.upper()), blocks)
            block_sel = default_block(blocks, overrides.get("ampf_block"))
            parameters.setdefault("ampf_filepath", converted)
            parameters.setdefault("ampf_block", block_sel)
        else:
            extra_notes.append("ampf file present but unparseable; converted intercepts omitted")

    if ptype == "filter":
        rows = read_s21_db(part / default_file, num_ports)
        ftype, cutoff, why = classify_filter(rows)
        if ftype is None:
            report.append(f"WARN  {key}: no filter classification ({why}); no JSON emitted")
            return None
        parameters.setdefault("filter_type", ftype)
        if ftype in ("LPF", "HPF"):
            parameters.setdefault("fc_low_Hz", cutoff[0])
            parameters.setdefault("fc_high_Hz", cutoff[0])
        else:
            parameters.setdefault("fc_low_Hz", cutoff[0])
            parameters.setdefault("fc_high_Hz", cutoff[1])
        extra_notes.append(f"classified {ftype} from {default_file} (3 dB crossing)")

    if ptype == "amplifier":
        for key_p, default_v in (("gain_dB", None), ("nf_dB", None), ("oip2_dBm", None),
                                 ("oip3_dBm", None), ("p1db_dBm", None)):
            if key_p not in parameters:
                report.append(f"WARN  {key}: missing amplifier scalar {key_p}; no JSON emitted")
                return None

    variants = [f for f in files if f != default_file]
    other = f" Other measured variants: {', '.join(variants)}." if variants else ""
    note = f"Generated from {category}/{part_name} by gen_library_json.py." + \
           (f" {extra_notes and ' '.join(extra_notes)}" if extra_notes else "") + other
    if notes:
        note = notes + " " + note

    doc = {
        "schema_version": 2,
        "type": ptype,
        "part_number": overrides.get("part_number", part_name.upper()),
        "manufacturer": overrides.get("manufacturer",
                                      config.get("defaults", {}).get("manufacturer", {}).get(category, "")),
        "description": overrides.get("description", ""),
        "parameters": parameters,
        "data_files": [{"type": "s_parameters", "path": default_file}],
        "notes": note.strip(),
    }
    return doc


def render(doc: dict) -> str:
    return json.dumps(doc, indent=2, ensure_ascii=False) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    repo = pathlib.Path(args.repo)
    config = load_config(repo)
    report = []
    warned = set()
    changed = 0
    for category in sorted(p.name for p in repo.iterdir()
                           if p.is_dir() and not p.name.startswith(".")):
        cat_dir = repo / category
        for part in sorted(cat_dir.iterdir()):
            if not part.is_dir() or part.name == "src":
                continue
            doc = emit(repo, config, category, part, report, warned)
            if doc is None:
                continue
            out = part / f"{part.name}.json"
            if args.check:
                if not out.exists() or out.read_text(encoding="utf-8") != render(doc):
                    report.append(f"CHECK-FAIL {out}")
                    changed += 1
            elif out.read_text(encoding="utf-8") != render(doc) if out.exists() else True:
                out.write_text(render(doc), encoding="utf-8")
                changed += 1
    for line in report:
        print(line, file=sys.stderr)
    if args.check and changed:
        print(f"{changed} file(s) differ", file=sys.stderr)
        return 1
    print(f"{'checked' if args.check else 'wrote'} {changed} definition(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
