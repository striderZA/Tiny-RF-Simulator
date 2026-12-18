# rf_switch_3to1 — AGENTS.md

## Purpose

Own the SP3T engine `rf_switch_3to1`: T1–T3 inputs routed to one COM output.

## Ownership

- `include/rf_switch_3to1_engine.h` and `src/rf_switch_3to1_engine.cpp`: `RfSwitch3to1Engine`.

## Local Contracts

The SP3T contract, including the shared `active_throw` clamp and RF Budget rules, is in [rf_switch_1to3/AGENTS.md](../rf_switch_1to3/AGENTS.md).

- The 3:1 switch emits active-input tones before unselected leakage tones, preserving the selected signal when the Network Analyzer resolves coincident-frequency tones by first index.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the SP3T 3:1 switch tests.

## Child DOX Index

None.
