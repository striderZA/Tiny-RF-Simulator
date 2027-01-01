# phase_shifter — AGENTS.md

## Purpose

Own the two-port phase shifter and true time delay line: frequency-dependent phase, insertion loss, and passive noise.

## Ownership

- `include/phase_shifter_engine.h`, `src/phase_shifter_engine.cpp`: `PhaseShifterEngine`.
- `CMakeLists.txt`: `simulator::phase_shifter_engine`.

## Local Contracts

- One input and one output pin. `phase_deg` is a constant phase shift; `delay_s` is a true time delay whose phase is linear versus signed frequency. The applied shift at frequency `f` is `phase_deg − 360·f·delay_s`, wrapped to `(-180, 180]` degrees per tone and per bin before it is added to the existing tone or bin phase.
- Every tone gets `power_dBm −= insertion_loss_dB` and the applied phase shift. Per-bin phase starts from the input phase (zero when missing) and adds the shift of its grid frequency. `frequencies`, `fs_Hz`, `is_complex_baseband`, and `out_of_band` propagate from the input.
- Passive noise is `G·noise_in` with `G = 10^(−insertion_loss_dB/10)` plus `kT·(1 − G)` per bin. Setters clamp to `MAX_ABS_PHASE_DEG` (±360°), `MAX_DELAY_S` (0..1 ms), and `MAX_INSERTION_LOSS_DB` (0..100 dB), and mark dirty; `phase_deg`, `delay_s`, and `insertion_loss_dB` are the persisted `serialize()` keys and authoring fields.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: `tests/test_phase_shifter.cpp`.

## Child DOX Index

None.
