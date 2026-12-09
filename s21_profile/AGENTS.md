# s21_profile — AGENTS.md

## Purpose

Own the `S21ProfileEngine`: a leaf 1-in/1-out component applying a user-defined S21 gain table (frequency points + dB gains) as a custom loss/gain profile, e.g. a PCB path.

## Ownership

- `include/s21_profile_engine.h` / `src/s21_profile_engine.cpp` — `S21ProfileEngine`: the point table (`pointsFreqs_Hz()`, `pointsGain_dB()`, `setPoints()`), the installed `SParameterData` response, and the update path
- `CMakeLists.txt` — `simulator::s21_profile_engine`

## Local Contracts

- The table is installed into an in-memory `SParameterData` 2-port response (S21 = gain, S11/S12/S22 = 0) via `installGainProfile()`, so interpolation, out-of-band marking, tone application, and per-bin phase are the shared S-parameter path, not a second implementation. Interpolation is linear in linear magnitude between points; outside the table band the nearest edge value is held and marked out-of-band — the Touchstone file convention.
- dB gains are wave-ratio magnitudes: conversion uses `10^(dB/20)`, never the power-ratio `dbToLinear` (dB/10). Using /10 squares every gain; the tests pin it.
- `setPoints()` sorts ascending by frequency and keeps the last gain written for a duplicate frequency (stable sort). More than `kMaxPoints` (1024) points, mismatched vector sizes, or non-finite values are refused and keep the previous table.
- An empty table is a pure 0 dB pass-through: no gain, no added phase, input out-of-band marks carried through (ideal-mode precedent), no added noise.
- Noise follows the passive-stage rule (equalizer precedent): per bin `noise_total = |S21|^2 · noise_in + kT · max(0, 1 − |S21|^2)`; gain adds no thermal term.
- Serialization is `{"points": [{"freq_Hz", "gain_dB"}]}`; the registry's array-root state fields are `points[].freq_Hz` and `points[].gain_dB`. There is no file path; the table lives in the project.
- `gainAt_Hz()` reports the applied S21 dB at one frequency; the Inspector uses it for the per-tone readout.

## Work Guidance

- Mirror `EqualizerEngine`'s s-param-path structure for any future change; do not inline interpolation or `arg(S)` math here.

## Verification

- `./build/bin/tests.exe "[s21_profile]"` (engine + install cases), `ctest --test-dir build -R '^test_s21_profile_widget$'` (inspector drawer), and the project round trip in `tests/test_project_file.cpp`.

## Child DOX Index

No child docs.
