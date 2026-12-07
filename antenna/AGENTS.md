# antenna — AGENTS.md

## Purpose

Own the `AntennaEngine`: a one-port transducer at the end of an RF chain that applies its effective gain to the conducted Spectrum.

## Ownership

- `include/antenna_engine.h` + `src/antenna_engine.cpp` — `AntennaEngine` (1 input, 1 output, `type_name() == "antenna"`): fields `gain_dBi` (boresight realised gain, default 0), `feed_loss_dB` (default 0), `polarization` (free-text label only); `effectiveGain_dB()` is `gain_dBi - feed_loss_dB`
- `CMakeLists.txt` — `simulator::antenna_engine` static target

## Local Contracts

- **Semantics (TX/RX):** the antenna is a one-port transducer. Direction is a link-level fact, not a pin property: a link into its input marks it TX (a generator feeds the conducted chain); a link out of its output marks it RX (the antenna feeds a receiver chain). Both may coexist on one node (a bistatic/full-duplex setup) — the engine is a pure scalar-gain pass-through, so that loop is coherent; the policy does not forbid it. Its input pin takes the conducted feed from the chain; its output pin carries the same Spectrum with the effective gain applied to every tone and noise bin, and is linkable like any other output. `graphLinkAllowed()` adds no antenna-specific rule; the only refusal for an antenna source is the pre-existing ADC-only PFB rule.
- **Output definition:** a normal conducted-format Spectrum whose tone power is that tone's boresight EIRP (isotropic-equivalent). Probes, the Power Meter, and every downstream consumer read it unchanged.
- **No added noise:** `noise_added_W` stays zero on every bin. This is a deliberate, documented simplification — kT(1-G) is unphysical for a gain element that does not receive a field; sky/ground noise enters later with the RF-environment feature (TRS-71 report §6).
- The engine passes through `frequencies`, `phase_deg`, `fs_Hz`, `is_complex_baseband`, and `out_of_band` from its input (the attenuator precedent) and keeps the output grid on a `buildDefaultFrequencyGrid` when unconnected.
- `serialize()`/`deserialize()` store exactly `gain_dBi`, `feed_loss_dB`, `polarization`; missing keys fall back to the defaults.

## Work Guidance

- Gain is a pure scalar application: do not add noise, compression, or frequency-dependent behaviour here. A pattern file later replaces `gain_dBi` with a direction-dependent value (additive change; see TRS-71 §5).
- The polarization string carries no physics in this version.

## Verification

- `cmake --build build && ctest --test-dir build` must pass with zero failures; the engine's cases live in `tests/test_antenna.cpp` (`[antenna]` tag).

## Child DOX Index

No child docs. `antenna/` is a flat directory.
