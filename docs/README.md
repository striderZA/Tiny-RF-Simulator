# Tiny RF Simulator — User Documentation

Tiny RF Simulator is a desktop tool for building RF signal chains and reading their spectra. Place components on a canvas, connect their pins, probe any node, and read the spectrum, power, and network measurements as the chain changes.

This documentation is for people who run the simulator. It covers the Windows and Linux release archives. Developer material, such as building from source and the contribution rules, is in the [repository's CONTRIBUTING.md](../CONTRIBUTING.md).

![Hero demo: single-sided spectrum fold, a Ctrl+click ADC probe, and two traces](../assets/gifs/trs-00-whats-new.gif)

*Hero demo, captured from the app: the single-sided spectrum fold, an ADC probe, and two traces.*

## Start here

- [Install](install.md) — download the release archive, run the simulator, and know which files the app writes.
- [Guided tutorial](tutorial.md) — build and probe your first signal chain, then meet the panels that check, budget, and automate a design.
- [Utility Views](utility-views.md) — the second docking group beside the main window: which panels open there, how to move views between the groups, and how the layout persists.

## Demo episodes

Short GIFs captured from the real app show the main workflows. The [promo GIF index](../assets/gifs/README.md) records the palette, capture settings, encode command, and gate.

| GIF | Shows | Read more |
|---|---|---|
| [Hero](../assets/gifs/trs-00-whats-new.gif) | Single-sided spectrum fold, ADC probe, two traces | [Single-sided spectrum](spectrum-analyzer.md#single-sided-spectrum) |
| [Editing](../assets/gifs/trs-01-editing.gif) | Align, snap, remove, undo and redo | [Align and distribute](node-editing.md#align-and-distribute), [Undo and redo](undo-redo.md) |
| [Markers](../assets/gifs/trs-02-markers.gif) | M1–M4, delta markers, Marker Table, Peak Table | [Markers](spectrum-analyzer.md#markers), [Peak table](spectrum-analyzer.md#peak-table) |
| [Harmonics and IM3](../assets/gifs/trs-03-harmonics-im3.gif) | Harmonics, IM3 products, TOI estimate, marker tones | [Harmonics](spectrum-analyzer.md#harmonics), [IM3](spectrum-analyzer.md#im3) |
| [Single-sided](../assets/gifs/trs-04-single-sided.gif) | Fold, complex ADC probe, Measure on, Ref 60 dBm | [Single-sided spectrum](spectrum-analyzer.md#single-sided-spectrum), [Measure on a probe](spectrum-analyzer.md#measure-on-a-probe) |
| [RF Budget](../assets/gifs/trs-05-rf-budget.gif) | Mode budget, horizontal cascade, Pass badges, worst-case table | [RF Budget](rf-budget.md) |
| [Component Library](../assets/gifs/trs-06-parts.gif) | Filter parts, insert a DSA, inspect it, Part picker | [Refresh](component-library.md#refresh), [Swap a placed part](component-library.md#swap-a-placed-part) |
| [Agent (MCP)](../assets/gifs/trs-07-agent.gif) | Agent Server, recent calls, checkpoints and revert | [The Agent panel](agent-mcp.md#the-agent-panel), [Checkpoints and undo](agent-mcp.md#checkpoints-and-undo) |
| [Settings](../assets/gifs/trs-08-settings.gif) | UI font family, style, size, live preview | [Choose a UI font](settings.md#choose-a-ui-font) |

## Editing the circuit

- [Node editing](node-editing.md) — navigate the canvas, add and connect components, align, distribute, and snap to grid.
- [Undo and redo](undo-redo.md) — what Ctrl+Z covers, how far back it reaches, and what the **Edit** menu names.

## Instruments

- [Spectrum Analyzer](spectrum-analyzer.md) — probe nodes and read live spectra with RBW, hold, and averaging controls.
- [Network Analyzer](network-analyzer.md) — measure gain and noise figure between two points in the chain.
- [Power Meter](power-meter.md) — read total power at any node.
- [S-Parameter Viewer](s-parameter-viewer.md) — overlay the S-parameter files linked to library parts and placed components.

## Receiver design

- [Receiver Requirements](receiver-requirements.md) — define band, gain, noise-figure, output-power, IIP3, input P1dB, SNR, and out-of-band suppression limits per mode, and see pass, fail, or incomplete verdicts.
- [RF Budget](rf-budget.md) — wire a horizontal signal chain and predict each mode's cascade before it is built.
- [Mismatch Analysis](mismatch-analysis.md) — cascade 2-port S-parameter matrices in the RF Budget for mismatch-aware gain, return loss, VSWR, and noise figure.
- [Frequency Planner](frequency-planner.md) — check an LO/IF plan for the image, half-IF, and mixer spurs before drawing the chain.
- [Filter Designer](filter-designer.md) — synthesize a lowpass, highpass, or bandpass ladder (Butterworth, Chebyshev, Bessel, or elliptic), read its response, and export it as a project-library S2P part.
- [PFB Coefficient Export](pfb-coefficient-export.md) — export the Filter Calculator's prototype taps as indexed float64, int16, or uint32 text.
- [Design Review Report](design-report.md) — export the requirements, budget cascades, figures of merit, plots, and flow results as one HTML report and CSV.

## Parts and automation

- [Component Library](component-library.md) — browse parts, author reusable parts, refresh, and swap a placed part in place.
- [Amplifier](amplifier.md) — gain, noise figure, and distortion from OIP2/OIP3 intercept points or amp-f files.
- [S21 Profile](s21-profile.md) — a user-defined S21 gain table with linear-magnitude interpolation, for custom loss profiles such as a PCB path.
- [Passive RF Components](passive-rf-components.md) — circulator/isolator routing, directional coupler coupling and directivity, and phase shifter/delay line phase and noise.
- [Test Flows](test-flows.md) — author parameter sweeps, capture measurements, and export results as JSON.
- [Agent (MCP)](agent-mcp.md) — connect an MCP client and let it read, edit, measure, and automate the open project.

## View menu

- [Settings](settings.md) — choose the interface font under **View > Preferences**, its style, and its size, and save or manage named window layouts under **View > Layout**. The choice applies at once and is saved.

## Graphs

A project can hold several [graphs](node-editing.md#graphs) — named records, each with its own circuit. The bar at the top of the Node Editor picks the active graph and adds, duplicates, renames, or deletes records; switching clears the undo history and the editor selection.

A saved project is a small container: the `.rfsim` file is a manifest (format version, project id, name, and the document part's digest) and the data lives in a `<name>.rfsim.parts/` folder beside it — copy or move the two together. Projects saved by older versions load as before and take the container shape at the next save.
Projects with [measured digital step attenuators](component-library.md#measured-digital-step-attenuators) keep the original Touchstone payloads in the container. Builds without measured-state support refuse to open them.

## Project status

With a saved project open, the menu bar shows its filename and the project's current Git commit and working-tree counts. Hover over the Git summary to see the branch and full counts for staged, unstaged, untracked, and conflicted paths. Click the Git summary to open the **View > Git History** panel (which also opens the Utility Space group when it is hidden); the click does nothing while no project is open. Components keep a stable identity across saves, so the Git History diff follows a component through renamed parameters and moved positions; projects saved by older versions get identities on load and keep them at the next save. After summarizing a diff there, **Show overlay diff** overlays the older revision onto the Node Editor canvas — removed components as translucent red ghosts at their old positions with their removed links, changed components as an amber badge on the live node, moved components as a faint ghost plus an amber cue, and added components as a green cue — with **Side by side** drawing the old revision in its own pane instead. The overlay is a read-only view: it never writes to Git and is not project data. For an untitled project, status is read from the simulator's current working directory. If Git or a repository is unavailable, the header shows `Git unavailable`.

Use **File > Open...**, **File > Save**, **File > Save As...**, or **File > Reload Parts from Disk** to manage a project. A brief non-modal notice appears in the main app window, even if the Node Editor is hidden; it includes the operation's failure diagnostic when one is available. Full entries remain in **Log**. An Open failure says whether the current project was kept or reset. A failed Save or Save As reports the error and leaves the prior project path and dirty state unchanged; existing unsaved edits remain unsaved. Reload reports when it adopted external edits but could not save them, so you know the project remains unsaved.

The right edge of the menu bar shows the build you are running: the version and the short commit it was built from, for example `0.34.0 (9e8ded4)`. On a narrow window the project filename and Git summary shorten so that stamp stays visible.

## Release notes

Changes for each version are listed in the [CHANGELOG](../CHANGELOG.md).

## Engineering references

Reference material for file formats and models, aimed at preparing data for the simulator:

| Document | Description |
|----------|-------------|
| [ampf_v1_spec.md](resources/ampf_v1_spec.md) | amp-f v1 file format spec — parser reference for `.ampf` intercept files |
| [amplifier_nonlinear_model.md](resources/amplifier_nonlinear_model.md) | Nonlinear amplifier model (gain compression, harmonics, IMD) — engineering reference for the amplifier module |
| [pfb_channelizer_info.md](resources/pfb_channelizer_info.md) | Polyphase filter bank channelizer — theory, design notes, and the simulator's 1x/2x oversampling contract |
| [rf_adc_info.md](resources/rf_adc_info.md) | RF ADC software twin — sampling model (aliasing, Nyquist zones, NSD, quantization/ENOB, jitter, SFDR, clipping) |
| [touchstone_v2_parser_spec.md](resources/touchstone_v2_parser_spec.md) | Touchstone v2.0 file format spec — parser reference for `.s2p`/`.s3p`/`.s4p` support |
