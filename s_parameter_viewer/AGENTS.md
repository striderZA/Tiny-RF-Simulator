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
  format limits. Each added component stores the file's `TouchstoneFileInfo`; the widget shows
  its band coverage and provenance tag with coverage, origin label, reference impedance, and
  header metadata in the tooltip.
- A trace's identity is `(component key, row-major parameter index)`. Assign its colour slot in
  `addComponent()` and never reassign it: toggling a component or a parameter only changes the
  `visible` flags, so legend labels and colours stay fixed.
- `legendEntries()` returns every added trace with its combined visibility; `visibleEntries()`
  returns only the traces the plot draws. Hidden rows stay in the list.
- The added list and the toggles are view state: not project data, not dirty, not undo. The
  panel opens from **View > S-Parameter Viewer** in the Utility Space, and `RfSimulatorApp`
  persists its visibility under `[WindowState] SParameterViewer` through `SessionState`
  (Windows only).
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
  left-drag box draws its applied square and zooms it, and "Reset Zoom" returns to the full unit
  circle. ImPlot's default double-click fit is suppressed on the Smith chart (axes lock on that
  frame), so the square unit-circle framing holds. Switching plot modes re-applies the Smith
  limits or frequency zoom range. The plot pans with the middle mouse button; the context-global
  ImPlot input map is set to Middle before `BeginPlot` and restored after `EndPlot` so another
  plot in the same frame keeps its own Pan button.
- `SParameterMarkerModel` (`include/s_parameter_viewer_markers.h`, UI-free) owns the four
  marker positions and selection; markers resolve to the nearest point of the readout axis.
- The marker readout axis is the first visible trace's own grid, re-resolved every frame so
  hiding or removing that trace retargets the readout to the next visible one; with no visible
  trace the readout is empty and the strip says so. Markers draw as analyzer-style DragLineX
  lines with an M1..M4 checkbox row and a readout strip showing frequency, magnitude in dB,
  and phase in degrees. Marker lines draw at the shared hairline default
  (`SParameterViewerWidget::kMarkerLineWidthPx`, 1 px, selected or not — see the
  [Spectrum Analyzer Marker Contract](../spectrum_analyzer/AGENTS.md)).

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
