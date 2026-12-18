# splitter — AGENTS.md

## Purpose

Own the passive splitter and combiner noise: the two-way and four-way splitters and combiners, and how each reads S-parameter files.

## Ownership

- `splitter/`: `SplitterEngine` (1:2) and `Splitter4Engine` (1:4).
- `combiner/`: `CombinerEngine` (2:1) and `Combiner4Engine` (4:1). The combiner contract below is owned by this doc.

## Local Contracts

### Passive Splitter and Combiner Noise

- Splitter outputs pass `gain·noise_in` and add `kT(1−gain)` per bin, the attenuator model at the split gain (0.5, −3.01 dB). A kT input reads NF 3.01 dB. S-parameter mode uses per-output `|S2,1|²` / `|S3,1|²` as the gain (row-major 3-port, output row, input column 0); only a loaded 3-port file enables the mode, any other file or a failed load falls back to manual mode. A flat −3 dB 3-port file reproduces manual mode exactly.
- Combiner noise per bin is `Σ gain_i·noise_i` over connected inputs, plus `kT·max(0, 1 − Σ gain_i)`, plus `gain_i·kT` for each absent input (a 290 K termination). Manual mode uses nominal gain 0.5 per input; S-parameter mode uses `|S31|²` and `|S32|²`, and bin phase follows input 0 through S31. Both combiner sizes use the private `writeCombinerBinNoise()` helper but retain their arithmetic order: 2:1 subtracts each gain from unity before adding terminations; 4:1 sums gains first and adds the passive term last. A wired empty input is never a thermal termination; 2:1 includes it in compatibility checks, while 4:1 skips it in those checks.
- The 1:4 splitter uses gain 0.25 per output; the 4:1 combiner uses gain 0.25 per input with the same termination and passive-noise rule. Both accept only five-port S-parameter files: splitter outputs use matrix row 1–4, column 0; combiner inputs use row 4, columns 0–3, matching the corresponding two-way engines. Combiner tones retain phase for coherent power measurements and incompatible nonempty input grids or domains are refused.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the splitter and combiner engines.

## Child DOX Index

None.
