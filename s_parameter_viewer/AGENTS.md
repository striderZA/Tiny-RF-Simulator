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
