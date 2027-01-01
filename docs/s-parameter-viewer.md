# S-Parameter Viewer

The S-Parameter Viewer overlays S-parameter files already linked to components, or any Touchstone
file you load directly, so you can compare a library part with the part placed on the canvas, or
compare several parts before choosing one. It opens in the [Utility Space](utility-views.md) from
**View > S-Parameter Viewer**.

## Sources

The **Add** control lists the components that carry an S-parameter data file:

- Library parts whose definition links an `s_parameters` data file.
- Placed components whose engine is linked to an S-parameter file, whether from a library part
  or a project with the file linked.

**Add File...** opens the file dialog for an arbitrary Touchstone file (`.s1p` through `.s9p`)
and adds it to the list under its file name, without editing a library part or placing a
component. The viewer reuses the same Touchstone reader and size/format limits that the components
use, so a file that loads for a component loads here and an oversize or malformed file is refused.

A source that is already in the list is marked `(added)` and cannot be added twice. The same
file picked again with **Add File...** is refused as already added. A file that cannot be parsed
adds nothing and shows a message naming the path.

## Comparing traces

The added list stacks horizontally: each added component draws as its own column, side by side, and a column wraps to a new row when the panel width runs out.

Each added component shows its file's frequency band and provenance (for example
`10 MHz to 26.5 GHz - measured`), with point count, port count, reference impedance,
origin label, and header metadata in the hover tooltip. It then shows one row per
S-parameter present in its file — **S11**, **S12**, **S21**, **S22** for a two-port file,
and the same row-major set for a three- or four-port file.
The plot draws every visible S-parameter against frequency in Hz, with a legend naming the
component and the S-parameter. The **Plot** selector switches the vertical axis or drawing mode:

- **Magnitude (dB)**, **Phase (deg)**, and **Group delay (s)** draw every visible S-parameter
  against frequency. **Phase** is unwrapped, so a delay line reads as a continuous ramp instead
  of jumping at ±180°. **Group delay** is `−(1/360)·dφ/df`, the derivative of that unwrapped
  phase. A component with a known delay reads that delay across its band; the edge points use a
  one-sided difference.
- **Return loss (dB)** draws the diagonal reflection traces (`S11`, `S22`, ...) as
  `−20·log10|Sii|`.
- **VSWR** draws the same reflection traces as `(1+|Γ|)/(1−|Γ|)`, where `Γ = Sii`. Points with
  `|Γ| ≥ 1` are undefined and draw as gaps.
- **Smith chart** draws the reflection traces of 1- and 2-port files in the complex reflection
  plane: `S11` for a 1-port, and `S11` and `S22` for a 2-port, over the impedance Smith grid.
  Transmission traces and 3-/4-port files are not drawn in this mode; switch the Plot selector
  back to a frequency axis to see them.

Every mode keeps each trace's existing legend label and colour.

## Zoom, pan, and markers

The plot carries four markers, **M1** to **M4**, each with its own checkbox and an analyzer-style vertical line. Drag a marker to the frequency of interest and the readout strip shows its frequency, magnitude in dB, and phase in degrees.

- **Drag across the plot** to zoom the frequency axis; **Reset Zoom** returns to the full span. The magnitude axis stays auto-fitted.
- On the **Smith chart**, dragging a box zooms the complex plane to a square centered on the
  drag (the larger side sets the square, and the highlight shows that same square), so the chart
  keeps one scale on both axes; **Reset Zoom** returns to the full unit circle. Middle-button pan
  and scroll zoom also work on the Smith chart, and double-clicking leaves the view unchanged.
- **Middle mouse button** pans the plot.
- Markers stay on the magnitude plot as draggable vertical lines, because they are placed and
  read in dB. On the Smith chart an enabled marker also marks its frequency point on the first
  plotted reflection trace, and the readout strip still shows its frequency, magnitude, and
  phase.

Markers, zoom, and pan are view state: they are not saved in the project, do not mark it dirty, and are not undo records.

Identity is stable while a component is in the list:

- The checkbox beside a component name hides or shows all of its traces. The component and its
  rows stay in the list, so clearing the box never removes it and never renumbers the others.
- The checkbox beside each S-parameter hides or shows only that trace. The other S-parameters of
  the same component keep their state.
- A trace keeps the same legend label and colour through every toggle. The colour is assigned
  when the component is added; clearing a box only hides the trace.
- **Remove** takes the component out of the list. A later component gets its own new colour;
  no earlier trace changes colour.

The list of added components (including files added with **Add File...**) and every toggle are
view state. They are not saved in the project, do not mark it dirty, and are not undo records.
The panel's visibility is remembered with the other window toggles on Windows.
