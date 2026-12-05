#include "schematic_export.h"

#include "ui_tokens.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>

namespace schematic_export {
namespace {

using ui_tokens::imU32FromRgb;

// Node body size, matching the canvas's 96x64 RF body plus the 8 px ImNodes
// padding per side (112 px wide node).
constexpr float kBodyW = 96.0f;
constexpr float kBodyH = 64.0f;
constexpr float kNodeW = kBodyW + 16.0f;
constexpr float kNodeH = kBodyH + 8.0f;
constexpr float kNodeRadius = 6.0f;
constexpr float kTitleH = 18.0f;
constexpr float kPinDotR = 3.0f;
// Fallback layout spacing.
constexpr float kFallbackColGap = 80.0f;
constexpr float kFallbackRowGap = 28.0f;

struct Rgb {
    uint8_t r, g, b;
};

Rgb rgbOf(uint32_t token) {
    return Rgb{static_cast<uint8_t>((token >> 16) & 0xFF),
               static_cast<uint8_t>((token >> 8) & 0xFF), static_cast<uint8_t>(token & 0xFF)};
}

std::string hexOf(uint32_t token);

// Prints a plain 0xRRGGBB token as `var(--name, #rrggbb)`: the value rides the
// CSS variable so the same document prints light; the fallback carries the
// token's own dark-screen value for documents that lack the variable.
std::string cssToken(const char *name, uint32_t token) {
    return std::string("var(--") + name + ',' + hexOf(token) + ')';
}

std::string hexOf(uint32_t token) {
    const Rgb c = rgbOf(token);
    std::ostringstream out;
    out << '#' << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << int(c.r)
        << std::setw(2) << int(c.g) << std::setw(2) << int(c.b);
    return out.str();
}

// themeColor() returns the IM_COL32 layout (0xAABBGGRR, red in the low byte);
// unpack that before printing as #rrggbb.
std::string hexOfKind(uint32_t kind_color) {
    return hexOf(((kind_color & 0xFF) << 16) | (kind_color & 0xFF00) | ((kind_color >> 16) & 0xFF));
}

struct Box {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

std::string f(float v) {
    std::ostringstream out;
    out << v;
    return out.str();
}

// Pin slot centres down one node side, symmetric about the body's centre line
// (the canvas's connector layout).
float pinOffset(int index, int count) {
    if (count <= 0)
        return kBodyH / 2.0f;
    if (count == 1)
        return kBodyH / 2.0f;
    const float step = kBodyH / static_cast<float>(count);
    return step * (static_cast<float>(index) + 0.5f);
}

// SVG text: `&` `<` `>` and quotes, so the value is safe in element content and
// in a double-quoted attribute.
std::string xmlEscape(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\'':
            out += "&apos;";
            break;
        default:
            out += ch;
            break;
        }
    }
    return out;
}

const char *defaultPinLabel(bool output) { return output ? "OUT" : "IN"; }

struct Edge {
    int from = -1;
    int out_index = 0;
    int to = -1;
    int in_index = 0;
};

std::vector<Edge> engineEdges(const NodeGraphEngine &graph) {
    std::vector<Edge> edges;
    edges.reserve(graph.links().size());
    for (const auto &link : graph.links()) {
        const int from_node = graph.nodeIdForPin(link.start_pin_id);
        const int to_node = graph.nodeIdForPin(link.end_pin_id);
        if (from_node < 0 || to_node < 0)
            continue;
        Edge edge;
        edge.from = from_node;
        edge.to = to_node;
        for (const auto &node : graph.nodes()) {
            if (node.node_id == from_node) {
                for (size_t i = 0; i < node.output_pin_ids.size(); ++i)
                    if (node.output_pin_ids[i] == link.start_pin_id)
                        edge.out_index = static_cast<int>(i);
            }
            if (node.node_id == to_node) {
                for (size_t i = 0; i < node.input_pin_ids.size(); ++i)
                    if (node.input_pin_ids[i] == link.end_pin_id)
                        edge.in_index = static_cast<int>(i);
            }
        }
        edges.push_back(edge);
    }
    return edges;
}

struct NodeBox {
    const GraphNode *node = nullptr;
    Box box;
    std::vector<Box> in_pins;
    std::vector<Box> out_pins;
};

Box pinBox(const NodeBox &nb, bool output, int index) {
    const Box &pin = output ? nb.out_pins.at(static_cast<size_t>(index))
                            : nb.in_pins.at(static_cast<size_t>(index));
    return pin;
}

} // namespace

PositionMap layoutMissingTopologically(const NodeGraphEngine &graph, const PositionMap &positions) {
    const auto edges = engineEdges(graph);
    // Longest-path depth (source = 0), one pass in topological order. Nodes on
    // a cycle keep depth 0 (no ordering claim).
    std::unordered_map<int, int> depth;
    for (const auto &node : graph.nodes())
        depth[node.node_id] = 0;
    for (const int node_id : graph.topologicalOrder()) {
        for (const auto &edge : edges) {
            if (edge.to == node_id) {
                const auto it = depth.find(edge.from);
                if (it != depth.end())
                    depth[node_id] = std::max(depth[node_id], it->second + 1);
            }
        }
    }

    // Rows per column, keeping existing positions untouched.
    std::unordered_map<int, int> column;
    std::vector<int> column_count;
    for (const auto &node : graph.nodes()) {
        if (positions.count(node.node_id))
            continue;
        const int col = depth[node.node_id];
        column[node.node_id] = col;
        if (col >= static_cast<int>(column_count.size()))
            column_count.resize(static_cast<size_t>(col) + 1, 0);
        column_count[static_cast<size_t>(col)] += 1;
    }
    std::vector<int> row_per_column(column_count.size(), 0);

    PositionMap result = positions;
    for (const auto &node : graph.nodes()) {
        const auto it = column.find(node.node_id);
        if (it == column.end())
            continue;
        const float x = static_cast<float>(it->second) * (kNodeW + kFallbackColGap);
        const float y = static_cast<float>(row_per_column[static_cast<size_t>(it->second)]++) *
                        (kNodeH + kFallbackRowGap);
        result[node.node_id] = Point{x, y};
    }
    return result;
}

std::string renderSvg(const NodeGraphEngine &graph, const PositionMap &positionsIn,
                      const LabelStyle &style, const Highlight &highlight) {
    std::set<int> highlighted(highlight.begin(), highlight.end());
    const bool has_highlight = !highlight.empty();

    PositionMap positions = layoutMissingTopologically(graph, positionsIn);

    // Node geometry: top-left from the snapshot, pins on each side.
    std::vector<NodeBox> boxes;
    boxes.reserve(graph.nodes().size());
    for (const auto &node : graph.nodes()) {
        NodeBox nb;
        nb.node = &node;
        const Point p = positions.count(node.node_id) ? positions.at(node.node_id) : Point{};
        nb.box = Box{p.x, p.y, kNodeW, kNodeH};
        const size_t inputs = node.input_pin_ids.size();
        const size_t outputs = node.output_pin_ids.size();
        for (size_t i = 0; i < inputs; ++i) {
            const float y = p.y + 4.0f + pinOffset(static_cast<int>(i), static_cast<int>(inputs));
            nb.in_pins.push_back(Box{p.x, y - kPinDotR, kPinDotR * 2.0f, kPinDotR * 2.0f});
        }
        for (size_t i = 0; i < outputs; ++i) {
            const float y = p.y + 4.0f + pinOffset(static_cast<int>(i), static_cast<int>(outputs));
            nb.out_pins.push_back(
                Box{p.x + kNodeW, y - kPinDotR, kPinDotR * 2.0f, kPinDotR * 2.0f});
        }
        boxes.push_back(nb);
    }

    // Content bounds with a margin for labels.
    constexpr float kMargin = 14.0f;
    float min_x = std::numeric_limits<float>::infinity();
    float min_y = std::numeric_limits<float>::infinity();
    float max_x = -std::numeric_limits<float>::infinity();
    float max_y = -std::numeric_limits<float>::infinity();
    for (const auto &nb : boxes) {
        min_x = std::min(min_x, nb.box.x);
        min_y = std::min(min_y, nb.box.y);
        max_x = std::max(max_x, nb.box.x + nb.box.w);
        max_y = std::max(max_y, nb.box.y + nb.box.h);
    }
    if (boxes.empty()) {
        min_x = min_y = 0.0f;
        max_x = 120.0f;
        max_y = 60.0f;
    }

    std::ostringstream svg;
    svg << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"" << f(min_x - kMargin) << ' '
        << f(min_y - kMargin) << ' ' << f(max_x - min_x + 2.0f * kMargin) << ' '
        << f(max_y - min_y + 2.0f * kMargin) << "\" font-family=\"sans-serif\">\n";

    // Groups behind everything, member boxes on top of them.
    for (const auto &group : graph.groups()) {
        if (group.member_node_ids.empty())
            continue;
        Box gb; // sentinel: x/y +inf, w/h -inf (max-right / max-bottom semantics)
        gb.x = std::numeric_limits<float>::infinity();
        gb.y = std::numeric_limits<float>::infinity();
        gb.w = -std::numeric_limits<float>::infinity();
        gb.h = -std::numeric_limits<float>::infinity();
        for (const int member_id : group.member_node_ids) {
            for (const auto &nb : boxes) {
                if (nb.node->node_id != member_id)
                    continue;
                gb.x = std::min(gb.x, nb.box.x);
                gb.y = std::min(gb.y, nb.box.y);
                gb.w = std::max(gb.w, nb.box.x + nb.box.w);
                gb.h = std::max(gb.h, nb.box.y + nb.box.h);
            }
        }
        if (!(gb.w > gb.x) || !(gb.h > gb.y))
            continue; // no member placed
        gb.x -= 10.0f;
        gb.y -= 10.0f;
        gb.w += 10.0f;
        gb.h += 10.0f;
        svg << "<rect x=\"" << f(gb.x) << "\" y=\"" << f(gb.y) << "\" width=\"" << f(gb.w - gb.x)
            << "\" height=\"" << f(gb.h - gb.y) << "\" rx=\"8\" fill=\"none\" style=\"stroke:"
            << cssToken("sch-title-bar", ui_tokens::kCanvasTitleBar) << ";stroke-width:1\" "
            << (has_highlight ? "opacity=\"0.55\"" : "opacity=\"0.8\"") << "/>\n";
        svg << "<text x=\"" << f(gb.x + 6.0f) << "\" y=\"" << f(gb.y + 12.0f)
            << "\" font-size=\"10\" fill=\""
            << cssToken("sch-title-bar", ui_tokens::kCanvasTitleBar) << "\""
            << (has_highlight ? " opacity=\"0.55\"" : "") << ">" << xmlEscape(group.name)
            << "</text>\n";
    }

    // Links as straight polylines between the pin dot centres.
    const auto edges = engineEdges(graph);
    for (const auto &edge : edges) {
        const NodeBox *from = nullptr;
        const NodeBox *to = nullptr;
        for (const auto &nb : boxes) {
            if (nb.node->node_id == edge.from)
                from = &nb;
            if (nb.node->node_id == edge.to)
                to = &nb;
        }
        if (!from || !to)
            continue;
        const Box fo = pinBox(*from, true, edge.out_index);
        const Box ti = pinBox(*to, false, edge.in_index);
        const float x1 = fo.x + kPinDotR;
        const float y1 = fo.y + kPinDotR;
        const float x2 = ti.x + kPinDotR;
        const float y2 = ti.y + kPinDotR;
        const float mid = (x1 + x2) / 2.0f;
        svg << "<polyline points=\"" << f(x1) << ',' << f(y1) << ' ' << f(mid) << ',' << f(y1)
            << ' ' << f(mid) << ',' << f(y2) << ' ' << f(x2) << ',' << f(y2)
            << "\" fill=\"none\" style=\"stroke:" << cssToken("sch-link", ui_tokens::kCanvasLink)
            << ";stroke-width:1.5\" opacity=\""
            << (has_highlight && !highlighted.count(edge.from) && !highlighted.count(edge.to)
                    ? "0.25"
                    : "0.9")
            << "\"/>\n";
    }

    // Nodes.
    for (const auto &nb : boxes) {
        const bool on = !has_highlight || highlighted.count(nb.node->node_id) > 0;
        const char *dim = on ? "" : " opacity=\"0.35\"";
        const NodeKind kind =
            style.kind_for_label ? style.kind_for_label(nb.node->label) : NodeKind::Unknown;
        const std::string accent = hexOfKind(themeColor(kind));
        svg << "<g" << dim << ">\n";
        svg << "<rect x=\"" << f(nb.box.x) << "\" y=\"" << f(nb.box.y) << "\" width=\""
            << f(nb.box.w) << "\" height=\"" << f(nb.box.h) << "\" rx=\"" << f(kNodeRadius)
            << "\" style=\"fill:" << cssToken("sch-node-bg", ui_tokens::kCanvasNodeBg)
            << ";stroke:" << accent
            << ";stroke-width:" << (highlighted.count(nb.node->node_id) ? "2.5" : "1.5")
            << "\"/>\n";
        // Title bar rule + abbreviated title.
        svg << "<line x1=\"" << f(nb.box.x) << "\" y1=\"" << f(nb.box.y + kTitleH) << "\" x2=\""
            << f(nb.box.x + nb.box.w) << "\" y2=\"" << f(nb.box.y + kTitleH)
            << "\" style=\"stroke:" << cssToken("sch-title-bar", ui_tokens::kCanvasTitleBar)
            << ";stroke-width:1\"/>\n";
        svg << "<text x=\"" << f(nb.box.x + 8.0f) << "\" y=\"" << f(nb.box.y + 13.0f)
            << "\" font-size=\"11\" font-weight=\"bold\" fill=\"" << accent << "\">"
            << xmlEscape(style.abbreviated_label ? style.abbreviated_label(nb.node->label)
                                                 : nb.node->label)
            << "</text>\n";
        if (!nb.node->part_number.empty())
            svg << "<text x=\"" << f(nb.box.x + nb.box.w / 2.0f) << "\" y=\""
                << f(nb.box.y + kNodeH - 8.0f)
                << "\" font-size=\"9\" text-anchor=\"middle\" style=\"fill:"
                << cssToken("sch-pin", ui_tokens::kCanvasPin) << "\">"

                << xmlEscape(nb.node->part_number) << "</text>\n";

        // Pins: dot at the body edge, label inside.
        auto drawPin = [&](bool output, size_t i) {
            const Box &pb = output ? nb.out_pins[i] : nb.in_pins[i];
            const float cx = pb.x + kPinDotR;
            const float cy = pb.y + kPinDotR;
            const std::string pin_fill = output
                                             ? cssToken("sch-pin-hot", ui_tokens::kCanvasPinHovered)
                                             : cssToken("sch-pin", ui_tokens::kCanvasPin);
            svg << "<circle cx=\"" << f(cx) << "\" cy=\"" << f(cy) << "\" r=\"" << f(kPinDotR)
                << "\" style=\"fill:" << pin_fill << "\"/>\n";
            const std::vector<std::string> &labels =
                output ? nb.node->output_labels : nb.node->input_labels;
            std::string text =
                i < labels.size() && !labels[i].empty() ? labels[i] : defaultPinLabel(output);
            const int probe_slot = output ? graph.probeSlotForPin(nb.node->output_pin_ids[i]) : -1;
            if (probe_slot >= 0)
                text += " P" + std::to_string(probe_slot + 1);
            const float tx = output ? cx - 6.0f : cx + 6.0f;
            svg << "<text x=\"" << f(tx) << "\" y=\"" << f(cy + 3.5f)
                << "\" font-size=\"9\" text-anchor=\"" << (output ? "end" : "start") << "\" fill=\""
                << cssToken("sch-pin", ui_tokens::kCanvasPin) << "\">" << xmlEscape(text)
                << "</text>\n";
        };
        for (size_t i = 0; i < nb.in_pins.size(); ++i)
            drawPin(false, i);
        for (size_t i = 0; i < nb.out_pins.size(); ++i)
            drawPin(true, i);
        svg << "</g>\n";
    }

    svg << "</svg>\n";
    return svg.str();
}

Highlight nodesForStageLabels(const NodeGraphEngine &graph,
                              const std::vector<std::string> &stage_labels) {
    Highlight ids;
    std::set<std::string> wanted(stage_labels.begin(), stage_labels.end());
    for (const auto &node : graph.nodes())
        if (wanted.count(node.label))
            ids.push_back(node.node_id);
    return ids;
}

} // namespace schematic_export
