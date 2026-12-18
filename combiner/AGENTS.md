# combiner — AGENTS.md

## Purpose

Own the passive combiner noise: the two-way and four-way combiners.

## Ownership

- `include/combiner_engine.h`, `include/combiner4_engine.h`, and `src/`: `CombinerEngine` (2:1) and `Combiner4Engine` (4:1).

## Local Contracts

- Combiner noise per bin is `Σ gain_i·noise_i` over connected inputs, plus `kT·max(0, 1 − Σ gain_i)`, plus `gain_i·kT` for each absent input (a 290 K termination). Manual mode uses nominal gain 0.5 per input; S-parameter mode uses `|S31|²` and `|S32|²`, and bin phase follows input 0 through S31. Both combiner sizes use the private `writeCombinerBinNoise()` helper but retain their arithmetic order: 2:1 subtracts each gain from unity before adding terminations; 4:1 sums gains first and adds the passive term last. A wired empty input is never a thermal termination; 2:1 includes it in compatibility checks, while 4:1 skips it in those checks.

- The four-way combiner's gain, five-port file, and tone-phase rules are in [splitter/AGENTS.md](../splitter/AGENTS.md).

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure`: the splitter and combiner engines.

## Child DOX Index

None.
