# antenna — AGENTS.md

## Purpose

Own `AntennaEngine`, the role-aware one-input/one-output antenna path: TX converts conducted feed to radiated EIRP; RX takes generator EIRP and applies receive gain and optional path loss to circuit-side output.

## Ownership

- `include/antenna_engine.h` + `src/antenna_engine.cpp` — `AntennaEngine` (`type_name() == "antenna"`): persisted role TX/RX (legacy default TX); `gain_dBi` (boresight gain, default 0), `feed_loss_dB` (default 0), `path_loss_mode` (none/explicit dB/free-space, default none), `path_loss_dB` (default 0), `distance_m` (default 1 m), polarization label, and `reference_distance_m` (TX display default 100 m); transfer is `gain_dBi - feed_loss_dB` minus RX path loss.
- `CMakeLists.txt` — `simulator::antenna_engine` static target

## Local Contracts

- **Role and direction:** role is explicit serialized engine state, never inferred from links. TX retains the historic input-to-radiated-output behavior. RX accepts a generator output at its `EIRP source` input and emits received circuit-side output; `graphLinkAllowed()` rejects non-generator sources into RX. `EditorCommands::setComponentParams()` refuses switching a linked TX antenna to RX while any non-generator source remains connected; disconnect that source first. The inspector dispatches to separate TX/RX widget surfaces. Legacy components without `role` load as TX.
- **EIRP reference plane:** a generator directly feeding an RX antenna provides EIRP at the generator output; RX output is `EIRP + gain_dBi - feed_loss_dB - path_loss_dB`. TX output remains input plus effective gain and is isotropic-equivalent radiated power.
- **RX path loss:** `path_loss_mode` is none, explicit dB loss, or free-space distance. Free-space loss is `20·log10(4π·distance_m·frequency_Hz/c)` with `c = 299792458 m/s`, evaluated per tone and output noise bin. Distance must be finite and positive; explicit loss must be finite and non-negative. In free-space mode, non-finite or non-positive frequency is unavailable: the tone is output at −∞ dBm and the bin's noise power is zero. Invalid persisted values fall back to distance 1 m and loss 0 dB. `reference_distance_m` remains TX density-display-only and never attenuates either role.
- **Noise and Spectrum:** no antenna noise is added (`noise_added_W` is zero). RX scales input noise by the same frequency-specific transfer as tones. Both roles preserve frequency grid, phases, sample rate, domain flag, and out-of-band marks.
- **Role-specific readouts:** TX exposes `portPower_dBm()`, `eirp_dBm()`, and `boresightDensityAtReference()`; density is readout-only (`EIRP_W/(4πR²)`). RX has no EIRP/density readout and labels its output `received (circuit-side)`; hover and probe readouts report strongest-tone EIRP input, effective gain and path loss at that tone's frequency, and the received power for that same tone. TX output label remains `radiated (isotropic-equiv.)` and keeps its EIRP/density readouts.
- `serialize()` stores the original fields plus integer enum keys `role` (TX=0, RX=1), `path_loss_mode` (none=0, explicit=1, free-space=2), `path_loss_dB`, and `distance_m`. Missing keys default to TX/no loss/0 dB/1 m; `reference_distance_m` remains 100 m when absent.

## Work Guidance

- Path-loss calculations apply only in RX. Do not add patterns, polarization physics, mismatch, or antenna-added noise. `reference_distance_m` is never propagation distance.

## Verification

- `ctest --test-dir build -R '^test_passive_components$' --output-on-failure` covers TX EIRP and legacy defaults, RX explicit/free-space loss per tone and bin, invalid inputs/frequencies, serialization, readouts, and Spectrum pass-through.
- `ctest --test-dir build -R '^test_node_graph$' --output-on-failure` covers RX generator-source policy and ordinary receiver outputs. `ctest --test-dir build -R '^test_editor_app$' --output-on-failure` covers refused role changes with a linked non-generator source and undoable changes with a generator source; `test_node_editor` covers role-specific probe labels/readouts.
- `ctest --test-dir build -R '^test_antenna_widget$' --output-on-failure` covers explicit role badges, distinct TX/RX inspector surfaces, their readouts, and the out-of-range field contract.

## Child DOX Index

No child docs. `antenna/` is a flat directory.
