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
- An empty table is a pure 0 dB pass-through for tones, phase, marks, and noise.
- Noise uses the per-bin S21 insertion-loss factor: `noise_W = G·noise_in`, `noise_added_W = max(kT·(1−G), −noise_W)` (signed, bounded so output noise is nonnegative), and `G = |S21|²`. `noise_total_W` is the authoritative total: use the direct sum for `G ≤ 1` and `max(0, fma(G, noise_in−kT, kT))` for gain to avoid cancellation. At high gain the rounded `noise_W + noise_added_W` may not equal the stable total; consumers must read `noise_total_W`. With a kT input its noise factor is exactly `1/G` (NF equals insertion loss) at every frequency. See `tests/test_s21_profile.cpp`.
- Serialization stores only the point table. Legacy `nf_dB` values are ignored; there is no manual NF control or state field.
- `gainAt_Hz()` reports the applied S21 dB at one frequency; the Inspector uses it for the per-tone readout.

## Work Guidance

- Mirror `EqualizerEngine`'s s-param-path structure for any future change; do not inline interpolation or `arg(S)` math here.

## Verification

- `./build/bin/tests.exe "[s21_profile]"` (engine + install cases), `ctest --test-dir build -R '^test_s21_profile_widget$'` (inspector drawer), and the project round trip in `tests/test_project_file.cpp`.

## Child DOX Index

No child docs.
