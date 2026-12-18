# rf_switch_1to4 — AGENTS.md

## Purpose

Own the SP4T engine `rf_switch_1to4`: one COM input routed to T1–T4 outputs, with the SP4T contract shared with `rf_switch_4to1`.

## Ownership

- `include/rf_switch_1to4_engine.h` and `src/rf_switch_1to4_engine.cpp`: `RfSwitch1to4Engine`. The shared base is in [rf_switch/AGENTS.md](../rf_switch/AGENTS.md).

## Local Contracts

### SP4T Switch Contract

- `rf_switch_sp4t_1to4` has one COM input and T1–T4 outputs; only the selected output receives the insertion-loss path, while the other outputs receive the isolation path. `rf_switch_sp4t_4to1` has T1–T4 inputs and one COM output; each input contributes at its selected insertion loss or unselected isolation level.
- Both engines clamp and serialize `active_throw` as 0–3 (T1–T4), with the same insertion-loss and isolation defaults and bounds as SPDT. Registry project keys are `RFSwitchSP4T1to4` and `RFSwitchSP4T4to1`; both node kinds use the switch accent and directional SPDT symbols.
- RF Budget stages support both types; 1:4 follows only its selected output, and 4:1 reaches COM only from the active input. The Network Analyzer accepts a 4:1 switch as a multi-input path component.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the SP4T switch tests.

## Child DOX Index

None.
