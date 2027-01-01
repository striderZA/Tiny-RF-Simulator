# tools/

## Purpose

One-shot migration and generation tooling for the RF component-library data
repo (`<data-repo-root>`). These scripts live
in the simulator repository but operate on the data repo via `--repo
<data-repo-root>`; nothing in the data repo is committed by any script — the
human commits per category. The migration (TRS-41) is applied and committed
there; `gen_library_json.py` is also vendored verbatim at the data repo's
`tools/gen_library_json.py`, where a committed `.githooks/pre-push` runs it in
`--check` mode as the push gate. The sim copy is the master: re-vendor after
any change here.

## Ownership

- `gen_library_json.py` — writes one `<part>.json` per part directory from
  `team-library.json` (explicit file lists, no globs). `--check` exits 1 when
  any committed JSON or converted ampf v1 file differs from regenerated
  output. stdout prints one repo-relative path per emitted file (JSON and
  converted ampf) — `migrate_layout.py` stages exactly that list; the summary
  goes to stderr. `--skip-dir NAME` excludes a part directory from emission.
  A mapped category whose type is outside the eligible set (amplifier,
  attenuator, splitter, filter, equalizer, combiner — the
  `supports_sparam_file` types of `component_type_registry.cpp`) refuses with
  ERROR and emits nothing; a category with no mapping only warns and skips
  (baluns/bias-t/limiters/switches stay warn-only until .s3p engines exist).
- `migrate_layout.py` — normalises filenames with `git mv` (two-step for
  case-only renames on Windows), runs the generator (passing untracked
  in-flight part dirs as `--skip-dir`), then stages the generator's emitted
  paths plus a whole-part reconcile add per non-skipped part dir (rename-free
  parts and prior-applied renames reach the index). `--dry-run` prints the
  rename plan. Refuses `.git/` and `.githooks/`; never stages or writes into
  part directories that were untracked before the run (the human's in-flight
  work). Case-only rename drift is repaired: `tracked_files` returns the
  exact-case index names, and when the disk holds the normalised name while
  the index still holds the old case (an intervening `git reset` under
  `core.ignorecase`), the loop plans a two-step rename from the index name to
  the `normalise()` target so a re-run reproduces the pristine tree.

## Work Guidance

- Python 3 stdlib only; deterministic output (fixed key order, 2-space indent,
  trailing newline) so diffs stay stable.
- Data bytes are never modified; renames only.
- Library JSON shape is owned by `app/src/component_library.cpp` (`loadFile`);
  the generator must emit exactly the field names the scanner accepts
  (`schema_version: 2`, `data_files[].type == "s_parameters"`, amp-f rides in
  `parameters` as `ampf_filepath` + `ampf_block`). Each `data_files[]` entry
  carries a `metadata` snapshot parsed from the default Touchstone file:
  `frequency_range_Hz` `[min, max]`, `num_ports`, `reference_impedance_ohm`,
  `provenance` (canonical tag), `points`, and non-empty `instrument`,
  `device`, `description`, and `capture_date` header fields. The generator
  mirrors the C++ Touchstone origin rules; the scanner keeps the file header
  authoritative when the two disagree.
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
- Full run on a pristine-HEAD clone with `team-library.json` copied in (HEAD
  predates the config): expect 38 R100 renames + 24 adds, zero untracked
  pollution.
- Drift leg: apply, `git reset`, re-run — the set is restored identically
  (case-only drift is re-planned from the index name); audit the would-be
  commit tree with `git write-tree` + `git ls-tree -r` and confirm lowercase
  `.s2p` paths where the JSONs reference them.
