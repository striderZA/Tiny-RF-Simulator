# network_analyzer — AGENTS.md

## Purpose

Own the Network Analyzer noise-figure modes: `kT` and `YFactor`. The engine and widget are the instrument's measurement path; the app wiring is in [app/AGENTS.md](../app/AGENTS.md).

## Ownership

- `include/` and `src/`: `NetworkAnalyzerEngine`, `NetworkAnalyzerWidget`, and the isolated measurement chain, including the Y-factor measurement.
- The generator's noise floor is owned by [signal_generator/AGENTS.md](../signal_generator/AGENTS.md).

## Local Contracts

### Measurement Path and Conversion Contract

- `findMeasurementChainPath()` accepts multi-input components (RF switches, combiners, and multi-port passives) when every connected input traces back to Point A and preserves exact input/output ports. Cycles, feeds from outside the circuit (a second live source), two links into one input, and a Point A component feeding through more than one output are rejected.
- Single Conversion supports one or more mixers in series when every branch crosses the same mixers. Each mixer retains only its selected sum or absolute-difference product for the wanted input-plane tone, and later stages run at the converted frequency; a branch bypassing a mixer is refused. Branches rejoining at a switch, combiner, or multi-port passive are summed coherently at Point B with phase and level.
- Converted kT NF requires exact covered samples at the final IF and every contributing image on each plane along the chain; converted Y-factor NF remains unavailable. Converted group delay is the derivative of the coherent response phase against the converted output frequency; a sample at a difference mixer's LO has no delay, and each conjugation side of a fold differentiates only its own samples.

### Y-Factor Noise Figure Contract

- The Network Analyzer's **Noise figure mode** is `kT` (default) or `YFactor`. Y-factor runs the isolated chain cold (290 K) and hot (`T · (1 + 10^(ENR/10))`) and computes `NF = ENR − 10·log10(Y − 1)` from the two output noise powers; `kT` keeps `10·log10(P_out / (G·kT))`. Both modes inherit the gain point's tone choice and read NaN where gain is unavailable. Their figures agree only where each output point carries one input frequency; a mixer's double-sideband image summation breaks the single-source Y-factor assumption.
- The Y-factor ENR belongs to the analyzer's synthetic source, not the generator at Point A, because the analyzer replaces that source's output. The mode and ENR serialize with the project; each control edit is its own dirty and undo step.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_network_analyzer$' --output-on-failure`: the analyzer engine and widget.

## Child DOX Index

None.
