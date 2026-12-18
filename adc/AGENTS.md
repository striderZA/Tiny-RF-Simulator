# adc — AGENTS.md

## Purpose

Own the ADC engine: the output frequency grid and its non-ideal behaviour (quantization, aperture jitter, SFDR spurs, clipping).

## Ownership

- `include/adc_engine.h` and `src/adc_engine.cpp`: `AdcEngine`.
- The shared jitter-to-SNR formula is `apertureJitterSnr_dB()` in `common/common.h`. The PFB channelizer and phase-noise panel are owned by [pfb_channelizer/AGENTS.md](../pfb_channelizer/AGENTS.md) and [phase_noise/AGENTS.md](../phase_noise/AGENTS.md).

## Local Contracts

### ADC Output Grid Contract

- `AdcEngine` output labels are bin centres: `label_k = -Fs/(2D) + (k + 0.5)·df_out`, bin k covers `[label_k - df/2, label_k + df/2)`. The lower output edge `-Fs/(2D)` lies in bin 0.
- `SpectrumAnalyzerEngine::binPowerComponents` maps tones into the same cells. A tone on a negative half-bin edge goes to the bin above (`floor(x + 0.5)`, with a 1e-9-bin float tolerance at the lower edge).
- Even N puts DC on a half-bin tie, so a 0 Hz tone shows at +df/2. This is the accepted trade-off of the bin-centre convention.

### ADC Non-Idealities Contract

- `AdcEngine` non-ideal parameters are `full_scale_dBm` (input sine power at 0 dBFS, default +10 dBm), `enable_clipping` (opt-in clamp, default false), `bits` (0 disables quantization noise), `enob` (positive overrides `bits`), `aperture_jitter_fs` (RMS femtoseconds, 0 disables), `sfdr_dBc` (worst harmonic spur below the fundamental, 0 disables), and `spur_order` (2–5). All are serialized with the component; a file without them keeps the defaults, so existing projects stay unchanged.
- Quantization total noise over the real Nyquist band is `P_FS · 10^(−(6.02·ENOB + 1.76)/10)`; its one-sided density is that total over `Fs/2`, and half that density is added to every complex output bin. The sampler is a real mechanism, so this does not depend on the input domain. A full-scale sine summed over both real images against the integrated output band reads `6.02·ENOB + 1.76 dB` at D = 1, as does a full-power complex tone against the same band.
- Aperture jitter contributes `P_tone · (2π·f_in·t_j)²` per input tone, summed and spread like quantization noise. The shared formula is `apertureJitterSnr_dB()` in `common/common.h`; `phase_noise::jitterLimitedSnr_dB()` delegates to it, so the ADC and the phase-noise panel cannot drift.
- An SFDR spur is one real harmonic tone per input tone at `spur_order · f_in`, at `sfdr_dBc` below the fundamental; it follows the same conjugate expansion, alias, NCO, and decimation path as the tone.
- Clipping is opt-in. With `enable_clipping` false (the default, including every legacy file) tones pass unchanged and the clip flag stays clear. When enabled, each input tone above `full_scale_dBm` is clamped to full scale before mapping and sets the last-update clip flag. `inputLevel_dBm()` reports the strongest pre-clamp tone, `inputFrequency_Hz()` its frequency, and `inputBackoff_dB()` the full-scale backoff (negative when over range). The readouts are view state, not serialized project data.

## Work Guidance

## Verification

- `tests/test_adc.cpp` (Catch2 `[adc]`, in the `tests` target; see [tests/AGENTS.md](../tests/AGENTS.md)): the DDC output grid and lower-edge analyzer binning.
- `ctest --test-dir build -R '^test_signal_domain$' --output-on-failure`: the ADC configuration, quantization, and spur/clipping tests.

## Child DOX Index

None.
