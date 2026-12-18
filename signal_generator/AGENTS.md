# signal_generator — AGENTS.md

## Purpose

Own the signal generator's thermal noise floor: the serialized noise temperature and the ENR shown in the Inspector.

## Ownership

- `include/signal_generator_engine.h` and `src/signal_generator_engine.cpp`: `SignalGeneratorEngine`.
- `include/signal_generator_widget.h` and `src/signal_generator_widget.cpp`: the Inspector panel.

## Local Contracts

### Generator Noise Temperature

- `SignalGeneratorEngine` emits a flat thermal floor of `k · noise_temperature_K` at every output bin, stored as self-added noise. The default is 290 K; 0 K is a noiseless source. `serialize()` stores `noise_temperature_K`, the registry exposes it as a state field, and the Inspector derives and shows the ENR over 290 K through the shared `noiseTemperatureEnrDb()` in `common/common.h`.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_signal_domain$' --output-on-failure`: the generator noise test (`test_signal_generator_noise.cpp`).

## Child DOX Index

None.
