# rf_switch_1to3 — AGENTS.md

## Purpose

Own the SP3T engine `rf_switch_1to3`: one COM input routed to T1–T3 outputs, with the SP3T contract shared with `rf_switch_3to1`.

## Ownership

- `include/rf_switch_1to3_engine.h` and `src/rf_switch_1to3_engine.cpp`: `RfSwitch1to3Engine`. The shared base is in [rf_switch/AGENTS.md](../rf_switch/AGENTS.md).

## Local Contracts

### SP3T Switch Contract

- `rf_switch_sp3t_1to3` has one COM input and T1–T3 outputs; only the selected output receives the insertion-loss path, while the other outputs receive the isolation path. `rf_switch_sp3t_3to1` has T1–T3 inputs and one COM output; each input contributes at its selected insertion loss or unselected isolation level.
- Both engines clamp and serialize `active_throw` as 0–2 (T1–T3), with the same insertion-loss and isolation defaults and bounds as SPDT. Registry project keys are `RFSwitchSP3T1to3` and `RFSwitchSP3T3to1`; both node kinds use the switch accent and directional SPDT symbols.

- RF Budget stages support both types; 1:3 follows only its selected output, and 3:1 reaches COM only from the active input. The Network Analyzer accepts a 3:1 switch as a multi-input path component and continues to reject ordinary multi-input components.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the SP3T switch tests.

## Child DOX Index

None.
