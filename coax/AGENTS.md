# coax — AGENTS.md

## Purpose

Own the passive coax cable engine: a lossy 290 K stage whose output noise follows its gain.

## Ownership

- `include/coax_cable_engine.h`, `include/coax_presets.h`, and `src/coax_cable_engine.cpp`: `CoaxCableEngine` and its presets.

## Local Contracts

### Passive Coax Noise

- Coax cable models a passive lossy stage at 290 K: each output bin is input noise times power gain plus `kT(1−gain)`.

## Work Guidance

## Verification

- `tests/test_coax_cable_engine.cpp` (`[coax]`) and `tests/test_coax_cable_presets.cpp` (`[presets]`, `[coax]`), in the `tests` target (see [tests/AGENTS.md](../tests/AGENTS.md)).

## Child DOX Index

None.
