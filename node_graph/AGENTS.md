# node_graph — AGENTS.md

## Purpose

Own the node-graph model and its editor UI, plus the shared DSP rewire pass: the topology-only
`NodeGraphEngine` (nodes, links, probes, groups), the ImNodes-based `NodeGraphWidget` (rendering,
interaction, schematic symbols), and `rewireComponentInputs()`.

## Ownership

- `include/node_graph_engine.h` — `GraphNode`, `GraphLink`, `SignalSource`, `NodeGraphEngine`, and the view-layer `NodeKind` enum with `themeColor()`
- `src/node_graph_engine.cpp` — topology, probe, and group implementation
- `include/node_graph_widget.h` — `NodeGraphWidget`
- `src/node_graph_widget.cpp` — node/link rendering, canvas menu, link creation/deletion, hover
- `src/node_graph_widget_groups.cpp` — group backgrounds, collapsed group blocks, rubber-band selection, group rename
- `include/node_layout.h` / `src/node_layout.cpp` — pure align and distribute geometry (no ImGui); compiled into `node_graph_engine`
- `src/node_graph_widget_layout.cpp` — the widget's align, distribute, and snap-to-grid selection read, collapsed-subcircuit refusal, and refusal message
- `src/node_graph_widget_tooltips.cpp` — pin, node, link, and collapsed-subcircuit hover tooltips (signal summary plus interaction hints, plus the analyzer-measured SNR row on the node-body tooltip)
- `imnodes_adapter.cmake` — adapts the pinned ImNodes source for rotated anchors and shared wire routing
- `src/schematic_symbols.cpp` — per-`NodeKind` schematic symbol drawing
- `include/schematic_export.h` / `src/schematic_export.cpp` — UI-free SVG schematic
  renderer for the design report (`schematic_export::renderSvg`): walks a
  `NodeGraphEngine` plus a position snapshot and emits an inline SVG using the
  shared canvas tokens). Positions are grid space (pan-independent) and come
  from the serialized project data or the
  widget (`gridPositionForSave()`), never from the engine (position-free by
  contract); `layoutMissingTopologically()` layers unplaced nodes by graph
  depth. Label→kind/abbrev rules are injected (`LabelStyle`) so the module
  never depends on the app-layer `ComponentTypeRegistry`; the app builds them
  in `RfSimulatorApp::schematicLabelStyle()`. Compiled into `node_graph_engine`
  (no ImGui).
- `include/rewire.h` / `src/rewire.cpp` — `rewireComponentInputs()`, the shared rewire loop
- `CMakeLists.txt` — `simulator::node_graph_engine` (pure data, no ImGui) and `simulator::node_graph_widget` (ImNodes UI)

## Local Contracts

- **Footprint rotation:** `rotation_quarters` rotates the glyph; `footprint_rotation_quarters` rotates the body and logical ports. Both advance together on a rotate command, but remain separate so legacy glyph-only projects retain their port layout. Odd turns swap the 96×64 body dimensions; input/output identity and topology never change.
- **Connector anchors and wires:** the build adapts the pinned ImNodes source to provide `SetPinAnchor`, which sets a pin's screen position, outward direction and body bounds before hover resolution and link rendering. Drawing, hit-testing, box selection, drag preview and minimap use one route: a polyline of straight segments with sharp corners (no Bezier arcs). Each pin leaves along a stub of at least `kLinkRouteMinBend` (16 graph-space units, scaled only for the minimap) before its first bend; backwards or blocked wires detour around their endpoint bodies' clearance outlines. A visible endpoint wire takes hover and click precedence over its own transparent node chrome, but not over pins, RF bodies, or unrelated nodes. Collapsed-group pins retain stock ImNodes placement.
- **Engine/widget split:** `node_graph_engine` includes no ImGui/ImNodes header and holds only topology, probes, groups, and id counters; `node_graph_widget` owns all ImGui/ImNodes rendering and interaction. The engine never reads, stores, or returns `NodeKind`: it is derived from `GraphNode::label` at render time (`NodeGraphWidget::kindForLabel()`). `themeColor()` returns a plain `uint32_t` in ImGui's default `IM_COL32` layout (0xAABBGGRR, red in the low byte, built by `rgbToImU32()`), so the engine keeps no UI dependency and the widget casts it to `ImU32` without swapping channels. The colour values come from `core/include/ui_tokens.h` (`simulator::ui_tokens`), the app's shared token header; the switch only maps `NodeKind` onto the `kAccent*` tokens. The label→`NodeKind` derivation resolves the **longest** matching label prefix, so overlapping prefixes (e.g. `SPDT Switch` and `SPDT Switch (2:1)`) cannot depend on registry order.
- **Node colour and symbol placement:** ImNodes' node chrome is transparent; `drawRfNodeBody()` draws the component body, which is 96×64 or 64×96 at odd quarter turns. `drawRfNodeFrame()` draws the amber selection cue after `EndNode`. The glyph is centred on the body. Collapsed blocks retain their own content-sized layout and symbol placement.
- **Connector layout and title width:** connector attributes remain zero-width; explicit anchors rotate each side's equally spaced pins with the body. `observedConnectors()` reports pin identity, anchors and drawn label bounds. Horizontal labels fit their slot; labels shrink together on a side when necessary to avoid overlap. Probe colours follow the same logical output pin.
- **Schematic symbol box:** every `NodeKind` glyph in `schematic_symbols.cpp` draws inside one 48×32 design box centred on the 96×64 body, with 2 px strokes. Terminal leads run to the box edge at x = ±24. Labels (ATT, M) share one slot below the box, at +17 px from the centre. Equalizer, ADC, and Mixer keep a 20 px minimum extent. The Unknown kind draws a dashed frame with a vector "?" at half alpha. `drawSchematicSymbol()` is public so the geometry test can measure the drawn vertices. It keeps the signature `(ImDrawList*, ImVec2 center, NodeKind, ImU32)`.
- **Abbreviated node titles (display only):** `drawNodes()` titles nodes with
  `abbreviatedLabel(node.label)`: the shared `longestPrefixMatch()` helper resolves the
  **longest** matching registered prefix (the same helper `kindForLabel()` uses, so the two
  cannot drift), and the title is `abbrev + label.substr(prefix.size())` — "Amplifier 103" →
  "AMP 103". The stored label never changes. Fallbacks: no matching prefix, or the matched
  type's abbreviation empty, keep the full label. The abbreviation is registry data
  (`ComponentTypeDescriptor::abbrev`, set per row in `component_type_registry.cpp`); the app
  passes it through `registerNodeKind(label_prefix, kind, abbrev)`. Because titles abbreviate,
  the node-body tooltip's first line shows the full stored label, above the engine summary.
- **Part number below the body (display only):** the part number is not an ImGui row inside
  `BeginNode`; `drawNodes()` draws it on the draw list after `EndNode()`, centred on the 96 px
  body and one half item-spacing below `body_max.y`, in the disabled-text colour and clamped with
  `fitTitleToWidth(part, BODY_W)` so it never widens the node. A library part's node height is
  therefore one text row shorter than before (title + body only), and library and manual nodes of
  the same kind have the same height. `GraphNode::part_number` and its write path
  (`setNodePartNumber`, `swapLibraryPart`, undo/redo) are unchanged.
- **The engine stays topology-only:** it stores no physical link policy. `graphLinkAllowed()` lives in `common/graph_link_policy.h`; `CircuitRuntime::connect()` validates live app links, and the app-bound `ProjectSerializer` restores links through the same runtime command. `rewireComponentInputs()` applies the physical policy before binding DSP inputs.
- `void rewireComponentInputs(std::span<IComponentEngine *const> components, const NodeGraphEngine &graph)` is the single rewire loop shared by `CircuitRuntime` and the `test_flow` harness. It builds source-output, linked-input, and source-component lookup maps once per call, preserving the first valid link and first graph output pin selected by `graph.getSourceForInput()` plus the first span component for a shared `SignalNode`. For every component and input pin `k` it resolves the linked upstream output, gates the connection with `graphLinkAllowed()`, and binds `node().inputs[k]` to `&source.node->outputs[source.output_index]`, or to `nullptr` when the pin is unlinked, physically disallowed, or the resolved port index is out of range.
- Groups (`Group`, `GroupBoundaryPin` from `common/include/group.h`) remain a visual layer stored in `NodeGraphEngine`; `GraphEditorActions` is the app-side mutation adapter, while `NodeGraphWidget` only renders and requests edits.
- Node, pin, and link IDs are monotonic and reset by `CircuitRuntime`; group and boundary-pin IDs are reset by `GraphEditorActions`. The one rewind is `CircuitRuntime::restoreComponent()`, which lowers the node and pin counters to the removed ids so the rebuild reuses them, then restores both to at least their prior values; the link and component counters only rise. `.rfsim` persists only the component-ID counter; group IDs are freshly allocated on load.
- `CircuitRuntime::removeComponent()` removes an engine through its owned registry and rewires synchronously before returning, so no surviving component holds a dangling `Spectrum*` into the destroyed engine's `SignalNode`.
- **Probe colour is stable per probe:** `NodeGraphEngine::probeColorSlotForPin()` returns the colour slot assigned when the probe was added (lowest free 0..7), not the probe-list position. Removing another probe frees its slot without recolouring the survivors, so the node canvas's probe rings and the Spectrum Analyzer legend keep the same colour for one probe. The graph refuses a ninth probe. `probeSlotForPin()` stays the list position used for ordering and tooltips.
- `NodeGraphEngine::remapNodeReferences()` moves group membership and probe slots from a retired node onto its successor. It does not check ports; `EditorCommands::swapLibraryPart()` refuses port mismatches before calling it. `NodeGraphWidget::selectNode()` makes one node the ImNodes selection and needs the node in the pool, which `setNodeEditorSpacePosition()` guarantees.
- `topologicalOrder()` counts only links whose start and end pins both resolve to graph nodes;
  stale or dangling links are not treated as graph edges or cycles.
- `NodeGraphEngine::canAddLink()` — backed by `inputHasLink()` and `wouldCreateCycle()` — is the editing policy for link creation: it rejects a second link into an occupied input pin and any link that would close a directed cycle. `CircuitRuntime::connectWithReason()` returns typed refusal reasons for invalid pins, incompatible ports, occupied inputs, and cycles; the legacy `connect()` API still returns only an optional link id. `addLink()` itself stays permissive for low-level callers that intentionally build multi-source inputs.
- `NodeGraphWidget` reads a const graph and sends topology/editor requests through `NodeGraphWidgetActions`; it does not commit links or mutate probes/groups itself. `connectLink` carries `LinkCreationResult` so the app's refusal reason reaches the widget. Rejected pin drags show a four-second non-modal notice on the canvas child's draw list (`Input already connected` or `Connection would create a cycle` for those policy refusals); accepted links remain quiet.
- `NodeGraphWidget` caches each node's pan-independent grid position: `drawNodes()` refreshes it for
  visible nodes and `captureGridPositions()` snapshots every node after a project load. Collapsed
  group members stop being drawn and are dropped from the imnodes pool, so
  `drawGroupCollapsedBlocks()` places each block from that cache (never from the per-frame
  screen-position map). `drawLinks()` treats "both endpoints hidden" as an internal link only when
  both belong to the *same* collapsed group; a link between two different collapsed groups is drawn
  through both groups' synthesized boundary pins.
- App placements use `NodeGraphWidget::nodeBoundsExcluding()` and `setNodeEditorSpacePosition()` so graph enumeration, position caches, and ImNodes dimensions stay inside the widget. Bounds exclude supplied current-batch IDs. Visible component nodes cache measured dimensions after `EndNode`; hidden/unregistered components use cached positions/dimensions or a 260×160 estimate, and missing positions default to the origin. No invalid ImNodes dimension lookup is made.
- `setNodeEditorSpacePosition()` compares requested editor coordinates after subtracting the current pan, using a tolerance scaled by the pan and requested coordinates. It returns whether the stored grid origin changed; an unchanged origin is still registered and cached when a visible node has not reached `BeginNode`.
- Library Add uses `placeInView()` to place in the last drawn canvas clip rectangle, in editor space. It avoids windows above the canvas, visible nodes, and collapsed groups where a slot fits; on a packed canvas it prefers overlapping nodes to putting the new node behind a window. It does not change the pan or focus the canvas.
- `drawGroupCollapsedBlocks()` caches each rendered synthetic block's actual editor-space bounds after `EndNode`; `nodeBoundsExcluding()` unions those bounds only for groups still collapsed and recorded as rendered. It rebuilds the group cache each draw and `clearPositionCache()` clears it, while current-group checks prevent expanded or removed IDs from contributing.
- `gridPositionForSave()` supplies every stored position: project save, checkpoints, the git
  overlay's live side, the design report, and undo records. It reads the imnodes pool's grid
  directly for registered visible nodes; unregistered nodes and collapsed-group members use the
  cached grid position, or the origin — never the pan, so saves under two different pans are
  byte-identical. `editorPositionForSave()` remains the editor-space read (grid plus pan) for
  agent and layout consumers, with the same gate plus the current pan. Editor-space coordinates
  are grid space plus pan.
- `detectNodeMoves()` runs after `EndNodeEditor` and, on a global left-button release, compares
  `GetNodeGridSpacePos` against the `m_prev_node_grid_positions` baseline and then refreshes it;
  every baseline writer (`setNodeEditorSpacePosition`, `syncNodesFromEngine`,
  `captureGridPositions`, the hidden-member restore in `drawNodes`) stores grid space. A pan
  shifts only editor coordinates, so view state never fires `onNodeMoved` and never dirties the
  project; a real drag, align, distribute, and snap still do. `nodeEditorPosition()` is the
  headless-safe editor-space cache accessor (`m_last_node_editor_positions`, refreshed for drawn
  nodes each frame); it feeds `nodeBoundsExcluding()`, whose bounds stay editor-space alongside
  the collapsed-block bounds.
- The widget caches its canvas pan for reads after ImNodes is gone: `draw()` refreshes
  `m_cached_panning` from `EditorContextGetPanning()` immediately after `EndNodeEditor()` (the
  only place the pan changes), `setPanning()` applies an incoming pan through
  `EditorContextResetPanning()` on the widget's own context and mirrors it into the cache, and
  `cachedPanning()` reads the plain member. The app's exit-time viewport save reads only that
  cache: `src/main.cpp` destroys the ImNodes context before `~RfSimulatorApp()`, and
  `exitApplication()` skips the destructor with `std::exit(0)`.
- `NodeGraphWidgetActions` is the widget's command boundary for link/component/probe/group/selection/layout edits. It carries `beginEditGroup`/`endEditGroup`, so a multi-item canvas delete (nodes and links together) opens one undo record and closes it with a label naming the count or the removed node. `onNodeMoved` and `onNodeHover` remain app callbacks for notification/tooltip data; no widget path mutates the graph or editor records directly.
- **Align and distribute:** `node_layout` computes new editor-space positions from sizes the widget measured and never touches ImNodes. The widget sends every selected node in one `NodeGraphWidgetActions::moveNodes` call, so `EditorCommands::moveNodes()` sees the whole selection. A collapsed block, or a member of a collapsed group, in the selection is refused before anything moves; the refusal text shows in a modal. Align uses the selection's bounding box; distribute keeps the outer two nodes fixed and spaces the rest with equal edge gaps. The right-clicked node must be in the selection for the Align and Distribute entries to be enabled.
- **Stale selection entries:** ImNodes keeps a selection entry after its node leaves the pool (a node hidden by a collapse, or removed), reading back as an invalid id, and reuses the freed slot later. `NodeGraphWidget::liveSelection()` drops every entry that is not a live component node or a collapsed block, so layout and the Align/Distribute count never see them. The widget records the collapsed subcircuits that had a selected member at the start of each draw (`rememberCollapsedSelection()`), so a refusal can still name the subcircuit after ImNodes has pruned its members. A stale entry alone does not refuse: an expanded block's entry is ignored.
- **Grid snapping:** `setGridSnapping()` stores a member that `setupDarkTheme()` copies into `ImNodes::GetStyle().Flags` at the start of each draw, so the Edit menu's `Snap to Grid` toggle (`app/src/app.cpp`) switches ImNodes' drag snapping from the next frame. It is session-only and off by default. ImNodes' grid is its default 24 px in grid space; there is no spacing setting. `snapSelectionToGrid()` sets the bit for its own `ImNodes::SnapNodeToGrid` calls and restores it, so it works with the toggle off. It refuses a collapsed selection as align does, skips nodes not in the pool (`SnapNodeToGrid` would create them at the origin), and reports a changed position through `onNodeMoved`, which marks the project dirty. Its moves are recorded as one undo record through `onNodeMoved`.
- Hover tooltips are the discoverability surface for the editor's gestures, so the chords they print are the ones `NodeGraphWidget::handleProbeClick()` implements — **Ctrl+click adds a probe** (the Spectrum Analyzer plots that signal), **Shift+click removes it** — and Help/Tutorial wording must match. A tooltip is suppressed while a mouse button is dragging and while a pin owns the hover, so a pin hover never stacks the node tooltip on top of the pin tooltip. The node probe hint reports the probe slot already held by the node's *first* output, the port a node-body Ctrl+click targets.
- **Delete routing:** `NodeGraphWidget::handleNodeDeletion()` removes selected links and nodes only while the Node Editor window is focused (`ImGuiFocusedFlags_RootAndChildWindows | ImGuiFocusedFlags_NoPopupHierarchy`) and no widget owns text input (`ImGui::GetIO().WantTextInput`). A canvas-hosted popup does not count as the canvas, and another window's selection or a text field keeps Delete for itself. The whole Delete opens one edit group, so undo restores every removed link and node together.
- **Properties popup:** bare E prefers the hovered component on the canvas, otherwise the focused canvas's single selected component (no selected links). An active control, text input, or open popup blocks the shortcut. The floating popup is constrained to the visible canvas, follows its original component, and closes on Escape, an outside click, or when its target disappears. It is view state; graph resets invalidate its target. The widget owns routing and placement; the app owns parameter drawing and edits.
- **Shared canvas edit commands (TRS-20):** the node context menu and the app's Edit menu route through `NodeGraphWidget`'s `CanvasEditCommand` dispatch. `canvasEditCommandAvailable()` mirrors the context menu's enable rules with a `context_node_id` parameter (right-clicking does not select, so a clicked node alone makes Duplicate/Remove available); `runCanvasEditCommand()` runs one command — a no-context Duplicate of several nodes is one edit group ("Duplicate selection"), a no-context Remove is `deleteSelection()`, extracted from `handleNodeDeletion()`, which sets the canvas editor context first. `drawAlignSubmenu()` / `drawDistributeSubmenu()` draw the layout submenus for both surfaces (the context menu passes `require_context_selected = true`); both set the canvas context first, as `canvasEditCommandAvailable()` does. `canvasFocused()` exposes the Delete-key gate's reading for the app's Ctrl+D / Ctrl+A bindings and is cleared when a draw skips the editor.
- **Canvas notice layer:** the removal/undo notice is painted on the ImNodes canvas child's draw list, which `draw()` captures while the editor scope is open and `drawNotice()` paints into after `EndNodeEditor()`. ImGui submits a window's own draw list before its child windows', so a notice drawn on the Node Editor window's list is always covered by the opaque canvas. `NodeGraphWidget::noticeDrawList()` is the test seam for that target; the notice's text, its four-second lifetime, and its bottom-left position are unchanged.
- The probe hints are gated on the pin `handleProbeClick()` would actually target. For a collapsed block that pin is `NodeGraphEngine::firstOutputBoundaryPin()` — the handler reads it too, so the two cannot drift — and consequently a group with no cross-boundary output link prints no probe hint, while a block whose boundary pin already holds a probe reports its slot instead of advertising a probe (input-only boundary links are not a target).
- **Node-body hover carries the label and SNR row:** the widget prints the node's full stored label (the canvas title is the abbreviated form), then the app callback's summary, then `SNR: <value> dB` or `SNR: --`, then the optional `NodeHoverInfo::snr_note` line (set for PFB channels to name the passband definition), then the interaction hints. Measurement policy stays outside the widget: the app uses analyzer RBW for ordinary outputs and the PFB's passband active-channel SNR for PFB output 0. The widget has no analyzer/PFB measurement dependency. Empty summaries suppress the tooltip; pin, link, and collapsed-subcircuit tooltips remain unchanged.

## Work Guidance

- Add a component type = one `NodeKind` enumerator plus a `themeColor()` case and a `schematic_symbols.cpp` drawing case; the app registers the label prefix and abbreviation through `NodeGraphWidget::registerNodeKind()` from the `ComponentTypeRegistry` row's `label_prefix` + `kind` + `abbrev` (every registered type declares a non-empty abbreviation).
- Keep `rewireComponentInputs()` the only rewire implementation; do not add a second rewire loop in `app/` or `test_flow/`.

## Verification

- `ctest --test-dir build` must pass with zero failures.
- `tests/test_schematic_export.cpp` (`test_schematic_export`, UI-free) covers the
  position-source contract (snapshot drives geometry, placed nodes untouched),
  the topological fallback, XML escaping, kind accents through `themeColor()`,
  CSS-variable canvas tokens, probe badges, part numbers, group outlines, and
  highlight dimming.
- `tests/test_node_graph_engine.cpp` covers graph add/remove, link topology, probes, id counters, groups, `themeColor()`, and the `[rotation]` cases (`rotation_quarters` default, `normalizeRotationQuarters()`, `setNodeRotation()` including the unknown-node refusal); `tests/test_node_graph_rewire.cpp` characterizes empty, unlinked, and graph-only source bindings plus first-link precedence and dangling-link skipping, and benchmarks two-input chains. `tests/test_issue87_flow.cpp` covers shared link policy and flow behavior.
- `test_engine/ui_tests.cpp::hover_tooltips_node_link_subcircuit`: node-body, link, and collapsed-subcircuit hovers each raise a tooltip window, and an empty-canvas point raises none. The node-body case asserts the `onNodeHover` summary and `snr_dB`. The test checks window existence only, not tooltip text. The SNR value is asserted in `tests/test_node_hover_snr.cpp` up to the callback's `NodeHoverInfo`. No test asserts the rendered `SNR:` string.
- `test_engine/ui_tests.cpp::component_properties_popup` drives the live E shortcut, hover precedence and selected fallback, edge placement, input ownership, shared parameter edit and undo, dismissal, and removal of the target. `component_properties_popup_s21_profile` checks same-size gain-table edits and undo across both surfaces.
- `tests/test_rf_node_connectors.cpp` (`test_node_editor`): the headless connector probe, which also checks the drawn label text (`ConnectorAnchor::label`): `COM`, `T1`, `T2`, `IN`, and `OUT` appear whole, and a label wider than the strip is trimmed with `...` and still fits it. A 1-in/1-out Amplifier's connectors sit on the body centre line at the node edges, `IsPinHovered` returns each connector's own pin at its point, and no pin is hovered 30 px outside the node. A 1-in/2-out Splitter and a 2-in/1-out Mixer split the body height into equal slots symmetric about the axis, and each slot point hit-tests its pin; three- and four-pin sides (Circulator, Directional Coupler) split and label ports `1`..`N` the same way. Route cases cover straight-segment geometry, sharp bend angles, a minimum stub at both pins, endpoint containment, obstacle avoidance across footprint rotations (including redirected links), and hover/click on the drawn route.
- `tests/test_component_dispatch.cpp` (`test_component_library`): every registry `label_prefix` maps to its kind and every registry `abbrev` resolves through the widget; longest-prefix order-independence is pinned for `kindForLabel()` and `abbreviatedLabel()`; unmatched labels and empty abbreviations fall back to the full label.
- `test_node_editor` (`tests/test_schematic_symbols.cpp`): every glyph's drawn vertices stay in the 48×32 box (1 px AA slack, label text only in the label slot), the Equalizer/ADC/Mixer 20 px floor holds, and the Unknown glyph differs from every other symbol. The `[symbols][rotation]` case rotates every glyph by 1–3 quarters and bounds the footprint inside the body (32×48), and checks quarters 0, 4, and 8 leave the vertices untouched.
- `tests/test_rf_node_body.cpp` (`test_node_editor`): the RF body fills the 96×64 box with the body colour and brightens on hover; the unselected frame draws nothing; the amber `kRfSelectionCue` is drawn only when selected, on both vertical edges as well as the title rule; every `kRfNodeChromeCols` entry is listed and `kRfNodeChromeBase` has zero alpha.
- `test_engine/ui_tests.cpp::node_one_in_one_out_has_one_pin_row` and `node_long_title_clamped_to_body_width`: a 1-in/1-out Amplifier is the same height as a 0-in/1-out Generator. The clamp case registers a longer `Digital Step Attenuator ` prefix (trailing space) with an empty abbreviation, whose fallback keeps the full label wider than the body, and asserts the node stays within body width plus node padding (112 px) — the abbreviated titles ("SW 2:1") alone would never clamp.
- `test_engine/ui_tests.cpp::node_selection_cue_drawn`: selecting a node paints the amber cue on the canvas child's draw list, on both vertical node edges in the lower half, and clearing the selection removes it. `test_engine/ui_tests.cpp::node_rf_body_drawn` places the generator where no other node overlaps its rect (it fails rather than measure a neighbour), then checks that `drawNodes` paints the body-fill box at 96×64, centred on the body centre the widget recorded for its connector. The 112 px and one-row cases above still hold: the body, the 8 px padding, and the zero-width connector columns keep the width, and a 1-in/1-out node has the same height as a 0-in/1-out one.
- `tests/test_node_layout.cpp` covers align and distribute for every mode, with two and three or more nodes, and the no-op cases. `tests/test_editor_commands.cpp` `[layout]` cases cover `moveNodes`, the collapsed refusal, one-step undo, and the undo invalidation. `test_engine/ui_tests.cpp::node_align_menu` drives the right-click menu and undoes the align with Ctrl+Z.
- `tests/test_editor_commands.cpp` cases `Delete removes the selection only while the Node Editor is focused` and `Delete is ignored while a text field owns the keyboard` cover the delete-routing contract, and `test_engine/ui_tests.cpp::undo_redo_shortcuts` covers a canvas Delete and its Ctrl+Z restore. That case also asserts the removal notice paints on the canvas child's draw list, not the Node Editor window's, and that its rect fits the canvas clip rect.
- `tests/test_editor_commands.cpp` `[grid]` cases cover the default-off state and the toggle flag, the command's rounding, the no-op on a snapped selection, and collapsed refusal. `test_engine/ui_tests.cpp::node_snap_menu` drives the menu, and `node_grid_snap_drag` drags a node with the toggle off and on.

## Child DOX Index

No child docs. `node_graph/` is a flat two-target module.
