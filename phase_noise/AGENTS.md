# phase_noise — AGENTS.md

## Purpose

UI-free phase-noise calculator: a single-sideband `L(f)` mask, spot noise, integrated RMS phase
and jitter, phase-noise-limited SNR, reciprocal mixing over a blocker list, and the shared
aperture-jitter-to-SNR helper. The Frequency Planner draws it as a panel section; `MixerEngine`
stores the same mask as an optional LO profile and the RF Budget cascade uses it for analytic
phase-noise-limited SNR and reciprocal-mixing floors (never Spectrum bins).

## Ownership

- `include/phase_noise.h` and `src/phase_noise.cpp` own the mask, validation, spot
  interpolation, integration, phase, jitter, and SNR.
- `include/phase_noise_mixing.h` and `src/phase_noise_mixing.cpp` own the blocker list,
  reciprocal mixing, `PhaseNoiseInputs`, `defaultPhaseNoiseInputs()`, and `evaluate()`.
- The `phase_noise` target links no app, ImGui, ImPlot, ImNodes, GLFW, or simulation engine.

## Local Contracts

- `L(f)` is single-sideband dBc/Hz. The integrated mean-square phase error is
  `2 * integral(L df)`; reciprocal mixing uses one sideband per blocker.
- Spot noise is linear in dB against `log(offset)` between points and holds the nearest endpoint
  outside the mask. The integral extends both endpoints flat.
- Piecewise integration is exact per segment: linear power follows a power law in frequency,
  with the `alpha == -1` branch integrating as `L(f) * f * ln(high/low)`.
- `phaseNoiseLimitedSnr_dB = -10 * log10(2 * integral(L))`.
  `jitterLimitedSnr_dB(f, t) = -20 * log10(2*pi*f*t)`.
- Reciprocal mixing per blocker is `level_dBm + L(offset) + 10*log10(channel_bandwidth)`, and
  contributions add in linear power. An empty blocker list sets `has_blockers == false` and a
  NaN `noise_dBm`; it is never `0 dBm`.
- `Mask::valid()` accepts unsorted points but refuses an empty mask, a non-finite or non-positive
  offset, a non-finite level, and duplicate offsets. `evaluate()` also refuses a non-positive
  carrier, channel bandwidth, integration start, spot offset, or an integration band that ends at
  or below its start, and reports the reason in `error`.
- The helper and mask are pure arithmetic: no project data, no dirty flag, no undo.
- RF Budget conventions: blockers are budget-input tones, the channel bandwidth is the mode's
  SNR bandwidth, and the output-referred reciprocal floor adds cumulative gain. Every phase-noise
  mixer on a path adds mean-square phase error (phase-noise SNR) and linear mixing power; the
  mixer profile's integration band is explicit (`phase_noise_low_Hz`/`phase_noise_high_Hz`).

## Work Guidance

- Keep the engine UI-free so headless tests drive it directly.
- Panel inputs live on `FrequencyPlanWidget::Inputs` (`phase_noise`), are saved with the planner's
  optional `frequency_plan` project section and undo state, and the panel drives the carrier from
  the planner LO and the channel bandwidth from the IF bandwidth (neither carrier nor channel
  bandwidth is serialized). The design report renders the same evaluation as a phase-noise
  section and chart.
- Add a new user-visible control with an exact label the UI test can find.

## Verification

- `ctest --test-dir build -R '^test_phase_noise$' --output-on-failure` covers spot interpolation,
  flat and piecewise integration, the `alpha == -1` branch, the jitter helper, mask validation,
  reciprocal mixing and its no-blocker result, and `evaluate()` refusals.
- `ctest --test-dir build -R '^test_frequency_plan_widget$' --output-on-failure` covers the
  planner section's LO/IF-bandwidth inputs and its invalid-mask path. `-R
  '^test_frequency_plan_project$'` covers phase-noise input round-trip and the report section.
- `ctest --test-dir build -R '^(test_rf_budget|test_signal_domain)$' --output-on-failure` covers
  the mixer profile round-trip and the budget's analytic phase-noise cascade figures.

## Child DOX Index

None.
