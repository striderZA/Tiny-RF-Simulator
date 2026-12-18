# splitter — AGENTS.md

## Purpose

Own the passive splitter noise: the two-way and four-way splitters, and the five-port rule that the four-way splitter shares with the four-way combiner.

## Ownership

- `include/splitter_engine.h`, `include/splitter4_engine.h`, and `src/`: `SplitterEngine` (1:2) and `Splitter4Engine` (1:4).
- The combiner's own engines are in [combiner/AGENTS.md](../combiner/AGENTS.md).

## Local Contracts

- Splitter outputs pass `gain·noise_in` and add `kT(1−gain)` per bin, the attenuator model at the split gain (0.5, −3.01 dB). A kT input reads NF 3.01 dB. S-parameter mode uses per-output `|S2,1|²` / `|S3,1|²` as the gain (row-major 3-port, output row, input column 0); only a loaded 3-port file enables the mode, any other file or a failed load falls back to manual mode. A flat −3 dB 3-port file reproduces manual mode exactly.

- The 1:4 splitter uses gain 0.25 per output; the 4:1 combiner uses gain 0.25 per input with the same termination and passive-noise rule. Both accept only five-port S-parameter files: splitter outputs use matrix row 1–4, column 0; combiner inputs use row 4, columns 0–3, matching the corresponding two-way engines. Combiner tones retain phase for coherent power measurements and incompatible nonempty input grids or domains are refused.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the splitter and combiner engines.

## Child DOX Index

None.
