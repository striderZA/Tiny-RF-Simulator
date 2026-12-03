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
  case-only renames on Windows), runs the generator (passing untracked
  in-flight part dirs as `--skip-dir`), then stages the generator's emitted
  paths plus a whole-part reconcile add per non-skipped part dir (rename-free
  parts and prior-applied renames reach the index). `--dry-run` prints the
  rename plan. Refuses `.git/` and `.githooks/`; never stages or writes into
  part directories that were untracked before the run (the human's in-flight
  work).

## Work Guidance

- Python 3 stdlib only; deterministic output (fixed key order, 2-space indent,
  trailing newline) so diffs stay stable.
- Data bytes are never modified; renames only.
- Library JSON shape is owned by `app/src/component_library.cpp` (`loadFile`);
  the generator must emit exactly the field names the scanner accepts
  (`schema_version: 2`, `data_files[].type == "s_parameters"`, amp-f rides in
  `parameters` as `ampf_filepath` + `ampf_block`).
- Filter `filter_type` comes from the vendor catalog prefix (MFLP/LFCN/LFCG =
  LPF, MFHP/RHP/RHPF = HPF, MFBP = BPF) as the authority; the S21 shape is a
  warning-only cross-check and the disagreement is reported, never silently
  resolved the other way. H2G46/L2G46 part numbers do not encode the type, so
  the measured shape decides. Cutoffs are the peak-relative 3 dB crossings of
  the measured trace, scaled by the option-line unit token.
- Amplifier scalars (`gain_dB` from the passband peak S21 of a single-ended
  2-port, `nf_dB`/`oip2_dBm`/`oip3_dBm`/`p1db_dBm` from the default ampf
  block's midband row) are computed at emit time; team-library.json overrides
  win; a scalar with no data source is omitted with a note, never guessed.
  Differential 4-port files never produce a computed gain.

## Verification

- Run `gen_library_json.py --check` against a cloned data repo; exit 0 proves
  JSON and data are in lockstep.
- Second `migrate_layout.py` run is a no-op (idempotence).
