# circulator — AGENTS.md

## Purpose

Own the three-port circulator and its two-port isolator form: port routing, insertion loss, reverse isolation, and passive noise.

## Ownership

- `include/circulator_engine.h`, `src/circulator_engine.cpp`: `CirculatorEngine` (3 ports).
- `include/isolator_engine.h`, `src/isolator_engine.cpp`: `IsolatorEngine` (2 ports).
- `CMakeLists.txt`: `simulator::circulator_engine`.

## Local Contracts

- Each physical port has one input pin (the wave entering that port) and one output pin (the wave leaving it), labelled `1`..`N` on both sides. Circulator inputs and outputs are three pins each; isolator inputs and outputs are two.
- The circulator routes input port `p` to output `(p + 1) mod 3` with gain `10^(−insertion_loss_dB/10)` and to output `(p + 2) mod 3` with gain `10^(−isolation_dB/10)`; its diagonal entries are zero. The isolator routes input 1 to output 2 with insertion loss and input 2 to output 1 with isolation. Absent inputs are 290 K terminations at their path gain, and `kT·max(0, 1 − Σ gain)` adds the passive residual per output bin, as `common/passive_port_network.h` defines.
- An output whose connected nonzero-gain contributing inputs are on different frequency grids, or mix complex-baseband and RF domains, is refused (empty tones and zero noise); outputs without a conflicting contributing pair still compute. `hoverSummary()` reports `REFUSED` when any output is refused. Each output takes its grid and metadata from its contributing inputs and its bin phase from its strongest connected contributing input (falling back to the first connected input). The isolator's rows each have one nonzero gain, so its two directions are independent and never refuse each other for grid or domain differences. Updates skip unchanged inputs through `MultiInputInvalidation`; parameter setters clamp to their `MAX_*` bounds and mark dirty.
- `insertion_loss_dB` and `isolation_dB` are the persisted `serialize()` keys and the authoring fields.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: `tests/test_circulator.cpp` (circulator `[circulator]` and isolator `[isolator]` cases).

## Child DOX Index

None.
