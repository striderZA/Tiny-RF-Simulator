# network_analyzer — AGENTS.md

## Purpose

Own the Network Analyzer noise-figure modes: `kT` and `YFactor`. The engine and widget are the instrument's measurement path; the app wiring is in [app/AGENTS.md](../app/AGENTS.md).

## Ownership

- `include/` and `src/`: `NetworkAnalyzerEngine`, `NetworkAnalyzerWidget`, and the isolated measurement chain, including the Y-factor measurement.
- The generator's noise floor is owned by [signal_generator/AGENTS.md](../signal_generator/AGENTS.md).

## Local Contracts

### Y-Factor Noise Figure Contract

- The Network Analyzer's **Noise figure mode** is `kT` (default) or `YFactor`. Y-factor runs the isolated chain cold (290 K) and hot (`T · (1 + 10^(ENR/10))`) and computes `NF = ENR − 10·log10(Y − 1)` from the two output noise powers; `kT` keeps `10·log10(P_out / (G·kT))`. Both modes inherit the gain point's tone choice and read NaN where gain is unavailable. Their figures agree only where each output point carries one input frequency; a mixer's double-sideband image summation breaks the single-source Y-factor assumption.
- The Y-factor ENR belongs to the analyzer's synthetic source, not the generator at Point A, because the analyzer replaces that source's output. The mode and ENR serialize with the project; each control edit is its own dirty and undo step.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_network_analyzer$' --output-on-failure`: the analyzer engine and widget.

## Child DOX Index

None.
