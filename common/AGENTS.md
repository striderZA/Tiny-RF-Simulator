# common — AGENTS.md

## Purpose

Own the header-only data model shared by all RF Simulator modules: `SignalNode`, `Spectrum`, `IComponentEngine`, `ViewManager`, `Group`, `GroupBoundaryPin`, and the math utilities in `common.h`.

## Ownership

- `common/common.h` — `MIN_FREQ`, `MAX_FREQ`, `MIN_POWER`, `MAX_POWER`, `DEFAULT_VBW`, `DEFAULT_RBW`, physical constants (`k`, `T`, `R`), `dbToLinear`, `calculateNoiseTemp`, `addedNoiseDensity_W_per_Hz`, `buildDefaultFrequencyGrid`
- `common/signal_node.h` — `SignalNode` (input + output spectra + view_enabled)
- `common/spectrum.h` — `Spectrum` (frequencies, tones, noise vectors, phase, generation counter, per-object `identity`, `fs_Hz`, `is_complex_baseband`) and `Peak`; also the free helpers `conjugateSymmetricExpand()` for expanding real-domain tones into +-fc conjugate-symmetric pairs and `coherentToneWatts()`, which combines tone copies within 4 ulps of the largest tone frequency in the list as phasors (used by the analyzer and power meter; the receiver's `tonePower` keeps its own `closeFrequency` tolerance and phasor sum)
- `common/component_guid.h` — `simulator::component_guid`: `generate()` (random RFC 4122 version-4 GUID), `isStable()` (the one sanitation gate the matcher and the serializer validate with), and `fallbackFor()` (the in-memory live-circuit identity; never written to a file)
- `common/sha256.h` — `simulator::sha256::hex()` (header-only FIPS 180-4 SHA-256, 64-char lowercase hex): the v3 project container's per-part digests, so the writer and reader can never drift to different hash code and external tools can verify a manifest
- `common/component_interface.h` — `IComponentEngine` (DSP engine contract; pure-virtual `type_name()` is the registry dispatch key and default `antennaRole()` is -1; `AntennaEngine` reports TX=0 or RX=1)
- `common/graph_link_policy.h` — shared physical link rule used by canvas creation, project restoration, the `agent` API, and `test_flow`: RX antenna inputs accept generator or TX-antenna output only; RX outputs can feed ordinary stages but not another RX antenna; TX keeps the historic link behavior; PFB channelizers accept ADC outputs only. The DSP rewire pass that applies the same policy lives in `node_graph/src/rewire.cpp`.
- `common/multi_input_invalidation.h` — fixed-size pointer/generation snapshots for the N:1 switches and combiners; parameter dirtiness remains engine-owned and snapshots are refreshed only when recomputing.
- `common/passive_port_network.h` — shared N-port passive routing for the circulator, isolator, and directional coupler: per-output compatible-grid/domain refusal across only nonzero-gain contributing inputs, per-output port routing with tone gain, per-output metadata and dominant-input bin phase, unioned out-of-band marks, and combiner-style passive noise (`Σ gain·noise_in` plus 290 K absent-input terminations and `kT·max(0, 1 − Σ gain)`).
- `common/view_manager.h` — `ViewManager` (registry of `SignalNode*`)
- `common/include/group.h` — `Group` and `GroupBoundaryPin` (subcircuit grouping data)
- `common/iq_stream.h` — `IQStream` (used by the digital chain)
- `common/nonlinear_model.h` — amplifier compression, harmonics, IMD, and optional per-frequency OIP3/OIP2; `PassiveNonlinearity` shares output-referred settings and third-order processing of already-transferred tones between switches and digital step attenuators.
- `common/group_delay.h` — `rf_dsp::unwrapPhaseDeg()`, `groupDelaySeconds()` (`-(1/360)·dφ/df`, centred interior and one-sided edges), and `bandRippleDb()`; shared by the S-parameter viewer, Network Analyzer, and RF budget
- `common/band_power.h` — `rf_power::Band`, `rf_power::BandPower` (with `Error` naming an invalid reason), `validFrequencyGrid()`, and `bandPower()`: one spectrum's true power inside a band from coherent tone groups plus `noise_total_W × bin width`; shared by the analyzer channel-power/OBW measurements, the test-flow band metrics, and the Power Meter's whole-grid total
- `common/session_state.h` — Windows `app.ini` persistence
- `common/settings_store.h` + `common/src/settings_store.cpp` — cross-platform INI settings (`SettingsStore`, `simulator::settings_store` static target beside the INTERFACE `common`)
- `common/CMakeLists.txt` — `simulator::common` INTERFACE library exposing all of the above

## Local Contracts

- All headers are `pragma once`; the directory forms a single `simulator::common` INTERFACE CMake target. `SettingsStore` is the exception: its implementation lives in `common/src/settings_store.cpp` and ships as the separate `simulator::settings_store` static target with the same include directories, so headers still resolve uniformly.
- Engines (in other modules) include `signal_node.h` and `component_interface.h`. Widgets additionally include nothing from `common/` directly; they receive `SignalNode&` references via `IComponentEngine`.
- File-backed engines implement `captureFileBackedState()` and `restoreFileBackedState()` to preserve loaded in-memory RF data across test-flow deserialization, independently of later disk changes. The default engine has no file-backed state.
- `pinnedFileState()` / `setPinnedFileState()` transfer resolved immutable configuration through scratch clones and editor history. `copyConfigurationFrom()` applies scalar JSON before installing that state; neither the state transfer nor DSA deserialization reads import paths.
- `IComponentEngine::conditionSnapshot()` is the typing snapshot for parameter writes and Test Flow slot kinds. It defaults to `serialize()`; an engine overrides it only to widen a slot that takes fractional values (ADC `decimation`). It is never persisted: saved state and flow boundary capture/restore use `serialize()`; runner failure rollback deserializes the `conditionSnapshot()` baseline, and typing reads the snapshot.
- `sparamMode()` exposes the mode setting, not proof of usable data. Read it with `sparamDataPtr()` to distinguish loaded data from a picker enabled before any file has loaded.
- `Group` is consumed by `NodeGraphEngine` and `NodeGraphWidget`. It is *not* consumed by any DSP engine — groups are a visual layer.
- `SessionState` defaults to `<exe_dir>/app.ini` on Windows, accepts an explicit `std::filesystem::path`, and uses wide Win32 path/profile APIs. Narrow section/key/value/default strings preserve the legacy active-Windows-ACP byte semantics (`CP_ACP`) when converted to and from UTF-16; they are not UTF-8. Profile reads grow dynamically from 256 to a 32,768-wide-character cap. Persistence remains a no-op off Windows, where `load()` returns the caller's default. Existing ANSI `app.ini` files are not migrated. `savePan`/`loadPan` add a typed `[Viewport]` entry (`"x,y"`, written with `%.9g` for an exact binary32 round-trip): a missing or malformed entry reads as `std::nullopt`, which is also the off-Windows result, so a caller leaves its live value untouched.
- `SettingsStore` (`common/settings_store.h`) is the cross-platform UTF-8 counterpart of `SessionState` for user settings, not view state. The two stores are deliberately not merged: `SessionState` keeps what it already persists (Windows-only `app.ini`). Same section/key API (`save/load/loadBool/saveBool`). Default location: `%APPDATA%\rf-sim\settings.ini` on Windows (exe-relative `settings.ini` when `APPDATA` is unset), `~/Library/Application Support/rf-sim/settings.ini` on macOS, `${XDG_CONFIG_HOME:-$HOME/.config}/rf-sim/settings.ini` on Linux. INI: `[section]`, `key=value` (trimmed), UTF-8, `;`/`#` comment lines, values may contain `;`/`#`. A save rewrites the file atomically (sibling `.tmp` + `MoveFileExW(MOVEFILE_REPLACE_EXISTING)` on Windows, `rename` elsewhere), updating a set key in place inside its section, appending new keys to their section's end (a new section after the last), and preserving every other line verbatim — unknown sections, keys, comments, and unparseable lines included. A missing file reads as defaults; an unreadable file logs one warning and reads as defaults.
- `common/band_power.h` is the one true band-power path. It reads a spectrum's stored tones (`coherentToneWatts()`) and noise density (`noise_total_W × bin width`), never an RBW-normalized display trace: summing RBW-filtered bins over a band overcounts noise by ENBW/bin width. The analyzer's Channel Power and OBW blocks and the test-flow band metrics use it; do not add another band-integration loop.
- `Spectrum::noise_total_W` is the authoritative output noise density. It is normally `noise_W + noise_added_W`; a model with large signed terms that nearly cancel may compute the equivalent total directly to preserve precision. Consumers must read `noise_total_W`, not reconstruct it from the two parts.
- `NonlinearModel` marks generated harmonics and IMD using `Spectrum::Tone::is_distortion`; analog tone copies and mixer translations retain the flag. Fundamental compression still applies. Single Conversion ignores flagged tones even when they coincide with the wanted RF or IF; ordinary power and spectrum consumers still count them.
- `NonlinearModel::process()` uses the scalar intercepts for every product unless it receives an `Oip3Fn` or an `Oip2Fn`. With `Oip3Fn`, each harmonic uses the OIP3 at the frequency of the tone it comes from, and each IM3 product uses the OIP3 at the fundamental it squares (`2f1 ± f2` uses `f1`, `2f2 ± f1` uses `f2`). With `Oip2Fn`, each harmonic uses the OIP2 at its own tone. Each IM2 product uses the lower of its two tones' OIP2 (the larger second-order coefficient): the worst case, a design choice rather than a derivation from the model. A non-finite value from either function falls back to the scalar. Without the functions, the scalar path is unchanged. `tone_compression_dB` has one value per input tone, in input order: the closed-form cubic `20·log10(1 − Pout/OIP3)` at that tone's own output power, against the OIP3 at its frequency with `Oip3Fn` (the scalar otherwise). Each engine applies a tone's value to that tone's fundamental only. The values are not derived from the distortion products. Each headroom is floored at 1/√2, so compression never falls below -3.01 dB. Total distortion is capped at half the fundamental: beyond that, all products are scaled by one factor, so no product exceeds the fundamental. No sentinel is returned.

### Group Delay and Flatness Contract

- `common/group_delay.h` (`rf_dsp`) owns the shared phase math: `unwrapPhaseDeg()` removes 360° jumps, `groupDelaySeconds()` is `-(1/360)·dφ_deg/df` with a centred interior difference and one-sided edges, and `bandRippleDb()` is the in-band peak-to-peak with fewer than two points reading NaN. Group delay is NaN at a point with no value; a finite point beside a gap uses its one remaining neighbour.
- The S-Parameter Viewer model stores unwrapped phase and derives `Trace::group_delay_s` on load; the plot switches between magnitude, phase, and group delay, and markers stay on the magnitude plot because they are placed in dB.
- The Network Analyzer publishes `groupDelayS()` from the same measured tone phases as gain, with no value where the point has none. The RF budget's `RfBudgetOutputFigures::gain_ripple_dB` is the in-band peak-to-peak of the last stage's cumulative gain, shown in the worst-case table and in the agent `figures` summary.

## Work Guidance

- Changes to `SignalNode` or `Spectrum` affect every engine. Update all engines' `update()` and tests.
- `Spectrum::identity` changes on construction and copy-construction and is kept on assignment. Caches or history keyed by a `Spectrum` must also record `identity`, because an address can be reused by a new object.
- `Spectrum::is_complex_baseband` (default `false`) marks spectra downstream of an ADC's DDC (complex baseband/IQ); every pass-through engine propagates it from its input exactly like `fs_Hz`. Only `AdcEngine`'s output sets it to `true`. `conjugateSymmetricExpand()` is used for real-domain rendering and at the real-to-complex ADC boundary; other interior DSP (generator, `nonlinear_model.h`, gain/filter/S-param stages, mixer) must keep operating on the collapsed single-entry-per-tone representation.
- The Combiner never resamples or mixes domains: it refuses the combine (zero output, logged, reason in `hoverSummary()`) when input grids differ or one input is complex-baseband and the other is not.
- `IComponentEngine::type_name()` is an intentional pure virtual returning the canonical lowercase type key (e.g. `"amplifier"`); every engine — including new ones — MUST implement it, and the key must match the `ComponentTypeRegistry` row's `type`.
- New virtual members on `IComponentEngine` (other than `type_name()`, which is intentionally pure) must keep a default implementation that preserves backward compat for all existing engines.
- New headers in `common/` or `common/include/` are exposed automatically through the `simulator::common` INTERFACE target's include directories (both directories are added explicitly; there is no glob) — no CMake edit is required for a new header.

## Verification

- `cmake --build build && ctest --test-dir build` must pass with zero failures.
- All existing engines must still compile against modified `IComponentEngine`.

## Child DOX Index

No child docs. `common/` is a flat directory.
