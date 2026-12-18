# rf_switch_2to1 — AGENTS.md

## Purpose

Own the SPDT reverse-direction engine `rf_switch_2to1`.

## Ownership

- `include/` and `src/` of this folder: `RfSwitch2to1Engine`.

## Local Contracts

The SPDT selected-path transfer, nonlinearity, and passive-noise contract for both directions is in [rf_switch/AGENTS.md](../rf_switch/AGENTS.md).

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the SPDT 2:1 switch tests.

## Child DOX Index

None.
