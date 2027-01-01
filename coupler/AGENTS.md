# coupler — AGENTS.md

## Purpose

Own the four-port directional coupler: coupling, directivity, insertion loss, port routing, and passive noise.

## Ownership

- `include/coupler_engine.h`, `src/coupler_engine.cpp`: `DirectionalCouplerEngine`.
- `CMakeLists.txt`: `simulator::coupler_engine`.

## Local Contracts

- Four physical ports each have an input and an output pin labelled `1`..`4` on both sides. Ports 1 and 2 are the main line; for input 1, port 2 is the through output, port 3 the coupled output, and port 4 the isolated output. The matrix is reciprocal and symmetric: input 2 feeds through to 1, coupled to 4, and isolated to 3; inputs 3 and 4 use the same through/coupled/isolated rotation with swap of 1/2 and 3/4. Diagonal entries are zero.
- `coupled = 10^(−coupling_dB/10)`, `isolated = min(10^(−(coupling_dB + directivity_dB)/10), max(0, 1 − coupled))`, and `through = min(10^(−insertion_loss_dB/10), max(0, 1 − coupled − isolated))`; `isolation_dB() = coupling + directivity` remains the parameter sum. Every row sums to at most one, so output power never exceeds input for any allowed parameter combination (for example coupling 6 dB with insertion loss 0.5 dB clamps through to the remaining passive power). Passive noise, per-output grid/domain refusal, dominant-input bin phase, per-output metadata propagation, and dirty skipping follow [circulator/AGENTS.md](../circulator/AGENTS.md) through `common/passive_port_network.h`.
- `insertion_loss_dB`, `coupling_dB`, and `directivity_dB` are the persisted `serialize()` keys and the authoring fields; setters clamp to their `MAX_*` bounds.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: `tests/test_coupler.cpp`.

## Child DOX Index

None.
