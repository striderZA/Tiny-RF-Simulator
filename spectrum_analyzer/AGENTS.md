# spectrum_analyzer — AGENTS.md

## Purpose

Own the spectrum analyzer: `SpectrumAnalyzerEngine` (the per-spectrum display, readout, and hold path), the analyzer panel, and the UI-free models for measurement selection, markers, the peak table, harmonics, IM3, channel power, and occupied bandwidth.

## Ownership

- `include/` and `src/`: `SpectrumAnalyzerEngine` (`spectrum_analyzer_engine`), `SpectrumAnalyzerWidget` (`spectrum_analyzer_widget`), and the UI-free models `spectrum_analyzer_measurement.h`, `spectrum_analyzer_markers.h`, `spectrum_analyzer_peak_table.h`, `spectrum_analyzer_harmonics.h`, `spectrum_analyzer_im3.h`, `spectrum_analyzer_channel_power.h`, `spectrum_analyzer_occupied_bandwidth.h`, and `spectrum_analyzer_display.h`.
- `common/band_power.h` owns the band-power path that the channel-power block reads; `agent/` owns the agent `measure_port` output.

## Local Contracts

### Input Limits and Noise Readout
- Spectrum-analyzer RBW and VBW span 1 kHz to 100 MHz. The range lives at the widget's `utils::inputFrequency()` call, and its trailing `displayUnit_Hz` picks the unit. Engine setters stay unclamped so tests and API callers can drive any value.
- Spectrum-analyzer level fields: **Ref (dBm)** spans `MIN_POWER..MAX_REF_POWER_DBM` (−174..+60 dBm) and **Min level (dBm)** stays `MIN_POWER..MAX_POWER` (−174..+10 dBm). `MAX_REF_POWER_DBM` bounds only the Ref field and the engine's default `m_max_power`; `MIN_POWER` and `MAX_POWER` keep their shared limits for signal amplitudes and receiver requirements. A field edit that would put Ref at or below Min, or Min at or above Ref, is refused so the Y axis is never inverted or blank.
- The analyzer reports noise power integrated over its effective RBW. Its sampled noise kernel is normalized per
  output bin, including sweep edges and RBWs below source-bin spacing. The tone kernel remains peak-normalized;
  changing RBW, VBW, or Avg Count clears Max Hold, Min Hold, and Video Average history.

### Spectrum Analyzer Configuration Layout Contract

- The configuration fields above the plot (Start and Stop, VBW, RBW, Trace Mode, Avg Count, Reset Hold, Ref, Min level, and Measure on) lay out in two columns when the content width reaches `twoColumnMinWidth()`, and in one column otherwise. The threshold is the sum of each column's own widest label, the gap after it, and the narrowest numeric field, plus the gap between columns. It is measured at the current font, so a larger UI font raises it; it is never a fixed pixel count.
- Two equal columns when both fit in half the width; otherwise the left column takes just what it needs and the right column takes the rest. Both layouts draw the same fields in the same order: the left column first, then the right. The **Measure on** source line spans the full width below them.
- Field widths come from the column, never from the value shown, so a value that changes width moves no field.
- The layout is view state: it does not enter `ProjectSerializer` and is not undo. `SpectrumAnalyzerWidget::lastConfigLayout()` is the test seam.

### Spectrum Analyzer Single-Sided Contract

- **Spectrum** (Double-sided | Single-sided) is view state: not project data, not dirty, not undo. Changing it clears Max Hold, Min Hold, and Video Average history, as RBW and VBW do.
- Single-sided folds a real-domain trace. Each tone moves to `+|f|` at full power, its phase negated for `f < 0`, and tones on one `|f|` add as phasors (`coherentToneWatts`). Each non-negative bin reads twice its own noise density; the `-f` bin is not read. A folded bin is therefore +3.01 dB over its double-sided reading on any grid, even where a mirror bin is absent. 0 Hz is not doubled.
- Complex-baseband (ADC/PFB) traces are never folded. The axis keeps their negative half, and the plot starts at 0 Hz only when no probed trace is complex-baseband.
- `SpectrumAnalyzerEngine::spectrumComponents()` is the single per-spectrum path for the display, readout, average noise, and holds. The SNR probe (`computeStrongestToneSNRdB`) stays on stored double-sided data; `computeStrongestToneSNRdBAtRbw(spec, rbw_Hz)` is the state-free equivalent Receiver Requirements uses for the mode's SNR bandwidth without changing the analyzer's RBW.
- The view does not change agent `measure_port` output, which reports stored tone power and noise. Its "3.01 dB above the displayed peak" note describes the double-sided display.
- The plot start stays below the stop. `plotStartFrequency()` returns 0 Hz only while it lies below the stop; a span ending at or below 0 Hz keeps its own start, and `singleSidedSpanHidesFold()` makes the panel warn in amber. Ctrl+click placement is skipped when the span has no placeable range.
- Switching to Single-sided calls `MarkerModel::foldNegativeFrequencies()`, which moves a marker on a negative frequency to `+|f|`. Every change of the Spectrum view calls `clearPeakCaches()`, so Next Peak adopts the new readout trace.

### Spectrum Analyzer Legend Contract

- The legend finds the plotted trace's probe by `(node, output index)`, not by node registration order. When a node is probed at two outputs, the last resolved probe chooses the plotted output.
- A trace's colour slot is assigned once per probe identity and kept while that probe exists. A removed probe frees its slot for a later probe. `RfSimulatorApp` hands `SpectrumAnalyzerWidget::setProbes()` one ordered list of pin records carrying the resolved output identity, label, graph colour slot and antenna readout. The canvas uses the same graph colour slots, independent of node registration order. The analyzer shows the current probe count against the hard limit of eight.
- Unresolved pins count toward the eight-pin limit (`Probes (n/8)` shows the pin count) but carry no trace, label, or measurement identity: `SpectrumAnalyzerWidget::setProbes()` keeps only resolved probes. The legend takes each trace's label and colour from its own probe (`probeForNode()`), and the Measure-on picker, the Probes list, and antenna readout numbers index that same resolved list. A disconnected input ahead of a resolved probe therefore cannot shift a later probe's label, colour, or measurement. With only unresolved pins the Probes line reads `no connected probe`.
- Trace visibility is keyed by node, so adding or removing a probe never resets another trace's hidden state. `SpectrumAnalyzerWidget::legendEntries()` is the test seam for the drawn legend.
- A probed antenna legend suffix comes from its persisted role: TX uses `radiated (isotropic-equiv.)` and a P_in/EIRP/boresight-density readout; RX uses `received (circuit-side)` and reports EIRP input, received power, noise temperature, and G/T, never EIRP or density. The TX density is readout-only and never enters Spectrum bins; `antenna/AGENTS.md` owns the calculation and role contract.

### Spectrum Analyzer Measurement Contract

- **Measure on** is view state, not project data: it does not enter `ProjectSerializer`, does not mark the project dirty, and is not undo.
- `MeasurementSelection` (`spectrum_analyzer/include/spectrum_analyzer_measurement.h`, UI-free) owns the chosen probe identity `(node pointer, output index)` and resolves it against the current probe list and trace visibility. Identity survives reordering, so adding or removing another probe does not retarget the selection.
- `All visible` (no selection) keeps the combined readout. A chosen probe scopes Peak, average noise, markers, Snap to Peak, and Next Peak to that probe's own trace on its own grid. Held values still advance for every probe.
- A chosen probe that is hidden or removed resolves to the all-visible readout with `Fallback::Hidden` or `Fallback::Removed`, and the panel readout names the reason. Showing or re-probing the trace resumes the selection.
- Changing the measurement source clears every marker's cached peak list (`MarkerModel::clearPeakCaches()`), so Next Peak adopts the selected trace's peaks rather than cycling the previous source's.
- A node probed at two outputs keeps one probe slot per output; the selected output's spectrum is added to the readout set even though the active-node list holds only the node's last-probed output.

### Spectrum Analyzer Marker Contract

- Markers are view state, never project data: they do not enter `ProjectSerializer`, do not mark the project dirty, and are not undo records.
- `MarkerModel` (`spectrum_analyzer/include/spectrum_analyzer_markers.h`, UI-free) owns positions, selection, delta flags, per-marker peak caches, and the session token. M1 (index 0) is the reference and always reads absolute; delta markers read frequency and dB offsets from it, and report an unavailable reference while M1 is off.
- Marker readouts resolve to the nearest bin of the same jitter-free combined visible-trace axis as the Peak readout, so they follow trace visibility, Max Hold/Min Hold, and Video Avg.
- A manual move (drag, Ctrl+click placement, or a peak-table row selection) clears that marker's cached peak list; re-placing the current value keeps it, so the widget's per-frame drag-line update does not invalidate Next Peak.
- `RfSimulatorApp` persists the marker session token under `[SpectrumAnalyzer] Markers` through `SessionState` (Windows only), like window visibility.
- Marker lines draw at `SpectrumAnalyzerWidget::kMarkerLineWidthPx` (1 px hairline, defined in the widget header beside the marker colours) whether selected or not, so a tone stays visible under and beside the line; identification stays with the marker's colour, circle point, label, and the drag tool's end ticks. The S-Parameter Viewer's markers share the value through `SParameterViewerWidget::kMarkerLineWidthPx`.

### Spectrum Analyzer Peak Table Contract

- `PeakTableModel` (`spectrum_analyzer/include/spectrum_analyzer_peak_table.h`, UI-free) owns the show/hide flag, the up-to-five rows, and the selected row. Rows come from `findPeaks()` on the same jitter-free readout trace as Peak and the markers, so they follow **Measure on**, trace visibility, and Max Hold, Min Hold, and Video Avg.
- Rows are sorted by descending amplitude. Row 1 is the strongest peak and anchors every delta column at zero; the other rows read their frequency and dB offsets from it.
- Selecting a row, or stepping with `PeakTableModel::step()`, moves the selected marker onto that peak and enables the marker first. Selection clamps to a shrinking search and wraps when stepping.
- The table is view state: it does not enter `ProjectSerializer`, does not mark the project dirty, and is not undo. `RfSimulatorApp` persists its visibility under `[SpectrumAnalyzer] PeakTable` through `SessionState` (Windows only).

### Spectrum Analyzer Harmonic Measurement Contract

- `HarmonicModel` (`spectrum_analyzer/include/spectrum_analyzer_harmonics.h`, UI-free) owns the show/hide flag, the `useMarker()` switch, the search rules, and the last result; the widget supplies the selected marker's frequency.
- The measurement reads the same jitter-free readout trace/axis as Peak and the markers, so it follows **Measure on**, trace visibility, and Max Hold, Min Hold, and Video Avg.
- The fundamental is the strongest tone-like peak at least `kPeakClearance_dB` (6 dB) above the trace median, or the supplied marker frequency taken as given. A tone-like peak is a local maximum (a two-bin plateau counts, a flat run does not) with a 6 dB dip on both sides within one RBW (at least one bin). The search is sign-agnostic: a one-sided complex-baseband trace measures a negative-frequency tone, and on a mirrored real-domain trace an exact `+-f` tie prefers the positive image. A raised noise band is not a peak and reads `NoFundamental`, as does a 0 Hz fundamental (a marker left at the axis midpoint, or a dc tone), which has no harmonic sequence.
- Harmonics are searched within `max(rbw/2, bin width)` of `n*f0`. The displayed-span check runs first (`OutOfSpan`), then the resolution rule (`half_window >= |f0|/2` is `Unresolved`, and `Entry::rbw_limited` says whether the RBW or the bin spacing is the limit), then the peak must clear the same noise-floor threshold (`NotFound`). A fundamental with no clear tone is `NoFundamental`; a supplied marker outside the span is `FundamentalOutOfSpan`. The statuses are reported, never guessed.
- The block is view state: it does not enter `ProjectSerializer`, does not mark the project dirty, and is not undo. `RfSimulatorApp` persists its visibility under `[SpectrumAnalyzer] Harmonics` through `SessionState` (Windows only); the marker-fundamental switch is session-only.

### Spectrum Analyzer IM3 Measurement Contract

- `Im3Model` (`spectrum_analyzer/include/spectrum_analyzer_im3.h`, UI-free) owns the show/hide flag, the `useMarkers()` switch, the tone and product search rules, and the last result; the widget supplies the two marker frequencies and owns presentation.
- The measurement reads the same jitter-free readout trace/axis as Peak and the markers, so it follows **Measure on**, trace visibility, and Max Hold, Min Hold, and Video Avg.
- Auto-detection takes the two strongest tone-like peaks under the harmonic rule (a local maximum 6 dB clear of the trace median with a 6 dB dip on both sides within one RBW). A negative peak that mirrors a near-equal positive peak is the same tone's real-domain image and is not a second tone; a one-sided complex-baseband trace keeps its negative tones. The pair is ordered by frequency (f1 lower); equal levels resolve lower frequency first. Fewer than two peaks is `NeedTwoTones`.
- Supplied M1/M2 frequencies are taken as given and ordered by frequency. Either outside the span is `TonesOutOfSpan`; equal frequencies, or 0 Hz, are `NeedTwoTones`.
- Products `2*f1-f2` (nearest f1) and `2*f2-f1` (nearest f2) are checked in order: outside span, unresolved (`half_window >= spacing/2`, with `rbw_limited` naming the RBW or the bin spacing), then a peak search within `max(rbw/2, bin)`; no peak above the threshold is `NotFound`. `relative_dBc` is relative to the nearest fundamental.
- TOI is a spectrum-derived output-intercept estimate `(P1 + P2 - dBc)/2`, averaged over the measured products, valid when at least one product is measured. It is not the Receiver Requirements IIP3 test.
- The block is view state: it does not enter `ProjectSerializer`, does not mark the project dirty, and is not undo. `RfSimulatorApp` persists its visibility under `[SpectrumAnalyzer] Im3` through `SessionState` (Windows only); the marker-tone switch is session-only.

### Spectrum Analyzer Channel Power and Occupied Bandwidth Contract

- `ChannelPowerModel` (`spectrum_analyzer/include/spectrum_analyzer_channel_power.h`, UI-free) owns the show/hide flag, the auto-centre switch, the main and adjacent bandwidths, the channel spacing, and the last result; the widget supplies the selected measurement source's spectra.
- It integrates `rf_power::bandPower()` over a main channel and the lower and upper adjacent channels `channelSpacing_Hz` away, so it reads true band power from the stored spectrum and never depends on RBW/VBW. It is an adjacent-channel ratio for the modelled multi-tone signal and is labelled a surrogate: it is not a modulated-waveform ACPR and does not measure EVM or a constellation.
- Bands must not overlap (spacing at least half the main plus adjacent bandwidths) and must lie inside the displayed span. A band that cannot be measured reports its status (`NoCentre`, `InvalidBands`, `OutOfSpan`, `NoPower`, `NeedSpectrum`), never a guessed value.
- `OccupiedBandwidthModel` (`spectrum_analyzer/include/spectrum_analyzer_occupied_bandwidth.h`, UI-free) owns the show/hide flag and the requested fraction. It builds a tone+noise point list from the selected spectra inside the span and reports the narrowest contiguous band holding that fraction. On a real-domain source the mirrored `+-f` clusters are separate points; set the span around the cluster to read.
- Both blocks are view state: they do not enter `ProjectSerializer`, do not mark the project dirty, and are not undo. `RfSimulatorApp` persists their visibility under `[SpectrumAnalyzer] ChannelPower` and `[SpectrumAnalyzer] OccupiedBandwidth` through `SessionState` (Windows only).
- The one band-power path is `common/band_power.h` (`rf_power::bandPower`, `rf_power::Band`); the test-flow band metrics and the Power Meter's whole-grid total use it too (`BandPower::Error` carries the reason the meter maps to its own error). Do not integrate the RBW-normalized display trace for a band power: summing those bins over a band overcounts noise by ENBW/bin width.

## Work Guidance

## Verification

- `ctest --test-dir build -R '^test_spectrum_analyzer_app$' --output-on-failure`: the Ref/Min level and Legend contracts (`test_spectrum_analyzer_levels.cpp`, `test_spectrum_analyzer_legend.cpp`).
- `ctest --test-dir build -R '^test_spectrum_analyzer$' --output-on-failure` and `-R '^test_spectrum_analyzer_models$'`: the analyzer engine and the UI-free analyzer models.

## Child DOX Index

None.
