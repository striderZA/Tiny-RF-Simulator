# mismatch_analysis — AGENTS.md

## Purpose

Own the UI-free mismatch-aware 2-port S-parameter cascade: loading Touchstone files or
component part JSON, power-wave cascading, 50-ohm gain/mismatch/return-loss/VSWR metrics,
missing-data and out-of-band flags, and Fmin/Gamma_opt/Rn noise-parameter noise figure.

## Ownership

- `include/` and `src/`: `mismatch_analysis.h` and `mismatch_analysis.cpp`.
- `CMakeLists.txt`: `simulator::mismatch_analysis`.
- It depends on `simulator::touchstone_parser` and nlohmann_json; it never depends on `app`,
  ImGui, or any power-Spectrum engine.

## Local Contracts

### Cascade Contract

- Every block is a 2-port matrix already normalised to 50 ohm (`SParameterData` renormalises
  Touchstone files). A block that failed to load, is not 2-port, or has an empty grid makes
  `Result::computable` false, leaves `points` empty, and explains in `warnings`.
- Cascade with the Redheffer star product. Do not divide by S21; a zero-transmission stage still
  cascades and only the feedback denominator can make a point singular.
- Conventions live in `mismatch_analysis.h` and [docs/mismatch-analysis.md](../../docs/mismatch-analysis.md):
  transducer gain is `10*log10(|S21|^2)` between 50-ohm source and load; available gain adds
  output mismatch loss `-10*log10(1 - |S22|^2)`; mismatch loss is `G_A - G_T`; return loss is
  `-20*log10|Gamma|`; VSWR is `(1+|Gamma|)/(1-|Gamma|)`; interstage mismatch is cascade
  transducer gain minus the sum of individual `|S21|^2` gains.
- Missing reflection/feedback coefficients (a gain-only block or `SParameterData::gainProfile()`)
  are applied as zero only to keep gain defined, and every point carries `missing_s11`/`missing_s22`.
- Out-of-band S points and out-of-band noise tables are evaluated with edge-held interpolation
  matching `SParameterData::interpolate()` and flagged; never silently presented as in-band.
- Noise figure uses the normalized ABCD chain noise correlation matrix built from each stage's
  `Fmin`, `Gamma_opt`, and `Rn`. Every stage must supply a table; otherwise the point carries
  `noise_parameters_missing` and NaN. Zero transmission, singular noise chains, or a non-positive
  source resistance make noise unavailable and flagged. Source impedance is the configured
  `R + jX`; default 50 + j0 ohm.

### Data Loading Contract

- `loadBlock(path)` treats a `.json` extension as a component part JSON and every other path as a
  Touchstone file. A part JSON resolves its first `data_files[]` entry with `type == "s_parameters"`
  inside the JSON folder (no parent traversal, absolute paths only when still inside), loads it
  through `SParameterData`, and parses the optional top-level `noise_parameters` array.
- `noise_parameters` rows require finite `frequency_Hz > 0`, `fmin_dB >= 0`, `gamma_opt_mag` in
  `[0, 1)`, `gamma_opt_angle_deg`, and `rn_ohm >= 0`; rows are sorted by frequency, duplicate
  frequencies keep the last row, and malformed rows are skipped with a block warning without
  discarding the S-parameter file.
- `SParameterData::gainProfile()` marks an in-memory gain-only response installed by
  `installGainProfile()`; file loads clear it.

## Work Guidance

- Keep the header comments, `docs/mismatch-analysis.md`, and `tests/test_mismatch_analysis.cpp`
  in step when a convention changes.
- The app bridge (`app/src/rf_budget_mismatch.cpp`) and agent tool expose this module; do not move
  power-budget rules into it or let existing engines consume its numbers without a separate
  documented change.

## Verification

- `ctest --test-dir build -R '^test_mismatch_analysis$' --output-on-failure`
- `ctest --test-dir build -R '^test_rf_budget$' --output-on-failure`
- `ctest --test-dir build -R '^test_rf_budget_app$' --output-on-failure`

## Child DOX Index

None.
