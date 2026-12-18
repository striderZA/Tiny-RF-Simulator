# rf_switch_4to1 — AGENTS.md

## Purpose

Own the SP4T engine `rf_switch_4to1`: T1–T4 inputs routed to one COM output.

## Ownership

- `include/rf_switch_4to1_engine.h` and `src/rf_switch_4to1_engine.cpp`: `RfSwitch4to1Engine`.

## Local Contracts

The SP4T contract, including the shared `active_throw` clamp and RF Budget rules, is in [rf_switch_1to4/AGENTS.md](../rf_switch_1to4/AGENTS.md).

- The 4:1 switch emits active-input tones before unselected leakage tones, preserving the selected signal when the Network Analyzer resolves coincident-frequency tones by first index.
- The SP4T 4:1 output is refused and logged when nonempty inputs use different frequency grids or mix RF and complex-baseband domains; empty spectra on inactive throws are ignored and do not silence the selected path.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the SP4T 4:1 switch tests.

## Child DOX Index

None.
