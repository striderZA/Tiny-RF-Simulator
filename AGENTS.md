# AGENTS.md

AI coding agent guidance for the RF Simulator codebase.

Human conventions (setup, build, testing, style, git, CI, and release) live in [CONTRIBUTING.md](CONTRIBUTING.md). Read it before changing code. Other references: [README.md](README.md) for the overview, [`.clang-format`](.clang-format) for style rules, and [openwiki/architecture/overview.md](openwiki/architecture/overview.md) for the generated architecture reference (retrieval only, not binding).
- The app icon is the approved Spectrum Bars artwork in `assets/icons/`: 16, 32, and 48 px are distinct native designs; the 256 px icon is an integer enlargement of the 32 px design. Keep the Windows ICO, GLFW RGBA arrays in `core/src/spectrum_bars_pixels.h`, and Linux desktop icons consistent with those sources; do not smooth their pixels.

# DOX framework

DOX is this repository's AGENTS.md hierarchy. Agents follow it on every edit.

## Core Contract

- Within the DOX hierarchy, AGENTS.md files are binding work contracts for their subtrees. `.agents/` and `.githooks/` are outside DOX and MUST NOT contain AGENTS.md.
- Work products, source materials, instructions, records, assets, and durable docs must stay understandable from the nearest applicable AGENTS.md plus every parent AGENTS.md above it.
- Parents hold broad rules and a Child DOX Index. Children hold local rules. A child may tighten a parent rule and never weaken DOX.

## Read Before Editing

1. Read the root AGENTS.md.
2. List every file and folder you expect to touch.
3. Walk from the root to each target path, reading every AGENTS.md on the route. When a parent index lists a child whose scope contains the path, read that child and continue.
4. The nearest AGENTS.md is the local contract. If docs conflict, the closer doc controls local details.

Re-read the applicable chain in the current session. Do not rely on memory.

## Update After Editing

Every meaningful change ends with a DOX pass:

1. Re-check the changed paths against the DOX chain.
2. Update the nearest owning AGENTS.md when purpose, scope, ownership, structure, contracts, workflows, inputs, outputs, permissions, side effects, artifacts, a user behavior preference, or the AGENTS.md set (creation, deletion, move, rename, index) changes.
3. Update parents when their structure, ownership, workflow, or child index changes. Update children when a parent change alters their local rules.
4. Refresh every affected Child DOX Index, and delete stale or contradictory text immediately.
5. Run existing verification when relevant. Report any doc left unchanged, and why.

A change that alters no behavior or contract may leave docs unchanged, but the DOX pass still happens.

## Hierarchy and Child Docs

- The root is the DOX rail: project-wide rules, global preferences, durable workflow rules, and the top-level Child DOX Index.
- A child owns its domain rules and its own index. Each parent says what its direct children cover and what stays with the parent.
- Create a child AGENTS.md when a folder becomes a durable boundary with its own purpose, rules, responsibilities, workflow, materials, or quality standards.
- DOX excludes `.agents/` and `.githooks/`. They MUST NOT contain AGENTS.md and must not appear in a Child DOX Index. Their rules live in Agent Rules (skills), CONTRIBUTING.md (hooks), and `.gitignore` (agent-folder ignore rules).
- Sections, in order: Purpose, Ownership, Local Contracts, Work Guidance, Verification, Child DOX Index. Work Guidance names current standards only. Verification names checks that exist. Leave either empty if none exist.
- Work Guidance must reflect the current standards of the project or user instructions; if there are no specific standards or instructions yet, leave it empty
- Verification must reflect an existing check; if no verification framework exists yet, leave it empty and update it when one exists
- The closer a doc is to the work, the more specific and practical it must be

## Style

- Concise, current, operational. Document stable contracts, not diary entries. Delete stale notes instead of explaining history.
- Trim obvious statements, repeated rules, misplaced detail, and warnings for risks that no longer exist.
- Broad rules belong in parents and concrete details in children. Do not copy a rule into several files; point to the owning doc.
- Do not duplicate rules across many files unless each scope needs a local version
- Prefer direct bullets with explicit names.

## Document Surfaces

| Surface | Authority | Edited by |
|---|---|---|
| AGENTS.md (this tree) | Binding subtree contracts and the DOX pass | Humans and agents, through the DOX pass |
| `.agents/skills/` and `.githooks/` | Not DOX. Skill rules: Agent Rules here. Hook rules: CONTRIBUTING.md | Humans and agents, under those rules |
| CONTRIBUTING.md | Human conventions: setup, testing, style, git, CI, release | Humans |
| `openwiki/` and the OPENWIKI block below | Generated, optional, non-binding evidence index | Humans, by manual OpenWiki regeneration after changing `openwiki/INSTRUCTIONS.md` |
| `docs/` | User documentation (plain Markdown, GitHub-browsed) plus engineering references under `docs/resources/` | Humans, per [docs/AGENTS.md](docs/AGENTS.md) |
| `WATCHDOG.yml` | Review-advisor config for tooling; not a DOX file | Tooling owner |

Link to the owning document instead of restating its rules or commands on another surface.

## Shared UI Input Contract

- `utils::inputDouble()` and `utils::inputFrequency()` (`core/include/utils.h`) bound user edits, not displayed values. A value outside the limits is shown as is, flagged (amber field, tooltip naming the range), logged once, and changed only by a user edit.
- Colour tokens live in `core/include/ui_tokens.h` (`simulator::ui_tokens`, UI-free INTERFACE target): the app's shared palette — status colours, danger tokens, the node-editor canvas chrome (`setupDarkTheme()`: editor window, grid, link, node background/outline, title bar, pins), the per-node-kind accent colours, and the design-report plot series colours (`kPlotSeries*`). `themeColor()` (`node_graph/include/node_graph_engine.h`), `rf_view_ui.h` status colours, `ui_theme.cpp` danger colours, and the design report's CSS variables all read it; a new hard-coded colour for one of those roles is a defect. The RF node body fills (`kRfBodyFill` family) stay widget-local. The canvas and analyzer share the eight probe-slot colours in `core/include/spectrum_probe_slots.h`, separate from theme tokens. Pack for ImGui with `imU32FromRgb()`.
- A user edit clamps into the limits. An edit that clamping would reverse (a `+` step on a value above the range) is ignored. An edit that clamps back onto the current value reports no change.
- Callers pass a local copy and write it back only when the helper returns true.
- Spectrum-analyzer RBW and VBW span 1 kHz to 100 MHz. The range lives at the widget's `utils::inputFrequency()` call, and its trailing `displayUnit_Hz` picks the unit. Engine setters stay unclamped so tests and API callers can drive any value.
- Spectrum-analyzer level fields: **Ref (dBm)** spans `MIN_POWER..MAX_REF_POWER_DBM` (−174..+60 dBm) and **Min level (dBm)** stays `MIN_POWER..MAX_POWER` (−174..+10 dBm). `MAX_REF_POWER_DBM` bounds only the Ref field and the engine's default `m_max_power`; `MIN_POWER` and `MAX_POWER` keep their shared limits for signal amplitudes and receiver requirements. A field edit that would put Ref at or below Min, or Min at or above Ref, is refused so the Y axis is never inverted or blank.
- Menu shortcut strings and the global key handler in `RfSimulatorApp::draw_ui()` share one source of truth: the `kShortcut*` table in `app/src/app.cpp`, consumed via `shortcutPressed()`. Never hard-code a shortcut string or a bare `IsKeyPressed` binding for a global shortcut in a second place; add a `kShortcut*` row instead. Window-scoped keys handled inside a widget stay with that widget.
- **Component rotation:** `CanvasEditCommand::Rotate90` (context menu, Edit menu, bare `R`) rotates the footprint and ports with the glyph. The optional `footprint_rot` component key stores the footprint angle; legacy `rot` stores glyph rotation and never moves legacy ports by itself. Duplicate and undo carry both fields; topology, pin IDs, and DSP remain unchanged. The design report's SVG schematic export does not rotate glyphs or ports.
- `How to Use` and the F1 key share `RfSimulatorApp::toggleHelpWindow()`: with the Utility Space group closed it opens the group with the Help window on; with the group open it flips the Help window and leaves the group alone.
- The analyzer reports noise power integrated over its effective RBW. Its sampled noise kernel is normalized per
  output bin, including sweep edges and RBWs below source-bin spacing. The tone kernel remains peak-normalized;
  changing RBW, VBW, or Avg Count clears Max Hold, Min Hold, and Video Average history.

## Spectrum Analyzer Configuration Layout Contract

- The configuration fields above the plot (Start and Stop, VBW, RBW, Trace Mode, Avg Count, Reset Hold, Ref, Min level, and Measure on) lay out in two columns when the content width reaches `twoColumnMinWidth()`, and in one column otherwise. The threshold is the sum of each column's own widest label, the gap after it, and the narrowest numeric field, plus the gap between columns. It is measured at the current font, so a larger UI font raises it; it is never a fixed pixel count.
- Two equal columns when both fit in half the width; otherwise the left column takes just what it needs and the right column takes the rest. Both layouts draw the same fields in the same order: the left column first, then the right. The **Measure on** source line spans the full width below them.
- Field widths come from the column, never from the value shown, so a value that changes width moves no field.
- The layout is view state: it does not enter `ProjectSerializer` and is not undo. `SpectrumAnalyzerWidget::lastConfigLayout()` is the test seam.

## Generator Noise Temperature and Y-Factor Contract

- `SignalGeneratorEngine` emits a flat thermal floor of `k · noise_temperature_K` at every output bin, stored as self-added noise. The default is 290 K; 0 K is a noiseless source. `serialize()` stores `noise_temperature_K`, the registry exposes it as a state field, and the Inspector derives and shows the ENR over 290 K through the shared `noiseTemperatureEnrDb()` in `common/common.h`.
- The Network Analyzer's **Noise figure mode** is `kT` (default) or `YFactor`. Y-factor runs the isolated chain cold (290 K) and hot (`T · (1 + 10^(ENR/10))`) and computes `NF = ENR − 10·log10(Y − 1)` from the two output noise powers; `kT` keeps `10·log10(P_out / (G·kT))`. Both modes inherit the gain point's tone choice and read NaN where gain is unavailable. Their figures agree only where each output point carries one input frequency; a mixer's double-sideband image summation breaks the single-source Y-factor assumption.
- The Y-factor ENR belongs to the analyzer's synthetic source, not the generator at Point A, because the analyzer replaces that source's output. The mode and ENR serialize with the project; each control edit is its own dirty and undo step.

## Spectrum Analyzer Single-Sided Contract

- **Spectrum** (Double-sided | Single-sided) is view state: not project data, not dirty, not undo. Changing it clears Max Hold, Min Hold, and Video Average history, as RBW and VBW do.
- Single-sided folds a real-domain trace. Each tone moves to `+|f|` at full power, its phase negated for `f < 0`, and tones on one `|f|` add as phasors (`coherentToneWatts`). Each non-negative bin reads twice its own noise density; the `-f` bin is not read. A folded bin is therefore +3.01 dB over its double-sided reading on any grid, even where a mirror bin is absent. 0 Hz is not doubled.
- Complex-baseband (ADC/PFB) traces are never folded. The axis keeps their negative half, and the plot starts at 0 Hz only when no probed trace is complex-baseband.
- `SpectrumAnalyzerEngine::spectrumComponents()` is the single per-spectrum path for the display, readout, average noise, and holds. The SNR probe (`computeStrongestToneSNRdB`) stays on stored double-sided data.
- The view does not change agent `measure_port` output, which reports stored tone power and noise. Its "3.01 dB above the displayed peak" note describes the double-sided display.
- The plot start stays below the stop. `plotStartFrequency()` returns 0 Hz only while it lies below the stop; a span ending at or below 0 Hz keeps its own start, and `singleSidedSpanHidesFold()` makes the panel warn in amber. Ctrl+click placement is skipped when the span has no placeable range.
- Switching to Single-sided calls `MarkerModel::foldNegativeFrequencies()`, which moves a marker on a negative frequency to `+|f|`. Every change of the Spectrum view calls `clearPeakCaches()`, so Next Peak adopts the new readout trace.

## Spectrum Analyzer Legend Contract

- The legend finds the plotted trace's probe by `(node, output index)`, not by node registration order. When a node is probed at two outputs, the last resolved probe chooses the plotted output.
- A trace's colour slot is assigned once per probe identity and kept while that probe exists. A removed probe frees its slot for a later probe. `RfSimulatorApp` hands `SpectrumAnalyzerWidget::setProbes()` one ordered list of pin records carrying the resolved output identity, label, graph colour slot and antenna readout. The canvas uses the same graph colour slots, independent of node registration order. The analyzer shows the current probe count against the hard limit of eight.
- Unresolved pins count toward the eight-pin limit (`Probes (n/8)` shows the pin count) but carry no trace, label, or measurement identity: `SpectrumAnalyzerWidget::setProbes()` keeps only resolved probes. The legend takes each trace's label and colour from its own probe (`probeForNode()`), and the Measure-on picker, the Probes list, and antenna readout numbers index that same resolved list. A disconnected input ahead of a resolved probe therefore cannot shift a later probe's label, colour, or measurement. With only unresolved pins the Probes line reads `no connected probe`.
- Trace visibility is keyed by node, so adding or removing a probe never resets another trace's hidden state. `SpectrumAnalyzerWidget::legendEntries()` is the test seam for the drawn legend.
- A probed antenna legend suffix comes from its persisted role: TX uses `radiated (isotropic-equiv.)` and a P_in/EIRP/boresight-density readout; RX uses `received (circuit-side)` and reports EIRP input plus received power, never EIRP or density. The TX density is readout-only and never enters Spectrum bins; `antenna/AGENTS.md` owns the calculation and role contract.

## Spectrum Analyzer Measurement Contract

- **Measure on** is view state, not project data: it does not enter `ProjectSerializer`, does not mark the project dirty, and is not undo.
- `MeasurementSelection` (`spectrum_analyzer/include/spectrum_analyzer_measurement.h`, UI-free) owns the chosen probe identity `(node pointer, output index)` and resolves it against the current probe list and trace visibility. Identity survives reordering, so adding or removing another probe does not retarget the selection.
- `All visible` (no selection) keeps the combined readout. A chosen probe scopes Peak, average noise, markers, Snap to Peak, and Next Peak to that probe's own trace on its own grid. Held values still advance for every probe.
- A chosen probe that is hidden or removed resolves to the all-visible readout with `Fallback::Hidden` or `Fallback::Removed`, and the panel readout names the reason. Showing or re-probing the trace resumes the selection.
- Changing the measurement source clears every marker's cached peak list (`MarkerModel::clearPeakCaches()`), so Next Peak adopts the selected trace's peaks rather than cycling the previous source's.
- A node probed at two outputs keeps one probe slot per output; the selected output's spectrum is added to the readout set even though the active-node list holds only the node's last-probed output.

## Spectrum Analyzer Marker Contract

- Markers are view state, never project data: they do not enter `ProjectSerializer`, do not mark the project dirty, and are not undo records.
- `MarkerModel` (`spectrum_analyzer/include/spectrum_analyzer_markers.h`, UI-free) owns positions, selection, delta flags, per-marker peak caches, and the session token. M1 (index 0) is the reference and always reads absolute; delta markers read frequency and dB offsets from it, and report an unavailable reference while M1 is off.
- Marker readouts resolve to the nearest bin of the same jitter-free combined visible-trace axis as the Peak readout, so they follow trace visibility, Max Hold/Min Hold, and Video Avg.
- A manual move (drag, Ctrl+click placement, or a peak-table row selection) clears that marker's cached peak list; re-placing the current value keeps it, so the widget's per-frame drag-line update does not invalidate Next Peak.
- `RfSimulatorApp` persists the marker session token under `[SpectrumAnalyzer] Markers` through `SessionState` (Windows only), like window visibility.
- Marker lines draw at `SpectrumAnalyzerWidget::kMarkerLineWidthPx` (1 px hairline, defined in the widget header beside the marker colours) whether selected or not, so a tone stays visible under and beside the line; identification stays with the marker's colour, circle point, label, and the drag tool's end ticks. The S-Parameter Viewer's markers share the value through `SParameterViewerWidget::kMarkerLineWidthPx`.

## Spectrum Analyzer Peak Table Contract

- `PeakTableModel` (`spectrum_analyzer/include/spectrum_analyzer_peak_table.h`, UI-free) owns the show/hide flag, the up-to-five rows, and the selected row. Rows come from `findPeaks()` on the same jitter-free readout trace as Peak and the markers, so they follow **Measure on**, trace visibility, and Max Hold, Min Hold, and Video Avg.
- Rows are sorted by descending amplitude. Row 1 is the strongest peak and anchors every delta column at zero; the other rows read their frequency and dB offsets from it.
- Selecting a row, or stepping with `PeakTableModel::step()`, moves the selected marker onto that peak and enables the marker first. Selection clamps to a shrinking search and wraps when stepping.
- The table is view state: it does not enter `ProjectSerializer`, does not mark the project dirty, and is not undo. `RfSimulatorApp` persists its visibility under `[SpectrumAnalyzer] PeakTable` through `SessionState` (Windows only).

## Spectrum Analyzer Harmonic Measurement Contract

- `HarmonicModel` (`spectrum_analyzer/include/spectrum_analyzer_harmonics.h`, UI-free) owns the show/hide flag, the `useMarker()` switch, the search rules, and the last result; the widget supplies the selected marker's frequency.
- The measurement reads the same jitter-free readout trace/axis as Peak and the markers, so it follows **Measure on**, trace visibility, and Max Hold, Min Hold, and Video Avg.
- The fundamental is the strongest tone-like peak at least `kPeakClearance_dB` (6 dB) above the trace median, or the supplied marker frequency taken as given. A tone-like peak is a local maximum (a two-bin plateau counts, a flat run does not) with a 6 dB dip on both sides within one RBW (at least one bin). The search is sign-agnostic: a one-sided complex-baseband trace measures a negative-frequency tone, and on a mirrored real-domain trace an exact `+-f` tie prefers the positive image. A raised noise band is not a peak and reads `NoFundamental`, as does a 0 Hz fundamental (a marker left at the axis midpoint, or a dc tone), which has no harmonic sequence.
- Harmonics are searched within `max(rbw/2, bin width)` of `n*f0`. The displayed-span check runs first (`OutOfSpan`), then the resolution rule (`half_window >= |f0|/2` is `Unresolved`, and `Entry::rbw_limited` says whether the RBW or the bin spacing is the limit), then the peak must clear the same noise-floor threshold (`NotFound`). A fundamental with no clear tone is `NoFundamental`; a supplied marker outside the span is `FundamentalOutOfSpan`. The statuses are reported, never guessed.
- The block is view state: it does not enter `ProjectSerializer`, does not mark the project dirty, and is not undo. `RfSimulatorApp` persists its visibility under `[SpectrumAnalyzer] Harmonics` through `SessionState` (Windows only); the marker-fundamental switch is session-only.

## Spectrum Analyzer IM3 Measurement Contract

- `Im3Model` (`spectrum_analyzer/include/spectrum_analyzer_im3.h`, UI-free) owns the show/hide flag, the `useMarkers()` switch, the tone and product search rules, and the last result; the widget supplies the two marker frequencies and owns presentation.
- The measurement reads the same jitter-free readout trace/axis as Peak and the markers, so it follows **Measure on**, trace visibility, and Max Hold, Min Hold, and Video Avg.
- Auto-detection takes the two strongest tone-like peaks under the harmonic rule (a local maximum 6 dB clear of the trace median with a 6 dB dip on both sides within one RBW). A negative peak that mirrors a near-equal positive peak is the same tone's real-domain image and is not a second tone; a one-sided complex-baseband trace keeps its negative tones. The pair is ordered by frequency (f1 lower); equal levels resolve lower frequency first. Fewer than two peaks is `NeedTwoTones`.
- Supplied M1/M2 frequencies are taken as given and ordered by frequency. Either outside the span is `TonesOutOfSpan`; equal frequencies, or 0 Hz, are `NeedTwoTones`.
- Products `2*f1-f2` (nearest f1) and `2*f2-f1` (nearest f2) are checked in order: outside span, unresolved (`half_window >= spacing/2`, with `rbw_limited` naming the RBW or the bin spacing), then a peak search within `max(rbw/2, bin)`; no peak above the threshold is `NotFound`. `relative_dBc` is relative to the nearest fundamental.
- TOI is a spectrum-derived output-intercept estimate `(P1 + P2 - dBc)/2`, averaged over the measured products, valid when at least one product is measured. It is not the Receiver Requirements IIP3 test.
- The block is view state: it does not enter `ProjectSerializer`, does not mark the project dirty, and is not undo. `RfSimulatorApp` persists its visibility under `[SpectrumAnalyzer] Im3` through `SessionState` (Windows only); the marker-tone switch is session-only.

## Spectrum Analyzer Channel Power and Occupied Bandwidth Contract

- `ChannelPowerModel` (`spectrum_analyzer/include/spectrum_analyzer_channel_power.h`, UI-free) owns the show/hide flag, the auto-centre switch, the main and adjacent bandwidths, the channel spacing, and the last result; the widget supplies the selected measurement source's spectra.
- It integrates `rf_power::bandPower()` over a main channel and the lower and upper adjacent channels `channelSpacing_Hz` away, so it reads true band power from the stored spectrum and never depends on RBW/VBW. It is an adjacent-channel ratio for the modelled multi-tone signal and is labelled a surrogate: it is not a modulated-waveform ACPR and does not measure EVM or a constellation.
- Bands must not overlap (spacing at least half the main plus adjacent bandwidths) and must lie inside the displayed span. A band that cannot be measured reports its status (`NoCentre`, `InvalidBands`, `OutOfSpan`, `NoPower`, `NeedSpectrum`), never a guessed value.
- `OccupiedBandwidthModel` (`spectrum_analyzer/include/spectrum_analyzer_occupied_bandwidth.h`, UI-free) owns the show/hide flag and the requested fraction. It builds a tone+noise point list from the selected spectra inside the span and reports the narrowest contiguous band holding that fraction. On a real-domain source the mirrored `+-f` clusters are separate points; set the span around the cluster to read.
- Both blocks are view state: they do not enter `ProjectSerializer`, do not mark the project dirty, and are not undo. `RfSimulatorApp` persists their visibility under `[SpectrumAnalyzer] ChannelPower` and `[SpectrumAnalyzer] OccupiedBandwidth` through `SessionState` (Windows only).
- The one band-power path is `common/band_power.h` (`rf_power::bandPower`, `rf_power::Band`); the test-flow band metrics and the Power Meter's whole-grid total use it too (`BandPower::Error` carries the reason the meter maps to its own error). Do not integrate the RBW-normalized display trace for a band power: summing those bins over a band overcounts noise by ENBW/bin width.

## Touchstone Parsing Contract

- Two-port Touchstone v2.0 files require `[Two-Port Data Order]`; the parser honors `12_21` and `21_12`. Files with three or more ports use row-major parameter order.
- A Touchstone v2 `[Number of Ports]` declaration must agree with the file suffix. Measured DSA asset import also requires at least one frequency point and finite normalized two-port values.
- Touchstone origin is read from full-line header comments before network data. An explicit `RF Simulator provenance:` tag overrides recognized legacy headers, regardless of order. Values are `measured`, `sourced`, `calculated`, and `synthetic placeholder`; conflicting or unrecognized tags leave origin undeclared. Without a tag, the parser recognizes the existing AM1143, VNA measurement, Analog Devices measured-sample and Filter Designer declarations. `SParameterData` keeps origin with the loaded samples and clears it on failed or replacement loads.
- Reference impedance: the option line `R n` sets it; v2.0 `[Reference]` overrides it and may span lines. A `[Reference]` with differing per-port values is refused and logged, since per-port renormalisation is not implemented. `R` is accepted by the parser; `SParameterData::load()` refuses a non-positive R.
- `SParameterData::load()` renormalises a uniform reference R to 50 Ω: Z = R(I−S)⁻¹(I+S), S' = (Z−50)(Z+50)⁻¹. `TouchstoneParser::parse()` returns file values and the file reference unchanged.
- `SParameterData::installGainProfile()` installs an in-memory 2-port response without a file (S21 = the given linear gains, S11/S12/S22 = 0). The S21 Profile component builds its table this way; interpolation, edge hold, and out-of-band marking are the file path's.
- The agent `data_file_read` tool reports raw file samples with `reference_impedance_ohm`; it does not renormalise. Read the reference field to interpret them.

## S-parameter Contract

- `SParameterData::interpolate()` evaluates negative frequencies at `|f|` and returns the conjugate response, matching a real-valued network's frequency symmetry.
- `SParameterData::applyToTone()` and `SParameterData::applyToBinPhase()` are the single application path for a forward coefficient: tone power and phase, and the per-bin phase `input phase + arg(S)`. File-backed engines, including the RF switches, use them; do not inline `arg(S)`/`10*log10` math in an engine.

## Group Delay and Flatness Contract

- `common/group_delay.h` (`rf_dsp`) owns the shared phase math: `unwrapPhaseDeg()` removes 360° jumps, `groupDelaySeconds()` is `-(1/360)·dφ_deg/df` with a centred interior difference and one-sided edges, and `bandRippleDb()` is the in-band peak-to-peak with fewer than two points reading NaN. Group delay is NaN at a point with no value; a finite point beside a gap uses its one remaining neighbour.
- The S-Parameter Viewer model stores unwrapped phase and derives `Trace::group_delay_s` on load; the plot switches between magnitude, phase, and group delay, and markers stay on the magnitude plot because they are placed in dB.
- The Network Analyzer publishes `groupDelayS()` from the same measured tone phases as gain, with no value where the point has none. The RF budget's `RfBudgetOutputFigures::gain_ripple_dB` is the in-band peak-to-peak of the last stage's cumulative gain, shown in the worst-case table and in the agent `figures` summary.

## S-Parameter Viewer Contract

- `SParameterViewerModel` (`s_parameter_viewer/include/s_parameter_viewer_model.h`, UI-free) owns the added components, one trace per row-major S-parameter in each file, and the component and per-trace visibility flags. It reads files with `SParameterData::load()`; there is no second Touchstone reader.
- A trace's identity is `(component key, parameter index)`, and its colour slot is assigned once in `addComponent()`. Toggling a component or one S-parameter only changes visibility: hidden traces stay in the list with their label and colour, and `visibleEntries()` is the plot's set.
- The added list stacks horizontally: one column per component, wrapping to a further row when the panel width runs out; `SParameterViewerWidget::lastComponentListLayout()` is the test seam. It is view state: not project data, not dirty, and not undo.
- The added list and the toggles are view state: not project data, not dirty, and not undo. The panel opens from **View > S-Parameter Viewer** in the Utility Space, and `RfSimulatorApp` persists its visibility under `[WindowState] SParameterViewer` through `SessionState` (Windows only).
- Sources are library definitions with an `s_parameters` data file plus placed components whose engine overrides `IComponentEngine::sparamFilepath()` and `sparamDataPtr()`. Engine setters stay untouched; the viewer never changes a component's S-parameter mode.
- Zoom, pan, and markers are viewer view state (not project data, not dirty, not undo). A left-drag band zooms the frequency axis only (the y axis stays AutoFit); the plot pans with the middle mouse button, and the context-global ImPlot input map is set before `BeginPlot` and restored after `EndPlot` so another plot in the same frame keeps its own Pan button. `SParameterMarkerModel` (`s_parameter_viewer/include/s_parameter_viewer_markers.h`, UI-free) owns the M1..M4 markers; the readout resolves on the first visible trace's own grid, re-resolved every frame so hiding or removing that trace retargets the readout. Marker lines draw at the shared hairline default (`SParameterViewerWidget::kMarkerLineWidthPx`, 1 px, selected or not — see the Spectrum Analyzer Marker Contract). Traces carry magnitude in dB, unwrapped phase in degrees, and group delay in seconds.


## Passive Coax Noise

- Coax cable models a passive lossy stage at 290 K: each output bin is input noise times power gain plus `kT(1−gain)`.

## Passive Splitter and Combiner Noise

- Splitter outputs pass `gain·noise_in` and add `kT(1−gain)` per bin, the attenuator model at the split gain (0.5, −3.01 dB). A kT input reads NF 3.01 dB. S-parameter mode uses per-output `|S2,1|²` / `|S3,1|²` as the gain (row-major 3-port, output row, input column 0); only a loaded 3-port file enables the mode, any other file or a failed load falls back to manual mode. A flat −3 dB 3-port file reproduces manual mode exactly.
- Combiner noise per bin is `Σ gain_i·noise_i` over connected inputs, plus `kT·max(0, 1 − Σ gain_i)`, plus `gain_i·kT` for each absent input (a 290 K termination). Manual mode uses nominal gain 0.5 per input; S-parameter mode uses `|S31|²` and `|S32|²`, and bin phase follows input 0 through S31. Both combiner sizes use the private `writeCombinerBinNoise()` helper but retain their arithmetic order: 2:1 subtracts each gain from unity before adding terminations; 4:1 sums gains first and adds the passive term last. A wired empty input is never a thermal termination; 2:1 includes it in compatibility checks, while 4:1 skips it in those checks.
- The 1:4 splitter uses gain 0.25 per output; the 4:1 combiner uses gain 0.25 per input with the same termination and passive-noise rule. Both accept only five-port S-parameter files: splitter outputs use matrix row 1–4, column 0; combiner inputs use row 4, columns 0–3, matching the corresponding two-way engines. Combiner tones retain phase for coherent power measurements and incompatible nonempty input grids or domains are refused.

## Digital Step Attenuator Nonlinearity Contract

- `enable_nonlinear` defaults off. `p1db_dBm` and `oip3_dBm` are component-wide and output-referred, with the same bounds and default-OIP3 derivation as the RF switches. The cubic model uses the already-transferred tones, preserves the passive noise calculation, and adds only third-order products. Ideal mode uses the active code's nominal loss; measured mode uses only its S21. An unmapped measured code remains unavailable.

## RF Switch Selected-Path Contract

- `RFSwitchEngineBase` owns configuration and selected-path transfer for all SPDT, SP3T and SP4T variants in both directions. Ideal mode uses `insertion_loss_dB`. S-parameter mode takes a Touchstone matrix with ports ordered COM, T1 through Tn and uses the selected output row and input column. Its amplitude, phase and passive noise gain replace fixed insertion loss; it holds edge values and marks uncovered selected samples. Invalid data falls back to ideal. The configured isolation path is always linear and independent of the file.
- `enable_nonlinear` defaults off. `p1db_dBm` and `oip3_dBm` are output-referred; default OIP3 (100 dBm) uses a configured P1dB plus 9.6 dB. The shared cubic model compresses already-transferred selected tones and appends third-order products after all routed fundamentals. Leakage tones neither drive the model nor receive compression. SPDT keeps its one-bin noise/phase rule.

## SP3T Switch Contract

- `rf_switch_sp3t_1to3` has one COM input and T1–T3 outputs; only the selected output receives the insertion-loss path, while the other outputs receive the isolation path. `rf_switch_sp3t_3to1` has T1–T3 inputs and one COM output; each input contributes at its selected insertion loss or unselected isolation level.
- Both engines clamp and serialize `active_throw` as 0–2 (T1–T3), with the same insertion-loss and isolation defaults and bounds as SPDT. Registry project keys are `RFSwitchSP3T1to3` and `RFSwitchSP3T3to1`; both node kinds use the switch accent and directional SPDT symbols.

- RF Budget stages support both types; 1:3 follows only its selected output, and 3:1 reaches COM only from the active input. The Network Analyzer accepts a 3:1 switch as a multi-input path component and continues to reject ordinary multi-input components.
- The 3:1 switch emits active-input tones before unselected leakage tones, preserving the selected signal when the Network Analyzer resolves coincident-frequency tones by first index.
## SP4T Switch Contract

- `rf_switch_sp4t_1to4` has one COM input and T1–T4 outputs; only the selected output receives the insertion-loss path, while the other outputs receive the isolation path. `rf_switch_sp4t_4to1` has T1–T4 inputs and one COM output; each input contributes at its selected insertion loss or unselected isolation level.
- Both engines clamp and serialize `active_throw` as 0–3 (T1–T4), with the same insertion-loss and isolation defaults and bounds as SPDT. Registry project keys are `RFSwitchSP4T1to4` and `RFSwitchSP4T4to1`; both node kinds use the switch accent and directional SPDT symbols.
- RF Budget stages support both types; 1:4 follows only its selected output, and 4:1 reaches COM only from the active input. The Network Analyzer accepts a 4:1 switch as a multi-input path component.
- The 4:1 switch emits active-input tones before unselected leakage tones, preserving the selected signal when the Network Analyzer resolves coincident-frequency tones by first index.
- The SP4T 4:1 output is refused and logged when nonempty inputs use different frequency grids or mix RF and complex-baseband domains; empty spectra on inactive throws are ignored and do not silence the selected path.

## Ideal Equalizer Gain Contract

- The ideal equalizer's gain profile is `ref_gain_dB + min(0, slope_dB_per_decade * log10(f / ref_freq_Hz))`: the gain never exceeds the reference gain, so a positive slope flattens the curve at the reference above the reference frequency. The slope stays visible below the reference frequency, and negative slopes are unchanged. The per-bin noise path uses the same clamped gain. S-parameter mode applies S21 unclamped.

## Mixer Noise Contract

- `MixerEngine` scales noise by conversion gain and deposits both independent full-gain sidebands. Real grids containing negative frequencies and complex grids use signed `f − LO` and `f + LO`; nonnegative real grids retain `|f − LO|` and `f + LO`. Complex and nonnegative-real nearest-bin behavior is unchanged. Coincident products, including LO=0, add as independent noise densities; no correlation is modelled. Mixer-added noise (NF) remains flat. The LO power that would set the real sideband split is not modelled (issue #282).
- The configured factor is `F = 10^(nf_dB/10)` and the flat output-added density is `G·k·290 K·(F−1)`, with `G` the power gain of each conversion path. On a uniform grid, two distinct equal 290 K images each depositing one full product at the IF give a one-signal kT-referred factor `F+1`; heating both gives ideal Y-factor `(F+1)/2`. Library and serialized NF values are not automatically converted between datasheet SSB/DSB conventions. The RF Budget's single-conversion image model is owned by [app/AGENTS.md](app/AGENTS.md). The Network Analyzer's Same Plane mode reads the first same-frequency output tone within 1 Hz with no conversion provenance.
- In Single Conversion, the Network Analyzer injects one RF tone per point and retains only its selected sum or absolute difference at the sole mixer; a bypass or multiple mixers are unsupported. Copies of that stimulus and product are summed coherently at Point B. The kT-referred NF includes mixer image noise and requires exact, covered samples on the contributing RF and IF planes throughout the isolated path. Converted Y-factor NF and group delay are unavailable.
- Signed real deposition clips targets outside the grid's centre endpoints and always deposits an exact-bin target there. Other midpoint ties go away from zero; a zero target goes wholly to a DC bin or splits its power equally between the nearest mirrored bins when DC lies between them. Zero and midpoint comparisons use eight machine epsilons times the largest of 1 Hz, input frequency magnitude, LO magnitude and target magnitude, with the midpoint tolerance capped at one billionth of the nearer-bin distance. Mirror matching uses eight machine epsilons times the larger central-bin magnitude, not the grid endpoints. Other ties on incomplete coverage use the same nearest-bin rule. A grid is uniform only when its adjacent spacings compare exactly equal. Otherwise bin width is half the distance between adjacent centres, with endpoint widths equal to the nearest spacing; deposited density is scaled by source width / destination width. Thus each retained product conserves bin-width-weighted power, while clipped products are lost. Symmetry is guaranteed only where both grid coverage and input contributions are mirrored.
- `MixerEngine` emits one tone per sideband (no merge, no snapping). Copies that differ only by rounding (`tone ± LO` computed separately) are grouped by the analyzer and power meter through `coherentToneWatts()`, which sums copies within 4 ulps of the largest tone frequency in the list as phasors. The analyzer reads real-domain spectra after conjugate-symmetric expansion, so each real tone appears at +f and -f at half power. Network-analyzer comb readouts still take the first matching tone, so their gain and NF are unchanged.

## ADC Output Grid Contract

- `AdcEngine` output labels are bin centres: `label_k = -Fs/(2D) + (k + 0.5)·df_out`, bin k covers `[label_k - df/2, label_k + df/2)`. The lower output edge `-Fs/(2D)` lies in bin 0.
- `SpectrumAnalyzerEngine::binPowerComponents` maps tones into the same cells. A tone on a negative half-bin edge goes to the bin above (`floor(x + 0.5)`, with a 1e-9-bin float tolerance at the lower edge).
- Even N puts DC on a half-bin tie, so a 0 Hz tone shows at +df/2. This is the accepted trade-off of the bin-centre convention.

## ADC Non-Idealities Contract

- `AdcEngine` non-ideal parameters are `full_scale_dBm` (input sine power at 0 dBFS, default +10 dBm), `enable_clipping` (opt-in clamp, default false), `bits` (0 disables quantization noise), `enob` (positive overrides `bits`), `aperture_jitter_fs` (RMS femtoseconds, 0 disables), `sfdr_dBc` (worst harmonic spur below the fundamental, 0 disables), and `spur_order` (2–5). All are serialized with the component; a file without them keeps the defaults, so existing projects stay unchanged.
- Quantization total noise over the real Nyquist band is `P_FS · 10^(−(6.02·ENOB + 1.76)/10)`; its one-sided density is that total over `Fs/2`, and half that density is added to every complex output bin. The sampler is a real mechanism, so this does not depend on the input domain. A full-scale sine summed over both real images against the integrated output band reads `6.02·ENOB + 1.76 dB` at D = 1, as does a full-power complex tone against the same band.
- Aperture jitter contributes `P_tone · (2π·f_in·t_j)²` per input tone, summed and spread like quantization noise. The shared formula is `apertureJitterSnr_dB()` in `common/common.h`; `phase_noise::jitterLimitedSnr_dB()` delegates to it, so the ADC and the phase-noise panel cannot drift.
- An SFDR spur is one real harmonic tone per input tone at `spur_order · f_in`, at `sfdr_dBc` below the fundamental; it follows the same conjugate expansion, alias, NCO, and decimation path as the tone.
- Clipping is opt-in. With `enable_clipping` false (the default, including every legacy file) tones pass unchanged and the clip flag stays clear. When enabled, each input tone above `full_scale_dBm` is clamped to full scale before mapping and sets the last-update clip flag. `inputLevel_dBm()` reports the strongest pre-clamp tone, `inputFrequency_Hz()` its frequency, and `inputBackoff_dB()` the full-scale backoff (negative when over range). The readouts are view state, not serialized project data.

## Multiple Graphs Contract

- A project holds named graph records (`GraphRecord { id, name, state }` in `GraphCollection { graphs, active }`, `app/include/graph_record.h`): the active graph runs live in the single `CircuitRuntime`; inactive graphs are inert serialized records. Only one graph ever has live engines. Each record carries a stable id (`g-` + 8 hex, minted when a record is created or loaded, never changed by a rename, unique in the collection); the container manifest indexes records in record order by id and `active_graph` names the active record's id (storage detail: [app/AGENTS.md](app/AGENTS.md)). Graph data is per graph; receiver requirements and the RF budget stay app-level and top-level.
- Ideal project documents use the v1 top-level graph shape for one default `Main`, or v2 `graphs: [{id, name, state}]` with `active_graph` for other collections. Measured DSA projects always write explicit graph records, even for a single `Main`, using document version 3 and container version 6; older readers refuse either surface. Missing graph IDs mint a stable ID. The saved file is a manifest plus `<path>.parts/`; `toJson()`/`fromJson()` and checkpoints see the reassembled document. Asset and storage contracts live in [app/AGENTS.md](app/AGENTS.md).
- Switching: `ProjectSerializer::switchGraph(target)` captures the live graph, resets the graph scope, restores the target record, and advances the runtime epoch exactly once. The app-level wrapper `RfSimulatorApp::switchGraph(target)` owns the follow-ups: clears the undo history and editor selection (ids restart per graph), clears the save path, and notifies the agent host (`noteProjectReplaced(SwitchedGraph)`, the `switched_graph` cause the agent tools report), so agent checkpoints go stale. A pure switch is not an edit and does not dirty the project. A switch is refused while a test-flow run is in progress.
- A component id is only valid within its graph. After a switch, ids restart and the agent sees only the new live graph; inactive components are invisible to every tool.
- Graph management: the serializer's `addGraph`/`renameGraph`/`duplicateGraph`/`removeGraph` touch records only (`removeGraph` refuses removing the last record); the app-level `addGraph`/`renameGraph`/`duplicateGraph`/`deleteGraph` wrap them and mark the project dirty on success. `deleteGraph` additionally refuses while a test-flow run is in progress and, when the active record is removed, discards its live work and restores the next record with the switch follow-ups minus the capture. A refused switch keeps the graph bar combo on the previous record.
- Details of the serializer paths, the switch sequence, and the graph bar live in [app/AGENTS.md](app/AGENTS.md); the agent surface (`circuit_get` `graphs`/`active_graph`, `circuit_switch_graph`) lives in [agent/AGENTS.md](agent/AGENTS.md).

## Agent Rules

- Durable behavior change requested by the user: record it in the closest owning AGENTS.md, or here for global behavior.
- Never run filesystem-wide searches (`find /`, `dir /s`, drive-root greps). They hang headless runs past the watchdog. Search within the repository.
- Planning and spec drafts (`docs/superpowers/`, `docs/specs/`, `.superpowers/`) are gitignored working material. Do not commit them.
- Releases are two steps (CONTRIBUTING.md, Release Process). Prepare: the version bump and changelog section, through a pull request. Publish, after that PR merges: tag the release commit with `scripts/release.sh X.Y.Z --tag`, watch the Release workflow, and verify and publish the GitHub draft. A version bump with no tag and no published release is an unfinished release.
- Agents may push a release tag and publish a GitHub release in this repo. The publish step is part of the release, so the no-push default does not apply to it. The binding release-script rules live in [scripts/AGENTS.md](scripts/AGENTS.md).
- Repo skills live in `.agents/skills/<name>/`. The folder name matches the frontmatter `name` (lowercase, hyphenated, verb-first). The `description` starts with "Use when", is third person, and lists triggers and symptoms only, never the workflow.
- Keep `SKILL.md` under 500 words. Put error tables, field lists, and option matrices in a `reference.md` beside it, linked by relative path. Do not use `@` links, which force-load files.
- Skills state only behavior verified against code or tests. A skill's facts come from the code it describes; for `using-rf-sim-mcp`, that is `agent/`, governed by `agent/AGENTS.md`. Update a skill in the same change as the code it describes.
- Create or revise skills with the `writing-skills` workflow: run a blind baseline without the skill, then re-test with it, using the scenarios that matter.
- Each `<skill-name>/` folder owns its `SKILL.md` and any reference file beside it.
- Root `AGENTS.md` may reference OpenWiki. `openwiki/` holds no `AGENTS.md`: it is generated, non-binding content.

## Child DOX Index

- [antenna/AGENTS.md](antenna/AGENTS.md) — AntennaEngine: one-port transducer applying effective gain to the conducted Spectrum (no added noise; TX/RX link semantics)
- [common/AGENTS.md](common/AGENTS.md) — Header-only data model shared by all modules (`SignalNode`, `Spectrum`, `IComponentEngine`, `Group`, `GroupBoundaryPin`, etc.)
- [node_graph/AGENTS.md](node_graph/AGENTS.md) — Topology-only graph engine + ImNodes editor widget, schematic symbols, and the shared `rewireComponentInputs()` DSP pass
- [pfb_channelizer/AGENTS.md](pfb_channelizer/AGENTS.md) — PFB channelizer engine: ADC-only upstream, sampling ratio, channel noise readout, and the UI-free channel view model
- [power_meter/AGENTS.md](power_meter/AGENTS.md) — UI-independent total-power measurement engine and singleton observer panel
- [app/AGENTS.md](app/AGENTS.md) — UI-free circuit runtime and editor actions plus the application orchestrator (`CircuitRuntime`, `GraphEditorActions`, `RfSimulatorApp`, `ComponentRegistry`, `InspectorPanel`)
- [tests/AGENTS.md](tests/AGENTS.md) — Catch2 unit and benchmark tests
- [help/AGENTS.md](help/AGENTS.md) — Help window widget with data-driven quick reference content
- [layout/AGENTS.md](layout/AGENTS.md) — Exe-relative ImGui layout persistence (default and named presets)
- [tutorial/AGENTS.md](tutorial/AGENTS.md) — Guided first-run walkthrough with panel highlighting and exe-relative completion marker
- [test_flow/AGENTS.md](test_flow/AGENTS.md) — GUI-free test-flow (ATP) harness: flow-file schema, parameter sweeps, metric capture, JSON result export
- [frequency_plan/AGENTS.md](frequency_plan/AGENTS.md) — UI-free frequency-planning calculator (image, half-IF, mixer spurs, two conversions) and its Utility Space panel
- [filter_synthesis/AGENTS.md](filter_synthesis/AGENTS.md) — UI-free Butterworth, Chebyshev, and Bessel lowpass ladder synthesis, response metrics, order-for-rejection, S2P text, and the Filter Designer panel
- [phase_noise/AGENTS.md](phase_noise/AGENTS.md) — UI-free L(f) mask, integrated phase/jitter, phase-noise-limited SNR, reciprocal mixing, and the shared jitter-to-SNR helper
- [s_parameter_viewer/AGENTS.md](s_parameter_viewer/AGENTS.md) — S-Parameter Viewer model and panel: linked-component sources, per-trace visibility, stable colour identity
- [s21_profile/AGENTS.md](s21_profile/AGENTS.md) — S21ProfileEngine: user-defined S21 gain table applied through the S-parameter pipeline (linear-magnitude interpolation, edge-held band)
- [agent/AGENTS.md](agent/AGENTS.md) — Agent protocol framing, shared errors, and agent-domain boundaries
- [docs/AGENTS.md](docs/AGENTS.md) — User documentation base: plain-Markdown page contract, vanilla-syntax rule, README index, broken-link gate
- [scripts/AGENTS.md](scripts/AGENTS.md) — Release, changelog, format, docs-link, release-archive verification, and pixel-art GIF gate scripts and the rules that bind them
- [tools/AGENTS.md](tools/AGENTS.md) — rf-component-library migration/generation tooling (`gen_library_json.py`, `migrate_layout.py`): per-part JSON definitions, filename normalisation, per-category staging

<!-- OPENWIKI:START -->

## OpenWiki

This repository has a generated `openwiki/` evidence index. It is optional just-in-time context, not required startup reading.

- Do not enumerate, preload, or search wikis at task start. Use retrieval when the user asks for it, when unfamiliar architecture or dependency behavior materially affects the task, or when source inspection leaves an important uncertainty. Stop once the question is grounded.
- When those conditions apply and OpenWiki retrieval tools are available, use `openwiki_search` for just-in-time context and `openwiki_read` for the relevant complete sections. If search returns `workspace_required`, ask which listed workspace to use and retry with its ID.
- Use `openwiki_list_workspaces` or `openwiki_list_wikis` when workspace membership itself needs to be discovered.
- If the retrieval tools are unavailable, read `openwiki/quickstart.md` and follow its links to the relevant pages.
- Treat source code and tests as authoritative. A brief's unknowns and review items are verification gaps, not automatic requirements.
- Prefer the narrowest quiet validation that proves the changed behavior. Preserve complete failure output.

Use the repository's documented maintenance process to refresh generated pages after source changes. Check its configuration and completed runs before relying on automatic updates. Do not hand-edit generated OpenWiki pages unless explicitly asked; prefer updating source code/docs and letting OpenWiki regenerate.

<!-- OPENWIKI:END -->
