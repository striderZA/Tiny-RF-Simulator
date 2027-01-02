# Node editing

The Node Editor is the canvas where the signal chain lives. Place components, wire their pins, and arrange the layout.

## Navigate

- **Pan**: middle-click drag.
- **Zoom**: mouse wheel.
- **Select**: left-click a node. **Ctrl+click** adds to the selection.
- **Rubber band**: **Shift+left-drag** on empty canvas draws a box; on release it collects every ungrouped node inside.

## Add a component

Right-click empty canvas and pick a component from the **Add** list to place it where you clicked. Or select a part in the [Component Library](component-library.md) and click **Add** to place and select it in the visible canvas.

## Edit component properties

Press **E** over a component to open **Properties** beside it. The hovered component takes precedence without changing the selection. With no component under the pointer, focus the Node Editor and select just one component before pressing **E**. The shortcut does not run while you are editing a field or another popup is open.

The popup uses the same parameter controls and undo history as the docked **Properties** panel. Press **Esc** or click outside to dismiss it. The docked panel remains available under **View > Properties**.

## Connect pins

Click an output pin, drag to an input pin, and release to create a link. Each input takes one link, and links cannot close a cycle. A refused drag leaves the graph unchanged and shows a short canvas notice; the notice identifies an occupied input or a would-be cycle. To disconnect, right-click the link and choose **Remove**, or select the link and press **Delete**.

## Delete

**Delete** removes the selected links first, then the selected nodes, as one undo step. It acts only while the Node Editor has focus, so it never fires while you are typing in a field.

**Rotate 90°** turns the selected components and their ports a quarter turn: press **R** with a selection, or right-click a selected node and choose **Rotate 90°**. Existing wires follow their ports; the connections and signal path stay unchanged. Each rotation is one undo step and is saved with the project. Older projects retain their original connector positions until rotated.

## Copy and paste

Select one or more components and choose **Edit > Copy** (**Ctrl+C**), or right-click a node and choose **Copy**. **Edit > Paste** (**Ctrl+V**) — or **Paste** on the empty canvas context menu — inserts the copied components as new nodes with fresh ids. The copied selection stays available while you switch graphs or open another project.

Paste keeps each component's settings, library part number, rotation, and relative layout, plus links whose two endpoints were both copied and subcircuits whose members were all copied. File-backed settings — S-parameter responses, amplifier AMP/AMP-F tables, and measured DSA assets — travel with the copy, so editing or deleting the source file after **Copy** does not change a **Paste**. A pasted subcircuit keeps its name and collapsed state. Copying a collapsed subcircuit block copies all its members. Pasting places the group at the pointer when it is over the canvas, otherwise at the canvas's top-left; one undo step removes the whole paste. A paste that cannot be restored leaves the circuit unchanged and shows the reason on the canvas.

## Probe

**Ctrl+click** an output pin to show that node's signal in the [Spectrum Analyzer](spectrum-analyzer.md); **Ctrl+click** a node body probes its first output. **Shift+click** a probed pin removes the probe.

## Antennas

Select an antenna to choose **TX** or **RX** in **Properties**. TX keeps the radiated EIRP and boresight-density readouts. RX treats a generator's or TX antenna's output as EIRP and reports received circuit-side power. Choose no path loss, an explicit dB loss, or free-space loss from **Path loss**; free-space loss uses **Path Distance** and varies with tone frequency. **Noise Temperature** adds a flat `k·T` density to the RX output, and **Polarization Mismatch** subtracts a fixed RX loss; both default to 0. RX readouts show effective gain, noise temperature, **G/T** (`G_eff` less mismatch over noise temperature), and path loss at the strongest input tone's frequency, paired with that tone's received power. **Reference Distance** affects only the TX density display. RX accepts generator or TX-antenna sources only and cannot feed another RX antenna; disconnect an incompatible link before changing its role.

## Subcircuits

Shift+left-drag a box around **two or more ungrouped nodes** and release: the **CreateSubcircuit** dialog opens, listing the members and asking for a **Name**. **Create** collapses the members into one block.

- A **collapsed** subcircuit is one block with boundary pins — one per link that crosses the group edge, labelled with the member node and pin. Links that stay inside are hidden. With no cross-boundary links the block shows `(no external connections)`. The block sits at the centre of its members; drag the members to move it.
- **Expand** (the button in the block body) spreads the members back out inside a titled rectangle; the **▼** button in the title bar collapses it again.
- Right-click a collapsed block to **Expand**/**Collapse**, **Rename**, **Copy**, or **Ungroup** it.
- Groups cannot nest, and membership is fixed at creation — ungroup and recreate to change it. Deleting members until fewer than two remain dissolves the group on its own.

Groups are for organizing the canvas; they do not change how the signal is processed.

## Align and distribute

With **two or more** nodes selected, right-click one of the selected nodes and choose from **Align**:

- **Left**, **Right**, **Top**, **Bottom** — edges to the selection's bounding box on that side.
- **Centre on Vertical Line (same x)**, **Centre on Horizontal Line (same y)** — centres on one line through the box centre.

**Distribute > Horizontally** or **Vertically** keeps the outer two nodes fixed and spaces the rest with equal gaps between edges. It needs three or more nodes to move anything.

A selection that touches a collapsed subcircuit is refused — nothing moves, and the message tells you to expand that subcircuit first.

## Auto layout

**Edit > Auto Layout**, or **Auto Layout** on the node or empty-canvas context menu, arranges every node left-to-right in topological layers: sources start on the left and each node sits one column right of its longest upstream chain, with nodes in one layer stacked vertically. The layout keeps the graph's current top-left corner and is one undo step. Members of a collapsed subcircuit are laid out too, so its block follows them.

## Snap to grid

- Right-click a selected node and choose **Snap selection to grid** to round the selected nodes onto the 24 px grid.
- **Edit > Snap to Grid** makes dragged nodes snap too. It is off by default and lasts for the session.

Every node's title bar and outline use its component type's colour, so the kinds are distinguishable at a glance.

Node titles show the component type's abbreviation in place of the type name — **AMP 103** for an Amplifier with id 103, **ATT** for Attenuator, **SW 2:1** for an SPDT Switch (2:1), **SW 1:3** and **SW 3:1** for SP3T Switches, **SW 1:4** and **SW 4:1** for SP4T Switches, and so on. The number is the component id used everywhere else. Hovering the node body shows the full label (for example **Amplifier 103**) on the first line of its tooltip.

## RF switches

In **Properties**, select **T1**, **T2**, or another available throw. In a 1:N switch, the selected output uses **Insertion Loss (dB)** and the other outputs use **Isolation (dB)**. In an N:1 switch, the selected input uses insertion loss and the other inputs leak at the isolation level.

To use frequency-dependent insertion loss, enable **S-parameter mode** and **Browse** for a Touchstone file: `.s3p` for SPDT, `.s4p` for SP3T, or `.s5p` for SP4T. Order the ports COM, T1, T2, then the remaining throws. The selected path uses the file's transfer in the switch's direction instead of the fixed insertion loss. The isolation setting still applies to the other paths. If the file cannot be used, the switch uses the fixed insertion loss.

Select **Enable** under **Nonlinearity** to model compression and third-order intermodulation on the selected path in either mode. Enter output-referred **P1dB (dBm)** or **OIP3 (dBm)**, as for an [amplifier](amplifier.md). If OIP3 is left at its default of 100 dBm, a configured P1dB sets the intercept to P1dB + 9.6 dB. Otherwise the entered OIP3 controls the model. Nonlinearity is off by default and does not affect isolation.

The SP4T 4:1 output is refused when nonempty inputs use different frequency grids or mix RF and complex-baseband domains. An empty inactive throw, such as an ADC with a disconnected input, does not suppress the selected signal.

## Graphs

A project can hold several graphs — named records, each with its own circuit. The bar at the top of the Node Editor manages them:

- The **combo** at its left picks the active graph. Switching replaces the whole live circuit with the chosen record's circuit; a switch is not an undo step, and the undo history and selection are cleared. It does not by itself change the saved file: the first save after a switch asks for a file name.
- **Add** appends an empty graph with the name typed in the field beside it; **Duplicate** copies the active graph under a unique name; **Rename** and **Delete** act on the active graph, and Delete always asks first, because deleting the active graph discards its live work.

The bar sits inside the Node Editor window, above the canvas: it is visible whenever the Node Editor is visible, and panning the canvas does not move it.

On Windows, the canvas pan (viewport) is remembered per graph in session state and restored with the project: reopening a project puts each graph's canvas where you left it. On other platforms it is not persisted. A pan at the default position is not stored, and **Save As** carries every graph's viewport along.
