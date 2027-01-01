# s_parameter_viewer — AGENTS.md

## Purpose

S-Parameter Viewer: a utility panel that overlays the S-parameter files linked to library parts
and placed components, with per-component and per-S-parameter visibility.

## Ownership

- `SParameterViewerModel` (`include/s_parameter_viewer_model.h`, UI-free) owns the added
  components, one trace per S-parameter in each file, visibility state, and colour slots.
- `SParameterViewerWidget` (`include/s_parameter_viewer_widget.h`) owns the source picker, the
  component/trace toggles, and the ImPlot overlay. The app feeds it available sources each frame.
- The app owns the widget and model instances; this module does not construct an app.

## Local Contracts

- A component is read through `SParameterData::load()`; never add a second Touchstone reader.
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
- The **Plot** selector draws magnitude, phase, or group delay; markers stay on the magnitude
  plot because they are placed and read in dB. The selection is view state.
- The component list stacks horizontally: each component draws as one column (visible
  checkbox, label, Remove, then its trace toggles stacked inside), and a column joins the
  current row while it fits the panel width, wrapping to a new row when it does not. Selection
  and removal interactions are unchanged. `SParameterViewerWidget::lastComponentListLayout()`
  is the test seam; the layout is view state and does not enter `ProjectSerializer`.
- Zoom, pan, and markers are view state: not project data, not dirty, not undo. The zoom is
  limited to the frequency axis (a left-drag band sets the x range; the y axis stays AutoFit);
  `setZoomRange()` is the programmatic seam and "Reset Zoom" clears the range so both axes
  return to AutoFit. The plot pans with the middle mouse button; the context-global ImPlot
  input map is set to Middle before `BeginPlot` and restored after `EndPlot` so another plot
  in the same frame keeps its own Pan button.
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
- Sources are library definitions with an `s_parameters` data file plus placed components whose engine overrides `IComponentEngine::sparamFilepath()` and `sparamDataPtr()`. Engine setters stay untouched; the viewer never changes a component's S-parameter mode.
- Zoom, pan, and markers are viewer view state (not project data, not dirty, not undo). A left-drag band zooms the frequency axis only (the y axis stays AutoFit); the plot pans with the middle mouse button, and the context-global ImPlot input map is set before `BeginPlot` and restored after `EndPlot` so another plot in the same frame keeps its own Pan button. `SParameterMarkerModel` (`s_parameter_viewer/include/s_parameter_viewer_markers.h`, UI-free) owns the M1..M4 markers; the readout resolves on the first visible trace's own grid, re-resolved every frame so hiding or removing that trace retargets the readout. Marker lines draw at the shared hairline default (`SParameterViewerWidget::kMarkerLineWidthPx`, 1 px, selected or not — see the [Spectrum Analyzer Marker Contract](../spectrum_analyzer/AGENTS.md)). Traces carry magnitude in dB, unwrapped phase in degrees, and group delay in seconds.

## Work Guidance

- Keep the model UI-free so headless tests can drive it without an ImGui context.
- Add new user-visible controls with exact labels the UI tests can find.
- Source keys and labels are built by `RfSimulatorApp::sparamViewerSources()`; keep a placed
  component's node id and a library definition's source path in the key.

## Verification

- `ctest --test-dir build -R '^test_sparameter_viewer$' --output-on-failure` covers adding two
  real components, component and single-S-parameter toggles, stable labels and colours, the
  marker readout model, the zoom-range lifecycle, readout retargeting, and the horizontal
  component-column layout with its wrap when the panel width runs out.

## Child DOX Index

None.
