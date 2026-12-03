#!/usr/bin/env python3
"""Migrate rf-component-library to per-part layout: normalise filenames, generate JSONs, stage.

Usage:
    python migrate_layout.py --repo <data-repo-root> [--dry-run] [--script <gen_library_json.py>]

Renames files per the TRS-39 normalisation rules with `git mv` (two-step for
case-only renames on Windows), runs the JSON generator (skipping untracked
in-flight part dirs via --skip-dir), then stages the generator's emitted
paths plus a whole-part reconcile add per non-skipped part dir, so
rename-free parts (e.g. the amplifiers) and renames a previous run already
applied reach the index as one coherent staged set. No commit is made; the
human decides the commit split. Never touches `.git/` or `.githooks/`; never
writes into or stages files under part directories that were untracked
before the run (the human's in-flight work).
"""
import argparse
import pathlib
import re
import subprocess
import sys


def sh(args, cwd):
    result = subprocess.run(args, cwd=cwd, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"{' '.join(args)} failed in {cwd}: {result.stderr.strip()}")
    return result.stdout


def tracked_files(repo: pathlib.Path):
    out = sh(["git", "ls-files", "--", "."], repo)
    # {lowercase: exact index case}; the exact case is what a case-only
    # rename drift check compares against (git reset can revert the index
    # case while the worktree keeps the renamed name).
    return {line.strip().lower(): line.strip()
            for line in out.splitlines() if line.strip()}


def untracked_dirs(repo: pathlib.Path):
    out = sh(["git", "status", "--porcelain"], repo)
    dirs = set()
    for line in out.splitlines():
        if line.startswith("?? "):
            dirs.add(pathlib.Path(line[3:].strip()).name)
    return dirs


def normalise(name: str, part_number: str):
    """Return (new_name, conflict_flag). conflict means: leave the file, flag it."""
    m = re.match(r"^(.*?)[.](s\d?p)$", name, re.I)
    if not m:
        return (name, False)
    stem, ext = m.group(1), m.group(2).lower()
    lead = re.split(r"[_ ]", stem, 1)[0]
    if lead.upper() != part_number.upper():
        return (name, True)
    rest = stem[len(lead):]
    rest = rest.replace(" ", "_")
    rest = re.sub(r"_{2,}", "_", rest)
    rest = re.sub(r"[pP]lus(\d+) ?[dD]eg[Cc]", r"plus\1c", rest)
    rest = re.sub(r"[mM]inus(\d+) ?[dD]eg[Cc]", r"minus\1c", rest)
    rest = re.sub(r"_{2,}", "_", rest)
    rest = rest.strip("_")
    new = f"{lead}_{rest}.{ext}" if rest else f"{lead}.{ext}"
    return (new, False)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--script", default=str(pathlib.Path(__file__).with_name("gen_library_json.py")))
    args = ap.parse_args()
    repo = pathlib.Path(args.repo)
    if not (repo / "team-library.json").exists():
        print("ERROR: no team-library.json in repo root", file=sys.stderr)
        return 2
    config_text = (repo / "team-library.json").read_text(encoding="utf-8")

    import json
    config = json.loads(config_text)
    tracked = tracked_files(repo)
    newly_untracked = untracked_dirs(repo)  # human's in-flight work: never rename/stage

    categories = sorted(p.name for p in repo.iterdir()
                        if p.is_dir() and not p.name.startswith("."))
    renames = []       # (abs_old, abs_new)
    conflicts = []
    skipped_untracked = []
    per_category = {}  # category -> [rename count]

    for category in categories:
        if config["category_types"].get(category) is None and \
           not any(k.startswith(category + "/") for k in config.get("parts", {})):
            continue  # untouched category
        for part in sorted((repo / category).iterdir()):
            if not part.is_dir() or part.name in ("src",) or category not in (
                    *config["category_types"], *(k.split("/")[0] for k in config.get("parts", {}))):
                continue
            if part.name in newly_untracked:
                skipped_untracked.append(f"{category}/{part.name}/")
                continue
            # Token conflict is judged against the DIRECTORY-implied part number:
            # a file whose vendor token differs from its directory (RHPF-500+,
            # MFLP-00044GSM) is left unchanged and flagged, never renamed.
            pn = config.get("parts", {}).get(f"{category}/{part.name}", {}).get(
                "part_number", part.name.upper())
            dir_pn = part.name.upper()
            for f in sorted(part.iterdir()):
                if not f.is_file():
                    continue
                new_name, conflict = normalise(f.name, dir_pn)
                if conflict:
                    conflicts.append(f"{category}/{part.name}/{f.name}")
                    continue
                rel = f.relative_to(repo).as_posix()
                index_name = tracked.get(rel.lower())
                if index_name is None:
                    conflicts.append(f"UNTRACKED {category}/{part.name}/{f.name}")
                    continue
                if index_name != rel:
                    # the index holds a different case than the disk (a prior
                    # reset reverted the index); target = normalise of the
                    # index name so drift-repair matches a pristine run
                    idx = pathlib.PurePosixPath(index_name)
                    target, c2 = normalise(idx.name, dir_pn)
                    if c2:
                        conflicts.append(f"{category}/{part.name}/{idx.name}")
                        continue
                    renames.append((repo / index_name, part / target, category))
                    continue
                if new_name == f.name:
                    continue
                renames.append((f, part / new_name, category))

    # Dry-run report
    for old, new, category in renames:
        case_only = old.name.lower() == new.name.lower()
        print(f"{category}/{old.parent.name}: {old.name} -> {new.name}"
              + ("   [case-only]" if case_only else ""))
    for c in conflicts:
        print(f"CONFLICT (left unchanged, manual decision): {c}")
    for d in skipped_untracked:
        print(f"SKIPPED UNTRACKED PART DIR (human's in-flight work): {d}")
    print(f"{len(renames)} rename(s), {len(conflicts)} conflict(s), "
          f"{len(skipped_untracked)} untracked part dir(s)")
    if args.dry_run:
        return 0

    # Apply: git mv (two-step for case-only), then generator, then per-category add.
    staged = set()
    for old, new, category in renames:
        old_rel = old.relative_to(repo).as_posix()
        new_rel = new.relative_to(repo).as_posix()
        if old.name.lower() == new.name.lower() and old.name != new.name:
            tmp_rel = new_rel + ".mvtmp"
            sh(["git", "mv", old_rel, tmp_rel], repo)
            sh(["git", "mv", tmp_rel, new_rel], repo)
        else:
            sh(["git", "mv", old_rel, new_rel], repo)
        staged.add(category)

    cmd = [sys.executable, args.script, "--repo", str(repo)]
    for d in sorted(newly_untracked):
        cmd += ["--skip-dir", d]
    gen = subprocess.run(cmd, capture_output=True, text=True)
    sys.stderr.write(gen.stderr)
    if gen.returncode != 0:
        print("generator failed; nothing staged", file=sys.stderr)
        return 1

    # Stage exactly the generator's emitted outputs plus team-library.json.
    # git mv already staged the renames. The emitted-file list is the source
    # of truth: a part with no renames (e.g. every amplifier) still gets its
    # JSON and converted ampf file into the index. Untracked in-flight part
    # dirs are passed to the generator as --skip-dir so nothing is written
    # into them; the startswith() guard below is belt-and-suspenders in case
    # a standalone generator run left files there anyway.
    emitted = [ln.strip() for ln in gen.stdout.splitlines() if ln.strip()]
    for rel in emitted:
        if any(rel.startswith(f"{d}/") for d in newly_untracked):
            continue  # the human's in-flight part dirs stay untouched
        sh(["git", "add", "--", rel], repo)
    # A prior apply may have left the new-name files on disk while the index
    # still holds the old names (renames list empty on the second pass). Stage
    # every non-skipped part directory whole: it stages the old-name
    # deletions and new-name additions together, and any stray file inside a
    # tracked part dir is migration-owned. Untracked in-flight part dirs are
    # never touched.
    for category in sorted(staged | set(config.get("category_types", {}))):
        cat_dir = repo / category
        if not cat_dir.is_dir():
            continue
        for part in sorted(cat_dir.iterdir()):
            if not part.is_dir() or part.name in newly_untracked:
                continue
            sh(["git", "add", "--", f"{category}/{part.name}"], repo)
    sh(["git", "add", "--", "team-library.json"], repo)
    print(f"staged renames, {len(emitted)} emitted file(s) plus team-library.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
