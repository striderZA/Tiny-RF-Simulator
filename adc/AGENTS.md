# adc — AGENTS.md

## Purpose

Own the ADC engine: the output frequency grid and its non-ideal behaviour (quantization, aperture jitter, SFDR spurs, clipping).

## Ownership

- `include/adc_engine.h` and `src/adc_engine.cpp`: `AdcEngine`.
- `include/adc_zone_model.h`: shared Nyquist-zone, alias, NCO, decimation-response, and fold/noise-preimage math, used by `AdcEngine` and the RF Budget ADC stage/cascade so the live and budget mappings cannot drift.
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

### ADC Band Readout Contract

- `AdcEngine::outputBandPower(band)` is `rf_power::bandPower()` on the output spectrum: coherent tones plus `noise_total_W × bin width` over a stated band. It never reads the RBW-normalized analyzer trace. The default readout band is `outputBand()` = ±Fs/(2D), the output band. `bandNoise_dBm(band)` is that integrated noise in dBm; the inspector shows it.
- Fundamentals are mapped one at a time (`m_fundamentals`, SFDR spurs excluded) through the same alias, NCO, and decimation path as the output. A fundamental's in-band output power is the sum of its own in-band images, so a real tone whose second image falls outside the band counts only what is in the band. Readouts never pair images by frequency.
- `measuredSnr_dB(band)` = strongest in-band fundamental's output power over in-band noise. It is NaN when no fundamental lands in the band. Spurs and blockers are not signal, so the value is not SINAD.
- `dynamicRange_dB(band)` = full-scale output power over in-band noise. The full-scale power is the strongest fundamental's output power scaled by 10^((full_scale − input)/10), so `dynamicRange_dB − measuredSnr_dB` equals that fundamental's backoff (clamped power when clipping is on). With no in-band fundamental (`hasFundamentalInBand()` false) it is the real full-scale sine reference with both images counted (P_FS). That reference reads 3.01 dB above a full-scale tone's SNR whenever one image is outside the band (D = 2 at the default NCO), so the inspector labels it "DR vs full-scale real sine (both images)" and labels the tone-referenced case "tone-referenced".
- At D = 1 with quantization only, dynamic range is `6.02·ENOB + 1.76` dB, at any NCO (every alias stays in band at D = 1).
- For an ideal filter, the per-bin density is unchanged (it divides by Fs/2, not the output span) and the band halves, so in-band noise halves. The quantization-limited SNR of an in-band tone gains 10·log10(2) = 3.01 dB only when both real-tone images land in the output band (e.g. NCO = 0, D = 2). At the default NCO = Fs/4 with D = 2, one image of a 100 MHz tone leaves the band, so there is no gain over D = 1. `tests/test_adc_dynamic_range.cpp` `[adc][dynamic_range]` covers the controlled case, an independent integral to 1e-3, NCO invariance at D = 1, and DR − SNR = backoff at the default NCO.
- The inspector shows band, band noise (dBm), full-scale DR, and measured SNR beside the existing ENOB and jitter readouts. Receiver requirement verdicts are unchanged.

### ADC Decimation Contract

- Decimation `D` is a real ratio in [1, 8] (`setDecimation`); integers 1, 2, 4, 8 keep their meaning. The output rate is `outputSampleRate_Hz() = Fs/D`, the output band is `±Fs/(2D)`, and `fs_Hz` of the output is `Fs/D`.
- The pre-decimation band is the sampled band `g ∈ [-Fs/2, Fs/2)` after the RF alias and NCO. Each output frequency `f` folds from every `g = f + k·Fs/D` that lies in that band; a fractional `D` gives a fold count that changes with `f`. The RF pre-sampling alias fold is separate and unchanged.
- Default is the ideal brick-wall: `|H| = 1` on the half-open passband below (`g ∈ [-Fs/(2D), +Fs/(2D))`), zero beyond. For integer D only `k = 0` survives, so default output matches the earlier integer path.
- Ideal filter (default): passband is the half-open `g ∈ [-fp, fp)`, the same window the base alias kept. A tone at `+fp` is dropped, so a real tone on the edge folds only its `-fp` image, as before. Finite filter (opt-in, `decimation_filter`, default false): `|H| = 1` for `|g| <= fp`; a raised-cosine amplitude transition over `decimation_transition_Hz` (default 50 MHz, Hz above `fp`) down to `a = 10^(-decimation_stopband_dB/20)` (default 60 dB); `|H| = a` beyond. Zero-phase magnitude only. Tones are weighted by `|H(g)|` at their signed pre-decimation frequency; input and ADC-added noise are weighted by `|H(g)|²` and summed over folds.
- Integrated output noise over the output band equals `∫` of the input noise PSD times `|H|²` over the full pre-decimation band (no `1/D`).
- `decimation`, `decimation_filter`, `decimation_stopband_dB`, `decimation_transition_Hz` are serialized; legacy files without them keep decimation 2 and the ideal filter. An integral D serializes as a JSON integer, as earlier projects did; only fractional D is a float. Parameter writes and Test Flow type `decimation` from `conditionSnapshot()` (a float even when integral), so a fractional or integer request applies on any ADC. Tests: `tests/test_adc_decimation_filter.cpp` (response, folds, blockers, filter-chain), `tests/test_adc_decimation_noise.cpp` (integrated noise, persistence), `tests/test_bench_adc.cpp` (`[bench][adc]`, fold-cost baseline).

## Work Guidance


## Verification

- `tests/test_adc.cpp` (Catch2 `[adc]`, in the `tests` target; see [tests/AGENTS.md](../tests/AGENTS.md)): the DDC output grid and lower-edge analyzer binning.
- `ctest --test-dir build -R '^test_signal_domain$' --output-on-failure`: the ADC configuration, quantization, and spur/clipping tests.
- `tests/test_adc_dynamic_range.cpp` (`[adc][dynamic_range]`): band-noise integral, DR closed form, the D=1→D=2 3.01 dB case, NCO invariance at D = 1, and DR − SNR = backoff at the default NCO.
- `tests/test_adc_decimation_filter.cpp` (`[adc][decimation]`): fractional and integer D tone mapping, RF fold, transition and stopband blockers (complex and real input), the LPF-ahead-of-ADC alias removal, and fractional k = 1 folds. `tests/test_adc_decimation_noise.cpp` (`[adc][decimation]`): integrated noise against an independent integral and persistence. `tests/test_bench_adc.cpp` (`[bench][adc]`): ideal and finite fold-cost benchmark at D = 2, 4, 8. The default band-edge case (`+Fs/(2D)` dropped) is in the decimation-filter file; the agent-write case is in `test_component_params.cpp` (test_editor_services), and the flow typing case is in `test_issue87_flow.cpp`.

## Child DOX Index

None.
