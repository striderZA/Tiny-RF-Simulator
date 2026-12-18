# rf_switch — AGENTS.md

## Purpose

Own the RF switch engines: selected-path transfer and nonlinearity for the SPDT, SP3T, and SP4T variants in both directions.

## Ownership

- `rf_switch/`: `RFSwitchEngineBase` (the shared configuration and transfer) and the SPDT engine (`rf_switch_2to1/` is the SPDT reverse-direction engine).
- `rf_switch_1to3/`, `rf_switch_3to1/`: the SP3T engines. `rf_switch_1to4/`, `rf_switch_4to1/`: the SP4T engines.

## Local Contracts

### RF Switch Selected-Path Contract

- `RFSwitchEngineBase` owns configuration and selected-path transfer for all SPDT, SP3T and SP4T variants in both directions. Ideal mode uses `insertion_loss_dB`. S-parameter mode takes a Touchstone matrix with ports ordered COM, T1 through Tn and uses the selected output row and input column. Its amplitude, phase and passive noise gain replace fixed insertion loss; it holds edge values and marks uncovered selected samples. Invalid data falls back to ideal. The configured isolation path is always linear and independent of the file.
- `enable_nonlinear` defaults off. `p1db_dBm` and `oip3_dBm` are output-referred; default OIP3 (100 dBm) uses a configured P1dB plus 9.6 dB. The shared cubic model compresses already-transferred selected tones and appends third-order products after all routed fundamentals. Leakage tones neither drive the model nor receive compression. SPDT keeps its one-bin noise/phase rule.

### SP3T Switch Contract

- `rf_switch_sp3t_1to3` has one COM input and T1–T3 outputs; only the selected output receives the insertion-loss path, while the other outputs receive the isolation path. `rf_switch_sp3t_3to1` has T1–T3 inputs and one COM output; each input contributes at its selected insertion loss or unselected isolation level.
- Both engines clamp and serialize `active_throw` as 0–2 (T1–T3), with the same insertion-loss and isolation defaults and bounds as SPDT. Registry project keys are `RFSwitchSP3T1to3` and `RFSwitchSP3T3to1`; both node kinds use the switch accent and directional SPDT symbols.

- RF Budget stages support both types; 1:3 follows only its selected output, and 3:1 reaches COM only from the active input. The Network Analyzer accepts a 3:1 switch as a multi-input path component and continues to reject ordinary multi-input components.
- The 3:1 switch emits active-input tones before unselected leakage tones, preserving the selected signal when the Network Analyzer resolves coincident-frequency tones by first index.

### SP4T Switch Contract

- `rf_switch_sp4t_1to4` has one COM input and T1–T4 outputs; only the selected output receives the insertion-loss path, while the other outputs receive the isolation path. `rf_switch_sp4t_4to1` has T1–T4 inputs and one COM output; each input contributes at its selected insertion loss or unselected isolation level.
- Both engines clamp and serialize `active_throw` as 0–3 (T1–T4), with the same insertion-loss and isolation defaults and bounds as SPDT. Registry project keys are `RFSwitchSP4T1to4` and `RFSwitchSP4T4to1`; both node kinds use the switch accent and directional SPDT symbols.
- RF Budget stages support both types; 1:4 follows only its selected output, and 4:1 reaches COM only from the active input. The Network Analyzer accepts a 4:1 switch as a multi-input path component.
- The 4:1 switch emits active-input tones before unselected leakage tones, preserving the selected signal when the Network Analyzer resolves coincident-frequency tones by first index.
- The SP4T 4:1 output is refused and logged when nonempty inputs use different frequency grids or mix RF and complex-baseband domains; empty spectra on inactive throws are ignored and do not silence the selected path.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: all switch variants, compression, IM3, and active-throw gain and isolation.

## Child DOX Index

None.
