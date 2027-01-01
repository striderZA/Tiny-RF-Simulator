# mixer — AGENTS.md

## Purpose

Own the mixer engine: conversion gain, sideband deposition, noise figure, and the optional
image-rejection, spur, and leakage model.

## Ownership

- `include/mixer_engine.h` and `src/mixer_engine.cpp`: `MixerEngine`.
- The RF Budget's mixer model, including its first in-band spur report, is owned by
  [app/AGENTS.md](../app/AGENTS.md).
- Product frequencies come from `frequency_plan::productsAt()`; the engine does not duplicate the
  `m·LO ± n·RF` arithmetic.

## Local Contracts

### Mixer Noise Contract

- `MixerEngine` scales noise by conversion gain and deposits both independent sidebands. Real
  grids containing negative frequencies and complex grids use signed `f − LO` and `f + LO`;
  nonnegative real grids retain `|f − LO|` and `f + LO`. Complex and nonnegative-real nearest-bin
  behavior is unchanged. Coincident products, including LO=0, add as independent noise densities;
  no correlation is modelled. Mixer-added noise (NF) remains flat. The LO power that would set
  the real sideband split is not modelled (issue #282).
- With `image_rejection_dB > 0`, a real-grid source bin on the image side of the LO (low side:
  `|f| < LO`; high side: `|f| > LO`) is scaled by `10^(-IRR/10)` before both deposits. The
  default 0 dB keeps every source bin at full gain, so existing noise results are unchanged.
- The configured factor is `F = 10^(nf_dB/10)` and the flat output-added density is
  `G·k·290 K·(F−1)`, with `G` the power gain of each conversion path. On a uniform grid, two
  distinct equal 290 K images each depositing one full product at the IF give a one-signal
  kT-referred factor `F+1`; heating both gives ideal Y-factor `(F+1)/2`. Library and serialized NF
  values are not automatically converted between datasheet SSB/DSB conventions. The RF Budget's
  single-conversion image model is owned by [app/AGENTS.md](../app/AGENTS.md). The Network
  Analyzer's Same Plane mode reads the first same-frequency output tone within 1 Hz with no
  conversion provenance.
- In Single Conversion, the Network Analyzer injects one RF tone per point and retains only its
  selected sum or absolute difference at each mixer in series, following the converted frequency
  into the next mixer; a branch that bypasses a mixer is unsupported. Copies of that stimulus and
  product (including combiner branches) are summed coherently at Point B. The kT-referred NF
  includes every mixer's image noise and requires exact, covered samples at the final IF and every
  contributing image on each plane throughout the isolated path. Converted group delay is the
  derivative of the coherent phase against the converted output frequency; converted Y-factor NF
  remains unavailable.
- Signed real deposition clips targets outside the grid's centre endpoints and always deposits an
  exact-bin target there. Other midpoint ties go away from zero; a zero target goes wholly to a DC
  bin or splits its power equally between the nearest mirrored bins when DC lies between them.
  Zero and midpoint comparisons use eight machine epsilons times the largest of 1 Hz, input
  frequency magnitude, LO magnitude and target magnitude, with the midpoint tolerance capped at
  one billionth of the nearer-bin distance. Mirror matching uses eight machine epsilons times the
  larger central-bin magnitude, not the grid endpoints. Other ties on incomplete coverage use the
  same nearest-bin rule. A grid is uniform only when its adjacent spacings compare exactly equal.
  Otherwise bin width is half the distance between adjacent centres, with endpoint widths equal
  to the nearest spacing; deposited density is scaled by source width / destination width. Thus
  each retained product conserves bin-width-weighted power, while clipped products are lost.
  Symmetry is guaranteed only where both grid coverage and input contributions are mirrored.

### Mixer Spur, Leakage, and Image-Rejection Contract

- Settings: `spur_mode` (default off), `spur_order_limit` (2..15, default 3),
  `image_rejection_dB` (0..200, default 0), `sideband` (0 low side, 1 high side, default 0),
  `lo_if_isolation_dB` and `rf_if_isolation_dB` (0..200, default 200 = off). They round-trip
  through `serialize()`/`deserialize()`; older projects without the keys keep today's behavior.
- Real positive-RF, positive-LO tones emit the two 1×1 products first, for every input tone in
  input order: the difference `|f − LO|` then the sum `f + LO`, at conversion gain, inheriting the
  input tone's `is_distortion`. Network Analyzer Single Conversion indexes this fixed two-tone
  prefix per input copy, and later distortion-flagged tones are ignored by its tone matching.
  Complex-baseband input and non-positive RF/LO keep only the legacy signed primary shifts.
- Image side of the LO: low side means wanted RF above the LO (`f < LO` is the image side);
  high side means wanted RF below the LO (`f > LO` is the image side). Every product of a
  real positive tone on the image side is attenuated by `image_rejection_dB`, and its harmonic
  phase multiplicity follows the RF multiple (`n·φ`; a difference product whose actual
  `m·LO − n·RF` is positive takes `−n·φ`, negative takes `+n·φ`). Sum products take `+n·φ`.
- Spur mode calls `frequency_plan::productsAt()` per real input tone with the mixer's LO side and
  order limit. The 1×1 difference and sum are skipped because they were emitted in the primary
  pass. Every other product is emitted at conversion gain (no order-dependent amplitude rolloff
  is modelled) with `Tone::is_distortion = true`. Products are deterministic, sorted by the
  frequency_plan order, capped at 256 spurs per tone, and cached per RF frequency (at most 64
  entries; cleared when the LO, LO side, spur mode, or order limit changes). The whole output
  list shares `kMaxOutputTones = 4096` tones per update: the primary pass emits complete
  difference/sum pairs first in input order and stops when the next pair would exceed the cap (so
  input tones beyond 2048 are truncated), then spur and leakage emission stops at the cap without
  consulting the spur cache for further input tones. A chained spur-mode mixer therefore never
  exceeds 4096 output tones.
- Leakage tones are independent of `spur_mode`: RF-to-IF leakage is one distortion-flagged tone
  per real input tone at its RF frequency, `rf_if_isolation_dB` below the input tone; LO-to-IF
  leakage is one distortion-flagged tone per update at the LO frequency, `lo_if_isolation_dB`
  below the strongest emitted converted input tone after image rejection (the LO's own power is
  not modelled). An isolation of
  200 dB or more emits no tone. Conventions and limits are documented in
  [docs/rf-budget.md](../docs/rf-budget.md) and [docs/network-analyzer.md](../docs/network-analyzer.md).
### Mixer LO Phase-Noise Contract

- An optional LO phase-noise profile is `phase_noise_mask` (points of `offset_Hz` and
  single-sideband `level_dBcPerHz`), `phase_noise_low_Hz` (default 1e3), and `phase_noise_high_Hz`
  (default 1e6); an empty mask is an ideal LO. The profile is analytic: it never enters Spectrum
  tones or noise bins, so ideal LO mixing is unchanged. `setPhaseNoiseProfile()` refuses an
  invalid mask or band and leaves the profile unchanged; `deserialize()` validates the profile
  before mutating and throws `std::invalid_argument` on malformed data. The RF Budget and design
  report conventions live in [docs/rf-budget.md](../docs/rf-budget.md#lo-phase-noise-and-reciprocal-mixing).
- `MixerEngine` emits one tone per sideband (no merge, no snapping). Copies that differ only by
  rounding (`tone ± LO` computed separately) are grouped by the analyzer and power meter through
  `coherentToneWatts()`, which sums copies within 4 ulps of the largest tone frequency in the list
  as phasors. The analyzer reads real-domain spectra after conjugate-symmetric expansion, so each
  real tone appears at +f and -f at half power. Network-analyzer comb readouts still take the
  first matching tone, so their gain and NF are unchanged.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_signal_domain$' --output-on-failure`: the mixer cases
  (`[mixer]`) in `tests/test_signal_domain.cpp`, including the spur, leakage, and image-rejection
  cases (`[spur]`) and the LO phase-noise profile round-trip (`[phase_noise]`).
- `ctest --test-dir build -R '^(test_rf_budget|test_network_analyzer)$' --output-on-failure`
  covers the budget mixer settings/spur report and Single Conversion with distortion tones.

## Child DOX Index

None.
