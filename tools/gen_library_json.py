#!/usr/bin/env python3
"""Generate per-part <part>.json library definitions for the rf-component-library repo.

Usage:
    python gen_library_json.py --repo <data-repo-root> [--check]
        [--skip-dir NAME]...

Reads <root>/team-library.json (category->type map, per-part overrides) and
writes one <part>.json inside every mapped category's part directory,
including a data_files[].metadata snapshot parsed from the default
Touchstone header and frequency grid. Deterministic output: fixed key
order, 2-space indent, trailing newline.
--check re-generates in memory and exits 1 on any difference (nothing is
written, including the converted ampf files). --skip-dir excludes a part
directory name from emission entirely (used for untracked in-flight work).
Every emitted file path (JSON and converted ampf) is printed to stdout, one
per line, so tooling can stage exactly the outputs; the summary goes to
stderr.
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


UNIT_SCALE = {"HZ": 1.0, "KHZ": 1e3, "MHZ": 1e6, "GHZ": 1e9}


def read_touchstone_header(path: pathlib.Path):
    """Return (freq_unit_scale_to_Hz, ref_impedance) from the # option line.

    Port count is NOT in the option line; callers take it from the filename
    extension (.s2p=2, .s3p=3, .s4p=4). Returns None if no option line.
    """
    r = None
    scale = None
    with path.open(encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if s.startswith("#"):
                m = re.match(
                    r"^#\s*(HZ|KHZ|MHZ|GHZ)\s+\S+\s+(DB|MA|RI)\s+R\s+([\d.]+)",
                    s, re.I)
                if m:
                    scale = UNIT_SCALE[m.group(1).upper()]
                    r = float(m.group(3))
    if scale is None:
        return None
    return (scale, r if r is not None else 50.0)


PORTS_FROM_EXT = {".s1p": 1, ".s2p": 2, ".s3p": 3, ".s4p": 4}
PROVENANCE_TAG = "RF Simulator provenance:"


def ports_of(path: pathlib.Path) -> int | None:
    """Port count from the filename extension; extensions match content repo-wide."""
    return PORTS_FROM_EXT.get(path.suffix.lower())


def _header_comment(line: str) -> str:
    """Text after a full-line Touchstone comment marker, trimmed; empty otherwise."""
    s = line.strip(" \t\r\n")
    if not s.startswith("!"):
        return ""
    return s[1:].strip(" \t")


def _header_value(text: str) -> str:
    text = text.strip(" \t")
    end = len(text)
    spaces = 0
    for i, ch in enumerate(text):
        if ch == "\t":
            end = i
            break
        if ch == " ":
            spaces += 1
            if spaces >= 2:
                end = i - 1 if i > 0 else 0
                break
        else:
            spaces = 0
    return text[:end].strip(" \t")


def _find_key_value(line: str, key: str):
    lowered = line.lower()
    start = 0
    while True:
        pos = lowered.find(key, start)
        if pos < 0:
            return None
        start = pos + 1
        if pos > 0 and line[pos - 1] not in " \t":
            continue
        rest = line[pos + len(key):]
        if not rest.startswith(":"):
            continue
        return _header_value(rest[1:])


def _parse_header_fields(comment: str, info: dict) -> None:
    line = comment.strip(" \t")
    if not line:
        return
    if not info["device"]:
        info["device"] = _find_key_value(line, "device") or _find_key_value(line, "model number") or ""
    if not info["description"]:
        info["description"] = _find_key_value(line, "description") or ""
    if not info["capture_date"]:
        info["capture_date"] = _find_key_value(line, "date") or ""
    if not info["instrument"] and ":" not in line and "," in line:
        fields = line.split(",")
        first = fields[0].strip(" \t")
        second = fields[1].strip(" \t") if len(fields) > 1 else ""
        if first and second:
            info["instrument"] = first + " " + second


def _canonical_origin(value: str) -> str:
    value = value.strip(" \t")
    if value in ("synthetic placeholder", "measured", "sourced", "calculated"):
        return value
    return "undeclared"


def _legacy_origin(comment: str) -> str:
    if comment == "This is a minimal synthetic file for demonstration purposes only":
        return "synthetic placeholder"
    if re.match(r"^S\d+P File: Measurements:", comment) or comment == (
        "Note: Analog Devices supplies this data as a sample of measured data for this product."
    ):
        return "measured"
    if comment.startswith("Synthesized "):
        return "calculated"
    return "undeclared"


def read_touchstone_metadata(path: pathlib.Path):
    """Return the library `data_files[].metadata` snapshot for a Touchstone file.

    Reads the option line, the leading header comments (provenance, instrument,
    device/model, description, capture date) and the frequency data extent.
    Mirrors the C++ Touchstone reader's origin rules so the JSON snapshot matches
    what the scanner parses; the file header stays authoritative on load.
    """
    ports = ports_of(path)
    if ports is None:
        return None
    per_point = 1 + 2 * ports * ports
    scale = None
    reference = 50.0
    header = {"instrument": "", "device": "", "description": "", "capture_date": ""}
    origin = "undeclared"
    has_explicit = False
    seen_data = False
    raw: list[float] = []
    with path.open(encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.rstrip("\r\n")
            if not seen_data:
                comment = _header_comment(s)
                if comment:
                    _parse_header_fields(comment, header)
                    if comment.startswith(PROVENANCE_TAG):
                        parsed = _canonical_origin(comment[len(PROVENANCE_TAG):])
                        origin = parsed if (not has_explicit or origin == parsed) else "undeclared"
                        has_explicit = True
                    elif not has_explicit and origin != "synthetic placeholder":
                        legacy = _legacy_origin(comment)
                        if origin == "undeclared" or legacy == "synthetic placeholder":
                            origin = legacy
            body = s.split("!", 1)[0].strip()
            if not body or body.startswith("["):
                continue
            if body.startswith("#"):
                tokens = [t.lower() for t in body.split()[1:]]
                i = 0
                while i < len(tokens):
                    token = tokens[i]
                    if token in ("hz", "khz", "mhz", "ghz"):
                        scale = UNIT_SCALE[token.upper()]
                    elif token == "r" and i + 1 < len(tokens):
                        try:
                            reference = float(tokens[i + 1])
                            i += 1
                        except ValueError:
                            pass
                    i += 1
                continue
            try:
                values = [float(t) for t in body.split()]
            except ValueError:
                continue
            raw.extend(values)
            seen_data = True
    if scale is None or len(raw) < per_point:
        return None
    points = len(raw) // per_point
    first = raw[0] * scale
    last = raw[(points - 1) * per_point] * scale
    metadata = {
        "frequency_range_Hz": [first, last],
        "num_ports": ports,
        "reference_impedance_ohm": reference,
        "provenance": origin,
        "points": points,
    }
    for key in ("instrument", "device", "description", "capture_date"):
        if header[key]:
            metadata[key] = header[key]
    return metadata


def read_s21_db(path: pathlib.Path, num_ports: int):
    """Return sorted [(freq_Hz, S21_dB)] rows for the forward transmission parameter.

    The dB value follows the file's own parameter order: 2-port Touchstone pairs
    read S11, S21, S12, S22 (pair index 1), N>2 ports read row-major (pair
    index N). Frequencies are scaled to Hz using the option-line unit token.
    """
    pair_idx = 1 if num_ports == 2 else num_ports
    per_point = 1 + 2 * num_ports * num_ports
    hdr = read_touchstone_header(path)
    if hdr is None:
        return []
    unit_scale, _ = hdr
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
                    freq = float(point[0]) * unit_scale
                    db = float(point[1 + 2 * pair_idx])
                except ValueError:
                    continue
                rows.append((freq, db))
    return rows


def classify_filter(rows, part_number: str = ""):
    """Return (filter_type, cutoff_Hz or None, note) from S21(dB) vs freq (Hz rows).

    The vendor catalog prefix is authoritative for the type; the S21 shape is
    a warning-only cross-check. Cutoffs are the max(S21)-3 dB crossings of
    the measured trace (relative to the passband peak, so insertion loss
    does not shift them).
    """
    if not rows:
        return (None, None, "no data rows")
    prefix_type = None
    pn = part_number.upper()
    for prefix, ftype in (("MFLP", "LPF"), ("LFCN", "LPF"), ("LFCG", "LPF"),
                          ("MFHP", "HPF"), ("RHPF", "HPF"), ("RHP", "HPF"),
                          ("MFBP", "BPF")):
        if pn.startswith(prefix):
            prefix_type = ftype
            break
    if pn.startswith(("H2G46", "L2G46")):
        prefix_type = None  # Marki P/N does not encode the type; measured shape decides

    rows.sort()
    peak = max(d for _, d in rows)
    thresh = peak - 3.0
    pass_start = next((f for f, d in rows if d > thresh), None)
    pass_end = next((f for f, d in reversed(rows) if d > thresh), None)
    if pass_start is None:
        return (None, None, "no 3 dB passband found")
    # "band present below the passband" = there are rows below it and they fall
    # at least 20 dB below the peak; no rows below (or all in-band) means the
    # passband reaches DC.
    lowband = any(d < peak - 20.0 for f, d in rows if f < pass_start)
    highband = any(d < peak - 20.0 for f, d in rows if f > pass_end)
    shape = ("BPF" if lowband and highband else
             "HPF" if lowband else "LPF" if highband else None)
    if shape is None:
        if prefix_type is None:
            return (None, None, f"no rejection on either side of the passband")
        return (prefix_type,
                (pass_start, pass_end) if prefix_type == "BPF" else (pass_end, pass_end)
                if prefix_type == "LPF" else (pass_start, pass_start),
                "type from part-number prefix; shape inconclusive")
    if prefix_type and shape != prefix_type:
        # prefix wins; the disagreement is reported in the returned note
        return (prefix_type,
                (pass_start, pass_end) if prefix_type == "BPF" else (pass_end, pass_end)
                if prefix_type == "LPF" else (pass_start, pass_start),
                f"S21 shape suggests {shape}, part-number prefix says {prefix_type}; prefix kept")
    # prefix_type None (H2G/L2G): the measured shape decides
    return (shape,
            (pass_start, pass_end) if shape == "BPF" else (pass_end, pass_end)
            if shape == "LPF" else (pass_start, pass_start),
            None)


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


def write_ampf_v1(repo: pathlib.Path, part_dir: pathlib.Path, part_number: str, blocks,
                  dry_run: bool = False, report: list = None):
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
    text = "\n".join(lines) + "\n"
    if dry_run:
        if report is not None:
            if not out.exists():
                report.append(f"CHECK-FAIL {out}: missing ampf v1 conversion")
            elif out.read_text(encoding="utf-8") != text:
                report.append(f"CHECK-FAIL {out}: ampf v1 conversion differs")
    elif not out.exists() or out.read_text(encoding="utf-8") != text:
        out.write_text(text, encoding="utf-8")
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
         warned: set = None, dry_run: bool = False, emitted: list = None):
    part_name = part.name
    if warned is None:
        warned = set()
    if emitted is None:
        emitted = []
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
    ELIGIBLE = {"amplifier", "attenuator", "splitter", "filter", "equalizer",
                "combiner"}
    if ptype not in ELIGIBLE:
        report.append(f"ERROR {category}/: type '{ptype}' is not an eligible "
                      f"library type (one of {sorted(ELIGIBLE)}) — refusing")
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
    ref = None
    for f in files:
        hdr = read_touchstone_header(part / f)
        if hdr:
            ref = hdr[1]
            break
    if ref is None:
        report.append(f"ERROR {key}: no parseable Touchstone header")
        return None
    metadata = read_touchstone_metadata(part / default_file)
    if metadata is None:
        report.append(f"ERROR {key}: no parseable Touchstone metadata for {default_file}")
        return None
    extra_notes = []
    if abs(ref - 50.0) > 1e-9:
        extra_notes.append(f"reference impedance {ref:g} ohm (renormalised on load)")

    parameters = dict(overrides.get("parameters", {}))
    data_files = []
    ampf_path = part / f"{part_name}_ampf.txt"

    if ptype == "filter":
        n = ports_of(part / default_file)
        if n is None:
            report.append(f"ERROR {key}: unknown Touchstone extension for {default_file}")
            return None
        rows = read_s21_db(part / default_file, n)
        ftype, cutoff, why = classify_filter(
            rows, overrides.get("part_number", part_name.upper()))
        if ftype is None:
            report.append(f"WARN  {key}: no filter classification ({why}); no JSON emitted")
            return None
        if why:
            report.append(f"WARN  {key}: {why}")
        parameters.setdefault("filter_type", ftype)
        if ftype in ("LPF", "HPF"):
            parameters.setdefault("fc_low_Hz", cutoff[0])
            parameters.setdefault("fc_high_Hz", cutoff[0])
        else:
            parameters.setdefault("fc_low_Hz", cutoff[0])
            parameters.setdefault("fc_high_Hz", cutoff[1])
        extra_notes.append(f"classified {ftype} from {default_file} "
                           f"(peak-relative 3 dB crossing)")

    if ptype == "amplifier":
        missing_scalars = []
        # Compute nf/oip2/oip3/p1db from the default ampf block's midband row;
        # gain from the default Touchstone's passband peak S21 (single-ended
        # 2-port only). A scalar with no data source is omitted with a note,
        # never guessed.
        ampf_scalars = {}
        ampf_blocks = None
        if ampf_path.exists():
            ampf_blocks = parse_ampf(ampf_path)
        if ampf_blocks:
            converted = write_ampf_v1(repo, part, overrides.get("part_number", part_name.upper()),
                                      ampf_blocks, dry_run=dry_run, report=report)
            if converted:
                emitted.append(f"{category}/{part_name}/{converted}")
            block_sel = default_block(ampf_blocks, overrides.get("ampf_block"))
            parameters.setdefault("ampf_filepath", converted)
            parameters.setdefault("ampf_block", block_sel)
            src = next((b for b in ampf_blocks
                        if cond_value(b["cond_T"]) == block_sel.get("T")),
                       ampf_blocks[0])
            if src and src["rows"]:
                row = src["rows"][len(src["rows"]) // 2]
                # columns: freq_GHz, NF, OIP3, OIP2, OP1dB
                ampf_scalars = {"nf_dB": row[1], "oip3_dBm": row[2],
                                "oip2_dBm": row[3], "p1db_dBm": row[4]}
        elif ampf_path.exists():
            extra_notes.append("ampf file present but unparseable; converted intercepts omitted")
        n = ports_of(part / default_file)
        rows = read_s21_db(part / default_file, n) if n else []
        # Computed gain only from a single-ended 2-port: a differential 4-port's
        # |S21| (e.g. adl5580, about -12.6 dB) is not the single-ended gain.
        if rows and n == 2:
            rows.sort()
            parameters.setdefault("gain_dB", round(max(d for _, d in rows), 1))
            extra_notes.append("gain_dB is the measured passband peak S21")
        for key_p in ("gain_dB", "nf_dB", "oip2_dBm", "oip3_dBm", "p1db_dBm"):
            if key_p in ampf_scalars:
                parameters.setdefault(key_p, ampf_scalars[key_p])
            elif key_p not in parameters:
                missing_scalars.append(key_p)
        if missing_scalars:
            extra_notes.append("no measured source for: " + ", ".join(missing_scalars)
                               + " (omitted, not guessed)")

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
        "data_files": [{"type": "s_parameters", "path": default_file,
                        "metadata": metadata}],
        "notes": note.strip(),
    }
    return doc


def render(doc: dict) -> str:
    return json.dumps(doc, indent=2, ensure_ascii=False) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--skip-dir", action="append", default=[],
                    metavar="NAME",
                    help="part directory name to not emit (repeatable); used to keep "
                         "untracked in-flight work out of generated output")
    args = ap.parse_args()
    repo = pathlib.Path(args.repo)
    config = load_config(repo)
    report = []
    warned = set()
    changed = 0
    emitted = []
    for category in sorted(p.name for p in repo.iterdir()
                           if p.is_dir() and not p.name.startswith(".")):
        cat_dir = repo / category
        for part in sorted(cat_dir.iterdir()):
            if not part.is_dir() or part.name == "src":
                continue
            doc = emit(repo, config, category, part, report, warned,
                       dry_run=args.check, emitted=emitted) \
                if part.name not in args.skip_dir else None
            if part.name in args.skip_dir:
                report.append(f"SKIP  {category}/{part.name}: untracked in-flight "
                              f"part dir, not emitted")
            if doc is None:
                continue
            out = part / f"{part.name}.json"
            emitted.append(out.relative_to(repo).as_posix())
            if args.check:
                if not out.exists() or out.read_text(encoding="utf-8") != render(doc):
                    report.append(f"CHECK-FAIL {out}")
                    changed += 1
            elif out.read_text(encoding="utf-8") != render(doc) if out.exists() else True:
                out.write_text(render(doc), encoding="utf-8")
                changed += 1
    # ampf v1 CHECK-FAIL lines are appended to the report by write_ampf_v1
    # during the emit loop; count them into the drift total so --check exits 1.
    if args.check:
        changed += sum(1 for ln in report
                       if ln.startswith("CHECK-FAIL ") and "_ampf_v1" in ln)
    errors = sum(1 for ln in report if ln.startswith("ERROR "))
    for line in report:
        print(line, file=sys.stderr)
    if (args.check and changed) or errors:
        if args.check and changed:
            print(f"{changed} file(s) differ", file=sys.stderr)
        print(f"{errors} error(s); refusing", file=sys.stderr)
        return 1
    print(f"{'checked' if args.check else 'wrote'} {changed} definition(s)",
          file=sys.stderr)
    for rel in emitted:
        print(rel)
    return 0


if __name__ == "__main__":
    sys.exit(main())
