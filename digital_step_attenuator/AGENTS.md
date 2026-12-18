# digital_step_attenuator — AGENTS.md

## Purpose

Own the digital step attenuator's nonlinearity model: the opt-in cubic model and its P1dB and OIP3 parameters.

## Ownership

- `include/digital_step_attenuator_engine.h` and `src/digital_step_attenuator_engine.cpp`: `DigitalStepAttenuatorEngine`. The fixed attenuator is in `attenuator/`.

## Local Contracts

### Digital Step Attenuator Nonlinearity Contract

- `enable_nonlinear` defaults off. `p1db_dBm` and `oip3_dBm` are component-wide and output-referred, with the same bounds and default-OIP3 derivation as the RF switches. The cubic model uses the already-transferred tones, preserves the passive noise calculation, and adds only third-order products. Ideal mode uses the active code's nominal loss; measured mode uses only its S21. An unmapped measured code remains unavailable.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the digital step attenuator tests.

## Child DOX Index

None.
