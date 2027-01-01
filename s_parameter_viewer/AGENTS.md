# s_parameter_viewer — AGENTS.md

## Purpose

S-Parameter Viewer: a utility panel that overlays the S-parameter files linked to library parts
and placed components, or arbitrary Touchstone files chosen through the app file dialog, with
per-component and per-S-parameter visibility.

## Ownership

- `SParameterViewerModel` (`include/s_parameter_viewer_model.h`, UI-free) owns the added
  components, one trace per S-parameter in each file, reflection derived data, visibility
  state, and colour slots.
- `SParameterViewerWidget` (`include/s_parameter_viewer_widget.h`) owns the source picker, the
  **Add File...** request, the component/trace toggles, and the ImPlot overlay. The app feeds it
  available linked sources each frame and opens the file dialog through `FileDialogService`.
- The app owns the widget and model instances; this module does not construct an app.

## Local Contracts

- A component is read through `SParameterData::load()`; never add a second Touchstone reader.
  Arbitrary files loaded with **Add File...** use the same reader and therefore its size and
  format limits.
- A trace's identity is `(component key, row-major parameter index)`. Assign its colour slot in
  `addComponent()` and never reassign it: toggling a component or a parameter only changes the
  `visible` flags, so legend labels and colours stay fixed.
- `legendEntries()` returns every added trace with its combined visibility; `visibleEntries()`
  returns only the traces the plot draws. Hidden rows stay in the list.
- The added list and the toggles are view state: not project data, not dirty, not undo.
- A source already in the list is refused (`AddResult::AlreadyAdded`) and a file that does not
  load adds nothing (`AddResult::LoadFailed`).
- Each trace carries the file grid's `magnitude_dB`, `phase_deg`, and `group_delay_s`, the same
  point count as `frequencies_Hz`. Phase is unwrapped across the trace (`rf_dsp::unwrapPhaseDeg`)
  and group delay is derived from it (`rf_dsp::groupDelaySeconds`); do not store the principal
  value.
- A diagonal reflection trace (`S11`, `S22`, ...; `Trace::reflection`) also carries its complex
  `gamma`, `return_loss_dB = -20*log10(max(|Gamma|, 1e-12))` (shared magnitude floor, finite),
  and `vswr = (1+|Gamma|)/(1-|Gamma|)`; VSWR is `+infinity` for `|Gamma| >= 1` and the widget
  draws those points as gaps. Transmission traces leave those vectors empty.
- The **Plot** selector draws magnitude, phase, group delay, return loss, VSWR, or the Smith
  chart. Return loss and VSWR draw reflection traces only; the Smith chart draws 1- and 2-port
  reflection traces only on the complex plane. Markers stay draggable on the magnitude plot
  because they are placed and read in dB; on the Smith chart enabled markers mark their
  frequency points on the first plotted reflection trace. The selection is view state.
- The component list stacks horizontally: each component draws as one column (visible
  checkbox, label, Remove, then its trace toggles stacked inside), and a column joins the
  current row while it fits the panel width, wrapping to a new row when it does not. Selection
  and removal interactions are unchanged. `SParameterViewerWidget::lastComponentListLayout()`
  is the test seam; the layout is view state and does not enter `ProjectSerializer`.
- Zoom, pan, and markers are view state: not project data, not dirty, not undo. On frequency
  plots the zoom is limited to the frequency axis (a left-drag band sets the x range; the y axis
  stays AutoFit); `setZoomRange()` is the programmatic seam and "Reset Zoom" clears the range so
  both axes return to AutoFit. The Smith chart keeps a square plot area and a square
  complex-plane zoom (`SParameterSmithDragZoomState`, `lastSmithZoom()`, `smithZoomed()`); a
  left-drag box zooms it and "Reset Zoom" returns to the full unit circle. Switching plot modes
  re-applies the Smith limits or frequency zoom range. The plot pans with the middle mouse
  button; the context-global ImPlot input map is set to Middle before `BeginPlot` and restored
  after `EndPlot` so another plot in the same frame keeps its own Pan button.
- `SParameterMarkerModel` (`include/s_parameter_viewer_markers.h`, UI-free) owns the four
  marker positions and selection; markers resolve to the nearest point of the readout axis.
- The marker readout axis is the first visible trace's own grid, re-resolved every frame so
  hiding or removing that trace retargets the readout to the next visible one; with no visible
  trace the readout is empty and the strip says so. Markers draw as analyzer-style DragLineX
  lines with an M1..M4 checkbox row and a readout strip showing frequency, magnitude in dB,
  and phase in degrees.

### S-Parameter Viewer Contract

- `SParameterViewerModel` (`s_parameter_viewer/include/s_parameter_viewer_model.h`, UI-free) owns the added components, one trace per row-major S-parameter in each file, and the component and per-trace visibility flags. It reads files with `SParameterData::load()`; there is no second Touchstone reader. Each added component stores the file's `TouchstoneFileInfo`, and the widget shows its band coverage and provenance tag with coverage, origin label, reference impedance, and header metadata in the tooltip.
- A trace's identity is `(component key, parameter index)`, and its colour slot is assigned once in `addComponent()`. Toggling a component or one S-parameter only changes visibility: hidden traces stay in the list with their label and colour, and `visibleEntries()` is the plot's set.
- The added list stacks horizontally: one column per component, wrapping to a further row when the panel width runs out; `SParameterViewerWidget::lastComponentListLayout()` is the test seam. It is view state: not project data, not dirty, and not undo.
- The added list and the toggles are view state: not project data, not dirty, and not undo. The panel opens from **View > S-Parameter Viewer** in the Utility Space, and `RfSimulatorApp` persists its visibility under `[WindowState] SParameterViewer` through `SessionState` (Windows only).
- Linked sources are library definitions with an `s_parameters` data file plus placed components whose engine overrides `IComponentEngine::sparamFilepath()` and `sparamDataPtr()`. Engine setters stay untouched; the viewer never changes a component's S-parameter mode. **Add File...** calls the widget's `onAddFile`, which `RfSimulatorApp` wires to `openSparamViewerFileDialog()` on `FileDialogService`; the picked path is added through `addSource()` with key `file:<path>` and label `<filename> (file)`. Loaded files are view state like linked sources.
- Zoom, pan, and markers are viewer view state (not project data, not dirty, not undo). A left-drag band zooms the frequency axis only (the y axis stays AutoFit); the plot pans with the middle mouse button, and the context-global ImPlot input map is set before `BeginPlot` and restored after `EndPlot` so another plot in the same frame keeps its own Pan button. `SParameterMarkerModel` (`s_parameter_viewer/include/s_parameter_viewer_markers.h`, UI-free) owns the M1..M4 markers; the readout resolves on the first visible trace's own grid, re-resolved every frame so hiding or removing that trace retargets the readout. Marker lines draw at the shared hairline default (`SParameterViewerWidget::kMarkerLineWidthPx`, 1 px, selected or not — see the [Spectrum Analyzer Marker Contract](../spectrum_analyzer/AGENTS.md)). Traces carry magnitude in dB, unwrapped phase in degrees, and group delay in seconds; diagonal reflection traces also carry complex `gamma`, `return_loss_dB`, and `vswr`, and the Plot selector adds return loss, VSWR, and a 1-/2-port reflection Smith chart. The Smith chart has its own square complex-plane drag zoom; "Reset Zoom" clears both the frequency range and the Smith view.

## Work Guidance

- Keep the model UI-free so headless tests can drive it without an ImGui context.
- Add new user-visible controls with exact labels the UI tests can find.
- Linked source keys and labels are built by `RfSimulatorApp::sparamViewerSources()`; keep a
  placed component's node id and a library definition's source path in the key. Arbitrary files
  built by `openSparamViewerFileDialog()` keep the full path in key `file:<path>`.

## Verification

- `ctest --test-dir build -R '^test_sparameter_viewer$' --output-on-failure` covers adding two
  real components, component and single-S-parameter toggles, stable labels and colours, the
  marker readout model, the zoom-range lifecycle, readout retargeting, the horizontal
  component-column layout with its wrap when the panel width runs out, reflection return
  loss/VSWR derivation and edge cases, the new plot modes, Smith chart drawing for 1-/2-port
  reflection, and the Add File button/addSource loading paths.
- `ctest --test-dir build -R '^test_sparameter_viewer_app$' --output-on-failure` covers the app
  wiring of **Add File...** through the injected `FileDialogService`: the dialog title/filter,
  file add as view state, duplicate refusal, and load-failure handling.

## Child DOX Index

None.
