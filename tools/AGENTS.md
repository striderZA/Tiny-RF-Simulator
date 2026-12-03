# tools/

## Purpose

One-shot migration and generation tooling for the RF component-library data
repo (`C:\Jaco\projects\bitbucket\rf\rf-component-library`). These scripts live
in the simulator repository but operate on the data repo via `--repo
<data-repo-root>`; nothing in the data repo is committed by any script — the
human commits per category.

## Ownership

- `gen_library_json.py` — writes one `<part>.json` per part directory from
  `team-library.json` (explicit file lists, no globs). `--check` exits 1 when
  any committed JSON differs from regenerated output.
- `migrate_layout.py` — normalises filenames with `git mv` (two-step for
  case-only renames on Windows), runs the generator, then stages per-category
  paths. `--dry-run` prints the rename plan. Refuses `.git/` and `.githooks/`;
  never stages files under part directories that were untracked before the run
  (the human's in-flight work).

## Work Guidance

- Python 3 stdlib only; deterministic output (fixed key order, 2-space indent,
  trailing newline) so diffs stay stable.
- Data bytes are never modified; renames only.
- Library JSON shape is owned by `app/src/component_library.cpp` (`loadFile`);
  the generator must emit exactly the field names the scanner accepts
  (`schema_version: 2`, `data_files[].type == "s_parameters"`, amp-f rides in
  `parameters` as `ampf_filepath` + `ampf_block`).

## Verification

- Run `gen_library_json.py --check` against a cloned data repo; exit 0 proves
  JSON and data are in lockstep.
- Second `migrate_layout.py` run is a no-op (idempotence).
