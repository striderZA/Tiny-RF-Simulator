# rf_switch — AGENTS.md

## Purpose

Own the RF switch base: `RFSwitchEngineBase`, the shared configuration and selected-path transfer for the SPDT, SP3T, and SP4T variants in both directions, and the SPDT engine.

## Ownership

- `rf_switch/`: `RFSwitchEngineBase` (`rf_switch_engine_base.h`) and the SPDT engine (`rf_switch_engine.h`).
- Each variant folder has its own doc: [rf_switch_1to3](../rf_switch_1to3/AGENTS.md), [rf_switch_3to1](../rf_switch_3to1/AGENTS.md), [rf_switch_1to4](../rf_switch_1to4/AGENTS.md), [rf_switch_4to1](../rf_switch_4to1/AGENTS.md), and [rf_switch_2to1](../rf_switch_2to1/AGENTS.md).

## Local Contracts

### RF Switch Selected-Path Contract

- `RFSwitchEngineBase` owns configuration and selected-path transfer for all SPDT, SP3T and SP4T variants in both directions. Ideal mode uses `insertion_loss_dB`. S-parameter mode takes a Touchstone matrix with ports ordered COM, T1 through Tn and uses the selected output row and input column. Its amplitude, phase and passive noise gain replace fixed insertion loss; it holds edge values and marks uncovered selected samples. Invalid data falls back to ideal. The configured isolation path is always linear and independent of the file.
- `enable_nonlinear` defaults off. `p1db_dBm` and `oip3_dBm` are output-referred; default OIP3 (100 dBm) uses a configured P1dB plus 9.6 dB. The shared cubic model compresses already-transferred selected tones and appends third-order products after all routed fundamentals. Leakage tones neither drive the model nor receive compression. SPDT keeps its one-bin noise/phase rule.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: all switch variants, compression, IM3, and active-throw gain and isolation.

## Child DOX Index

- [rf_switch_1to3/AGENTS.md](../rf_switch_1to3/AGENTS.md), [rf_switch_3to1/AGENTS.md](../rf_switch_3to1/AGENTS.md), [rf_switch_1to4/AGENTS.md](../rf_switch_1to4/AGENTS.md), [rf_switch_4to1/AGENTS.md](../rf_switch_4to1/AGENTS.md), [rf_switch_2to1/AGENTS.md](../rf_switch_2to1/AGENTS.md)
