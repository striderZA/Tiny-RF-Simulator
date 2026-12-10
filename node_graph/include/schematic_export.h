#pragma once

#include "node_graph_engine.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

// UI-free SVG schematic renderer for the design report. It walks a
// NodeGraphEngine (topology only) plus a position snapshot and emits a
// self-contained inline SVG using the shared canvas tokens (ui_tokens.h), so
// the drawing matches the app's node editor. The engine is position-free by
// contract: positions are grid space — pan-independent — taken from the
// serialized project data ("pos" fields, which every save stores grid-space)
// or the widget's gridPositionForSave(), never from GraphNode or the
// editor-space frame.
namespace schematic_export {

// One node's top-left position in grid space, as persisted per component in
// the project file: the canvas pan never changes it.
struct Point {
    float x = 0.0f;
    float y = 0.0f;
};

// Node id → top-left position. A node missing from the map is laid out by the
// topological fallback (see layoutMissingTopologically).
using PositionMap = std::unordered_map<int, Point>;

// How node labels map to the view-layer kind and the compact title, resolved
// by the caller. The app builds both from ComponentTypeRegistry (the same
// rules NodeGraphWidget::kindForLabel()/abbreviatedLabel() apply: longest
// matching prefix wins); tests pass their own tables, keeping this module
// free of the app-layer registry.
struct LabelStyle {
    // Longest matching prefix decides; no match → NodeKind::Unknown.
    std::function<NodeKind(const std::string &)> kind_for_label;
    // Full label when no prefix matches or the abbreviation is empty.
    std::function<std::string(const std::string &)> abbreviated_label;
};

// One renderable schematic: the graph's topology, its position snapshot, and
// the label rules. A copyable, self-contained value the app fills once at
// export time; positions come from the serialized project data or the widget,
// never from the engine (which stays position-free by contract).
struct GraphSnapshot {
    NodeGraphEngine graph; // topology only
    PositionMap positions;
    LabelStyle style;
};

// The node ids to emphasize. Empty means no highlight: every node draws at
// full strength. With a highlight, emphasized nodes draw a wider accent
// outline and everything else is dimmed.
using Highlight = std::vector<int>;

// Completes `positions` for every engine node it does not already place, so a
// snapshot missing some entries (or an entirely absent one) still renders.
// Missing nodes are layered left to right by graph depth (sources at the left,
// sinks at the right); existing positions are never moved.
PositionMap layoutMissingTopologically(const NodeGraphEngine &graph, const PositionMap &positions);

// Renders the schematic as an inline `<svg>` fragment with a viewBox sized to
// the content. All node/link/group text is XML-escaped. Draws rounded node
// boxes with per-kind accent outlines, pin dots with the engine's pin labels,
// orthogonal links, group outlines, and a `P<n>` badge on probed outputs.
std::string renderSvg(const NodeGraphEngine &graph, const PositionMap &positions,
                      const LabelStyle &style, const Highlight &highlight = {});

// The node ids whose label matches any of `stage_labels` exactly, so a
// budget cascade's stage names can emphasize the traversed schematic path.
Highlight nodesForStageLabels(const NodeGraphEngine &graph,
                              const std::vector<std::string> &stage_labels);

} // namespace schematic_export
