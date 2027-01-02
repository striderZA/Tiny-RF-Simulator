#pragma once

#include <vector>

// Pure geometry for the node editor's align and distribute commands. Positions are editor-space
// top-left corners and sizes are node width and height, both in ImGui logical pixels. This header
// has no ImGui types, so the layout maths is testable without a context.

struct LayoutPoint {
    float x = 0.0f;
    float y = 0.0f;
};

struct LayoutSize {
    float x = 0.0f;
    float y = 0.0f;
};

struct LayoutItem {
    int node_id = -1;
    LayoutPoint position;
    LayoutSize size;
};

// A node placed at `position`. The layout functions return one move per input item, including
// items that stay where they are, so a caller can check the whole selection.
struct LayoutMove {
    int node_id = -1;
    LayoutPoint position;
};

enum class AlignMode {
    Left,
    Right,
    Top,
    Bottom,
    CentreHorizontally, // centres on one vertical line: shared x
    CentreVertically,   // centres on one horizontal line: shared y
};

enum class DistributeAxis { Horizontal, Vertical };

// A directed signal edge between two layout items (source output -> target input).
struct LayoutEdge {
    int from = -1;
    int to = -1;
};

// Left-to-right layered layout. Each item's column is its longest-path depth from a source
// (sources, and items on a cycle, sit in column 0), and items in one column stack vertically in
// their current vertical order (ties by node id). The first column starts at `origin`, columns
// use their widest item for spacing, and rows use each item's height. Every input item gets a
// move, so callers can check the whole list.
std::vector<LayoutMove> autoLayoutNodes(const std::vector<LayoutItem> &items,
                                        const std::vector<LayoutEdge> &edges, LayoutPoint origin,
                                        float column_gap = 80.0f, float row_gap = 28.0f);

// Aligns every item to the selection's bounding box: the leftmost or rightmost edge, or the
// centre of that span. Fewer than two items come back unchanged.
std::vector<LayoutMove> alignNodes(const std::vector<LayoutItem> &items, AlignMode mode);

// Keeps the two outermost items fixed (lowest and highest leading edge) and spaces the others so
// the gaps between neighbouring nodes are equal. Fewer than three items come back unchanged.
std::vector<LayoutMove> distributeNodes(const std::vector<LayoutItem> &items, DistributeAxis axis);
