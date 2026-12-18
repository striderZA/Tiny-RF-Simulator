# mixer — AGENTS.md

## Purpose

Own the mixer engine: conversion gain, sideband deposition, and noise figure.

## Ownership

- `include/mixer_engine.h` and `src/mixer_engine.cpp`: `MixerEngine`.
- The RF Budget's single-conversion image model is owned by [app/AGENTS.md](../app/AGENTS.md).

## Local Contracts

### Mixer Noise Contract

- `MixerEngine` scales noise by conversion gain and deposits both independent full-gain sidebands. Real grids containing negative frequencies and complex grids use signed `f − LO` and `f + LO`; nonnegative real grids retain `|f − LO|` and `f + LO`. Complex and nonnegative-real nearest-bin behavior is unchanged. Coincident products, including LO=0, add as independent noise densities; no correlation is modelled. Mixer-added noise (NF) remains flat. The LO power that would set the real sideband split is not modelled (issue #282).
- The configured factor is `F = 10^(nf_dB/10)` and the flat output-added density is `G·k·290 K·(F−1)`, with `G` the power gain of each conversion path. On a uniform grid, two distinct equal 290 K images each depositing one full product at the IF give a one-signal kT-referred factor `F+1`; heating both gives ideal Y-factor `(F+1)/2`. Library and serialized NF values are not automatically converted between datasheet SSB/DSB conventions. The RF Budget's single-conversion image model is owned by [app/AGENTS.md](../app/AGENTS.md). The Network Analyzer's Same Plane mode reads the first same-frequency output tone within 1 Hz with no conversion provenance.
- In Single Conversion, the Network Analyzer injects one RF tone per point and retains only its selected sum or absolute difference at the sole mixer; a bypass or multiple mixers are unsupported. Copies of that stimulus and product are summed coherently at Point B. The kT-referred NF includes mixer image noise and requires exact, covered samples on the contributing RF and IF planes throughout the isolated path. Converted Y-factor NF and group delay are unavailable.
- Signed real deposition clips targets outside the grid's centre endpoints and always deposits an exact-bin target there. Other midpoint ties go away from zero; a zero target goes wholly to a DC bin or splits its power equally between the nearest mirrored bins when DC lies between them. Zero and midpoint comparisons use eight machine epsilons times the largest of 1 Hz, input frequency magnitude, LO magnitude and target magnitude, with the midpoint tolerance capped at one billionth of the nearer-bin distance. Mirror matching uses eight machine epsilons times the larger central-bin magnitude, not the grid endpoints. Other ties on incomplete coverage use the same nearest-bin rule. A grid is uniform only when its adjacent spacings compare exactly equal. Otherwise bin width is half the distance between adjacent centres, with endpoint widths equal to the nearest spacing; deposited density is scaled by source width / destination width. Thus each retained product conserves bin-width-weighted power, while clipped products are lost. Symmetry is guaranteed only where both grid coverage and input contributions are mirrored.
- `MixerEngine` emits one tone per sideband (no merge, no snapping). Copies that differ only by rounding (`tone ± LO` computed separately) are grouped by the analyzer and power meter through `coherentToneWatts()`, which sums copies within 4 ulps of the largest tone frequency in the list as phasors. The analyzer reads real-domain spectra after conjugate-symmetric expansion, so each real tone appears at +f and -f at half power. Network-analyzer comb readouts still take the first matching tone, so their gain and NF are unchanged.

## Work Guidance

## Verification

- Exercised by `ctest --test-dir build -R '^test_network_analyzer$' --output-on-failure` and `-R '^test_spectrum_analyzer$'`, which link `mixer_engine`.

## Child DOX Index

None.
