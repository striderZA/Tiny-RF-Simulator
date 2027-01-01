# RF Simulator Roadmap

> Feature tracking for the RF Simulator project.

| # | Feature | Status | Notes |
|---|---------|--------|-------|
| 1 | **Data-file component descriptions** — describe components with S-parameter / nonlinear data files; built-in utility to plot loaded data file parameters | ✅ Completed | N-port Touchstone parser (1-4 port), row-major reorder, complex interpolation, phase rotation via `std::arg`, forward param combo, multi-trace S-param plot with 16-color palette, native file browser. **v0.10.0**: Library integration — amplifiers auto-load S-param files from `data_files` array in JSON definitions |
| 2 | **Spectrum analyzer enhancements** — more functionality in the spectrum analyzer view | ✅ Completed | RBW/VBW controls (Gaussian convolution + moving average), noise jitter with configurable σ, 4 trace modes (ClearWrite, MaxHold, MinHold, VideoAverage EWMA), per-trace history buffers with auto-prune, peak detection (findPeaks), snap-to-peak marker with per-trace visibility sync, PFB dual-trace rendering (full spectrum + active channel highlight), generation-keyed RBW cache for static scenes |
| 3 | **RF-accurate node-graph components** — improved RF representation in the node graph | 📋 Planned | |
| 4 | **Multi-port components** — support components with >2 ports, multiple signal paths | ✅ Completed | Data structures refactored (SignalNode/GraphNode vectors); Splitter (1→2 ports, −3dB) implemented and tested |
| 5 | **Digital chain** — polyphase filter bank + digital downconversion | ✅ Completed | RF ADC (frequency-domain sampler, Nyquist zone aliasing, NSD noise, IQStream) + PFB channelizer (M channels, K taps, engine + widget, 8 tests + benchmarks) |
| 6 | **Time domain view** — proper oscilloscope-style time-domain visualization | 📋 Planned | |
| 7 | **Pulsed signal generation** — pulse-generation capability | 📋 Planned | |
| 8 | **Spectrum phase** — add phase member to the `Spectrum` class | ✅ Completed | `phase_deg` on `Tone` + per-bin vector, GUI column, propagated through amplifier |
| 9 | **Node tooltips** — tooltips showing noise level, power level, center frequency, etc. | ✅ Completed | Per-pin hover tooltip: tone count + strongest tone, noise floor, freq range; MHz-only display |
| 10 | **Frequency conversion** — mixer components | ✅ Completed | Internal LO, sum+difference sidebands, editable LO freq + conv gain, input noise translated and scaled into both sidebands, phase preserved |
| 11 | **Subcircuit groups** — expandable/collapsible node groups with synthesized input/output pins for navigating large circuits | ✅ Completed | Snapshot editing model; visual layer only, DSP graph stays flat; engine + widget + inspector integration |
| 12 | **Project save/load** — persist circuits, params, wiring, probes, window layout to .rfsim files | ✅ Completed | File menu bar, keyboard shortcuts, unsaved-changes dialog, dirty tracking, 9-engine serialization, round-trip tests |
| 13 | **Attenuator component** — passive attenuator with manual dB control and S-parameter mode | ✅ Completed | Physically accurate noise model (NF = atten), Touchstone S-param support, zigzag schematic symbol, inspector panel, 10 unit tests |
| 14 | **Combiner component** — 2-input → 1-output passive RF combiner with Wilkinson model and S-parameter mode | ✅ Completed | Exact dual of splitter (-3 dB per input), coherent signal combination, 3-port Touchstone S-param support, Y-shaped schematic symbol, inspector panel with mode toggle, 6 unit tests |
| 15 | **IQ plot UX: scroll mode + fixed time/div + zoom** — fix time-domain display to use scroll mode with configurable time window | Dropped | The PFB IQ window and its `iq_plot/` library were removed with the PFB channel-view rework. The channelizer has no time-domain model, so there is no stream to scroll or zoom. A time-domain view needs a real time-domain PFB or stream first (item 17). |
| 16 | **Component library manager** — file-based library browser with global and per-project libraries | ✅ Completed | JSON-based component definitions with datasheet parameters (gain, NF, OIP3, P1dB). Library browser panel with tree view and filter. Three scan roots: built-in, global (~/.rf-sim/libraries/), per-project (./rf-sim-libraries/). P1dB added to NonlinearModel and AmplifierEngine. 3 example amplifier definitions (AM1143, ZX60-33LN+, MGA-62563). **v0.10.0**: Schema v2 with `data_files` array for referencing Touchstone S-param files. `[DATA]` UI indicator in browser. |
| 17 | **PFB channelizer improvements** — multi-channel output, per-channel filtering, decimation | 🔄 Partial | Expose all M channels as separate output pins, per-channel digital filtering, decimation output at Fs/M, optional zoom FFT mode. **Shipped:** persisted 1x/2x sampling ratio as a spectral model (`outputFs_Hz = ratio·Fs/M`; channel centres, spacing, filter, ENBW and adjacent-channel rejection unchanged, so 2x is not a wider channel); channel-relative output 1; input-referred output 2 reconstruction; channel overview and selected-channel views in place of the 4×4 grid. **Limitations (follow-up):** no time-domain `M/2` polyphase/commutator path, ratios above 2x unsupported, polyphase synthesis/reconstruction out of scope, no time-domain (IQ) view. See `docs/resources/pfb_channelizer_info.md`. |
| 18 | **Library enhancements** — search/indexing, metadata extraction, real-world part database | ✅ Completed | ✅ Text filter in library browser; Touchstone header metadata (band, port count, reference impedance, provenance, instrument/date) in `data_files[].metadata`, shown in the library browser, Inspector, RF Budget, S-Parameter Viewer, and design report; curated measured S2P files for `ADM-8344PSM`, `ATN01-0040PSM`, `MEQ0-20ASM`, and `MFLP-00033CSP1`; RF Budget warns when a sweep leaves the file band. |
| 19 | **Plugin system** — extensible component architecture | 🔄 Partial | **Shipped:** manifest-based extensions for data packs and external Tools-menu actions, with a trust prompt for project-local extensions. **Remaining:** custom components. TBD design: C++ SDK, embedded scripting (Lua/Python), or config-driven. Revisit after library manager. |
| 20 | **Modulation components** — AM, FM, PM, and digital modulations (QAM, PSK, OFDM) | 📋 Planned (future) | Fundamental RF building blocks for communication system simulation. |
| 21 | **Measurement instruments** — power meter, phase noise analyzer, SNR/THD/SFDR meters | 🔄 Partial | **Shipped:** Power Meter (`power_meter/`), phase-noise L(f) and integrated-jitter engine (`phase_noise/`), output SNR readout, Spectrum Analyzer harmonic and IM3 measurements, and RF Budget SFDR, DR2 and DR3 predicted from intercepts (not measured). **Remaining:** a standalone THD meter and a measured SFDR meter. |
| 22 | **PFB filter calculator + real-prototype engine model** — dockable filter calculator tool with prototype response plot, achieved metrics vs rejection target, and Apply-to-selected-PFB; engine channel weights now come from a shared real windowed-sinc Kaiser prototype (single source of truth with the tool) | ✅ Completed | PfbFilterDesign core in pfb_channelizer; old analytic prototypeResponse/kaiserWindow removed; serialization unchanged; standalone tests in test_pfb_filter_design. |

## Status Key

| Icon | Meaning |
|------|---------|
| 📋 Planned | Not yet started, on the horizon |
| 📋 Planned (vX.Y.Z) | Scoped for a specific release |
| 🎯 In Design | Being designed / spec written |
| 🔄 Partial | Some sub-items completed, remainder in progress |
| 🔄 In Progress | Active implementation |
| ✅ Completed | Implemented and tested |
