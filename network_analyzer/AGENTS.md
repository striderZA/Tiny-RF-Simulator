# network_analyzer — AGENTS.md

## Purpose

Own the Network Analyzer noise-figure modes: `kT` and `YFactor`, and the generator noise floor they rely on. The engine and widget are the instrument's measurement path; the app wiring is in [app/AGENTS.md](../app/AGENTS.md).

## Ownership

- `include/` and `src/`: `NetworkAnalyzerEngine`, `NetworkAnalyzerWidget`, and the isolated measurement chain, including the Y-factor measurement.
- `signal_generator/` owns the generator's serialized `noise_temperature_K`; this doc records its effect on the analyzer.

## Local Contracts

### Generator Noise Temperature and Y-Factor Contract

- `SignalGeneratorEngine` emits a flat thermal floor of `k · noise_temperature_K` at every output bin, stored as self-added noise. The default is 290 K; 0 K is a noiseless source. `serialize()` stores `noise_temperature_K`, the registry exposes it as a state field, and the Inspector derives and shows the ENR over 290 K through the shared `noiseTemperatureEnrDb()` in `common/common.h`.
- The Network Analyzer's **Noise figure mode** is `kT` (default) or `YFactor`. Y-factor runs the isolated chain cold (290 K) and hot (`T · (1 + 10^(ENR/10))`) and computes `NF = ENR − 10·log10(Y − 1)` from the two output noise powers; `kT` keeps `10·log10(P_out / (G·kT))`. Both modes inherit the gain point's tone choice and read NaN where gain is unavailable. Their figures agree only where each output point carries one input frequency; a mixer's double-sideband image summation breaks the single-source Y-factor assumption.
- The Y-factor ENR belongs to the analyzer's synthetic source, not the generator at Point A, because the analyzer replaces that source's output. The mode and ENR serialize with the project; each control edit is its own dirty and undo step.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_network_analyzer$' --output-on-failure`: the analyzer engine and widget.
- `ctest --test-dir build -R '^test_signal_domain$' --output-on-failure`: the generator noise test (`test_signal_generator_noise.cpp`).

## Child DOX Index

None.
