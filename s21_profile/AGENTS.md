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
- An empty table is a pure 0 dB pass-through for tones, phase, and marks. Noise is still evaluated: the default NF is 0 dB, so pass-through adds no noise; a configured NF may add noise.
- Noise uses the 290 K passive-stage floor. Per bin, `noise_added = kT · max(0, 1−G, G·(F−1))` and `noise_total = G·noise_in + noise_added`, where `G = |S21|²` and `F = 10^(nf_dB/10)`. Passive loss enforces the minimum physical NF (`1/G`); higher configured NF applies at each frequency. Gain adds noise only when configured NF exceeds 0 dB.
- Serialization stores `nf_dB` (default 0 for older projects). Finite out-of-range values are preserved on load; Inspector edits and registry writes are bounded to 0–30 dB.
- `gainAt_Hz()` reports the applied S21 dB at one frequency; the Inspector uses it for the per-tone readout.

## Work Guidance

- Mirror `EqualizerEngine`'s s-param-path structure for any future change; do not inline interpolation or `arg(S)` math here.

## Verification

- `./build/bin/tests.exe "[s21_profile]"` (engine + install cases), `ctest --test-dir build -R '^test_s21_profile_widget$'` (inspector drawer), and the project round trip in `tests/test_project_file.cpp`.

## Child DOX Index

No child docs.
