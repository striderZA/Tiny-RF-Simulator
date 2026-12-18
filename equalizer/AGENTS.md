# equalizer — AGENTS.md

## Purpose

Own the ideal equalizer's gain profile.

## Ownership

- `include/equalizer_engine.h` and `src/equalizer_engine.cpp`: `EqualizerEngine`.

## Local Contracts

### Ideal Equalizer Gain Contract

- The ideal equalizer's gain profile is `ref_gain_dB + min(0, slope_dB_per_decade * log10(f / ref_freq_Hz))`: the gain never exceeds the reference gain, so a positive slope flattens the curve at the reference above the reference frequency. The slope stays visible below the reference frequency, and negative slopes are unchanged. The per-bin noise path uses the same clamped gain. S-parameter mode applies S21 unclamped.

## Work Guidance

## Verification

- `tests/test_equalizer.cpp` (Catch2 `[equalizer]`, in the `tests` target; see [tests/AGENTS.md](../tests/AGENTS.md)).

## Child DOX Index

None.
