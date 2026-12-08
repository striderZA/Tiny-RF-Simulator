# antenna — AGENTS.md

## Purpose

Own the `AntennaEngine`: a one-port transducer at the end of an RF chain that applies its effective gain to the conducted Spectrum.

## Ownership

- `include/antenna_engine.h` + `src/antenna_engine.cpp` — `AntennaEngine` (1 input, 1 output, `type_name() == "antenna"`): fields `gain_dBi` (boresight realised gain, default 0), `feed_loss_dB` (default 0), `polarization` (free-text label only), `reference_distance_m` (display default 100 m, `kDefaultReferenceDistance_m`); `effectiveGain_dB()` is `gain_dBi - feed_loss_dB`
- `CMakeLists.txt` — `simulator::antenna_engine` static target

## Local Contracts

- **Semantics (TX/RX):** the antenna is a one-port transducer. Direction is a link-level fact, not a pin property: a link into its input marks it TX (a generator feeds the conducted chain); a link out of its output marks it RX (the antenna feeds a receiver chain). Both may coexist on one node (a bistatic/full-duplex setup) — the engine is a pure scalar-gain pass-through, so that loop is coherent; the policy does not forbid it. `graphLinkAllowed()` adds no antenna-specific rule; the only refusal for an antenna source is the pre-existing ADC-only PFB rule. Verified at runtime by the coexistence case in `tests/test_circuit_runtime.cpp` (`[circuit_runtime][antenna]`).
- **Output definition:** a normal conducted-format Spectrum whose tone power is that tone's boresight EIRP (isotropic-equivalent). Probes, the Power Meter, and every downstream consumer read it unchanged.
- **No added noise:** `noise_added_W` stays zero on every bin. This is a deliberate, documented simplification — kT(1-G) is unphysical for a gain element that does not receive a field; sky/ground noise enters later with the RF-environment feature (TRS-71 report §6).
- **Radiated readout (TRS-71 item 4):** `portPower_dBm()` (strongest conducted input tone), `eirp_dBm()` (`P_in + effectiveGain_dB()`), and `boresightDensityAtReference()` (`EIRP_W / (4π·R²)`, W/m²) are readout-only — the density never enters Spectrum bins and there is no second unit system. `reference_distance_m` serializes with the component (`reference_distance_m`, default 100 m) so it round-trips; a missing key falls back to the default. The hover summary (`hoverSummary()`) shows P_in, EIRP, and `S_boresight(R)` in W/m² and dBW/m², and reads `--` when there is no input tone or R is not finite. The inspector adds the editable `S_boresight at R (m)` field and the same readout lines.
- **Output pin label:** the constructor sets the output pin label to `kOutputPinLabel` (`"radiated (isotropic-equiv.)"`) via `setNodePinLabels()`, because the output Spectrum's tone powers are EIRPs, not conducted watts. The analyzer legend suffix for a probed antenna output (`update_dsp()` in `app/src/app.cpp`) carries the same wording.
- The engine passes through `frequencies`, `phase_deg`, `fs_Hz`, `is_complex_baseband`, and `out_of_band` from its input (the attenuator precedent) and keeps the output grid on a `buildDefaultFrequencyGrid` when unconnected.
- `serialize()`/`deserialize()` store exactly `gain_dBi`, `feed_loss_dB`, `polarization`, `reference_distance_m`; missing keys fall back to the defaults.

## Work Guidance

- Gain is a pure scalar application: do not add noise, compression, or frequency-dependent behaviour here. A pattern file later replaces `gain_dBi` with a direction-dependent value (additive change; see TRS-71 §5).
- The polarization string carries no physics in this version.

## Verification

- `cmake --build build && ctest --test-dir build` must pass with zero failures; the engine's cases live in `tests/test_antenna.cpp` (`[antenna]`), and the app-level probed-antenna readout line is verified in `tests/test_node_hover_snr.cpp` (`[app][antenna]`, `test_node_editor` group).
- The dedicated AntennaWidget surface (TRS-78) is verified in `tests/test_antenna_widget.cpp` (`[antenna][ui]`): link-derived TX/RX badges, the radiated readout row, and the out-of-range-value field contract, drawn in headless ImGui frames.

## Child DOX Index

No child docs. `antenna/` is a flat directory.
