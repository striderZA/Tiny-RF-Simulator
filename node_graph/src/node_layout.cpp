#include "node_layout.h"
#include <algorithm>
#include <cstddef>
#include <limits>
#include <numeric>
#include <set>
#include <unordered_map>

namespace {

// One coordinate of the layout: x for the horizontal axis, y for the vertical axis.
struct Axis {
    bool horizontal;

    float lead(const LayoutItem &item) const {
        return horizontal ? item.position.x : item.position.y;
    }
    float extent(const LayoutItem &item) const { return horizontal ? item.size.x : item.size.y; }
    void setLead(LayoutMove &move, float value) const {
        (horizontal ? move.position.x : move.position.y) = value;
    }
};

std::vector<LayoutMove> unchangedMoves(const std::vector<LayoutItem> &items) {
    std::vector<LayoutMove> moves;
    moves.reserve(items.size());
    for (const LayoutItem &item : items)
        moves.push_back({item.node_id, item.position});
    return moves;
}

} // namespace

std::vector<LayoutMove> autoLayoutNodes(const std::vector<LayoutItem> &items,
                                        const std::vector<LayoutEdge> &edges, LayoutPoint origin,
                                        float column_gap, float row_gap) {
    std::vector<LayoutMove> moves = unchangedMoves(items);
    if (items.empty())
        return moves;

    const std::size_t count = items.size();
    std::unordered_map<int, std::size_t> index_of;
    index_of.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        index_of.emplace(items[i].node_id, i);

    std::vector<std::vector<std::size_t>> outgoing(count);
    std::vector<int> indegree(count, 0);
    for (const LayoutEdge &edge : edges) {
        if (edge.from == edge.to)
            continue;
        const auto from = index_of.find(edge.from);
        const auto to = index_of.find(edge.to);
        if (from == index_of.end() || to == index_of.end())
            continue;
        outgoing[from->second].push_back(to->second);
        ++indegree[to->second];
    }

    // Kahn's algorithm with a node-id ordered ready set, so the layering never depends on the
    // caller's item order. Cycles leave their members (and anything only reachable through them)
    // unordered; those items keep column 0, like the schematic exporter's fallback.
    std::set<int> ready;
    for (std::size_t i = 0; i < count; ++i) {
        if (indegree[i] == 0)
            ready.insert(items[i].node_id);
    }
    std::vector<std::size_t> order;
    order.reserve(count);
    std::vector<char> in_order(count, 0);
    while (!ready.empty()) {
        const int node_id = *ready.begin();
        ready.erase(ready.begin());
        const std::size_t i = index_of.at(node_id);
        order.push_back(i);
        in_order[i] = 1;
        for (std::size_t to : outgoing[i]) {
            if (--indegree[to] == 0)
                ready.insert(items[to].node_id);
        }
    }

    std::vector<int> depth(count, 0);
    for (std::size_t i : order) {
        for (std::size_t to : outgoing[i]) {
            if (in_order[to])
                depth[to] = std::max(depth[to], depth[i] + 1);
        }
    }

    int max_depth = 0;
    for (int d : depth)
        max_depth = std::max(max_depth, d);
    std::vector<std::vector<std::size_t>> columns(static_cast<std::size_t>(max_depth) + 1);
    for (std::size_t i = 0; i < count; ++i)
        columns[static_cast<std::size_t>(depth[i])].push_back(i);
    for (std::vector<std::size_t> &column : columns) {
        // Keep the user's rough vertical order inside a layer; node id breaks ties so the result
        // is deterministic.
        std::sort(column.begin(), column.end(), [&](std::size_t a, std::size_t b) {
            if (items[a].position.y != items[b].position.y)
                return items[a].position.y < items[b].position.y;
            return items[a].node_id < items[b].node_id;
        });
    }

    float cursor_x = origin.x;
    for (const std::vector<std::size_t> &column : columns) {
        if (column.empty())
            continue;
        float column_width = 0.0f;
        for (std::size_t i : column)
            column_width = std::max(column_width, std::max(0.0f, items[i].size.x));
        float cursor_y = origin.y;
        for (std::size_t i : column) {
            moves[i].position = LayoutPoint{cursor_x, cursor_y};
            cursor_y += std::max(0.0f, items[i].size.y) + row_gap;
        }
        cursor_x += column_width + column_gap;
    }
    return moves;
}

std::vector<LayoutMove> alignNodes(const std::vector<LayoutItem> &items, AlignMode mode) {
    std::vector<LayoutMove> moves = unchangedMoves(items);
    if (items.size() < 2)
        return moves;

    const bool horizontal = mode == AlignMode::Left || mode == AlignMode::Right ||
                            mode == AlignMode::CentreHorizontally;
    const Axis axis{horizontal};

    float low = std::numeric_limits<float>::infinity();
    float high = -std::numeric_limits<float>::infinity();
    for (const LayoutItem &item : items) {
        low = std::min(low, axis.lead(item));
        high = std::max(high, axis.lead(item) + axis.extent(item));
    }

    for (std::size_t i = 0; i < items.size(); ++i) {
        const float extent = axis.extent(items[i]);
        float target = low;
        switch (mode) {
        case AlignMode::Left:
        case AlignMode::Top:
            target = low;
            break;
        case AlignMode::Right:
        case AlignMode::Bottom:
            target = high - extent;
            break;
        case AlignMode::CentreHorizontally:
        case AlignMode::CentreVertically:
            target = (low + high) * 0.5f - extent * 0.5f;
            break;
        }
        axis.setLead(moves[i], target);
    }
    return moves;
}

std::vector<LayoutMove> distributeNodes(const std::vector<LayoutItem> &items,
                                        DistributeAxis axis_id) {
    std::vector<LayoutMove> moves = unchangedMoves(items);
    if (items.size() < 3)
        return moves;

    const Axis axis{axis_id == DistributeAxis::Horizontal};

    // Visit items in order of leading edge; equal edges fall back to node id so the result does
    // not depend on the caller's order.
    std::vector<std::size_t> order(items.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const float la = axis.lead(items[a]);
        const float lb = axis.lead(items[b]);
        if (la != lb)
            return la < lb;
        return items[a].node_id < items[b].node_id;
    });

    const LayoutItem &first = items[order.front()];
    const LayoutItem &last = items[order.back()];
    float interior_extent = 0.0f;
    for (std::size_t k = 1; k + 1 < order.size(); ++k)
        interior_extent += axis.extent(items[order[k]]);

    // Free space between the first node's trailing edge and the last node's leading edge, shared
    // equally by the (n - 1) gaps.
    const float free_space =
        axis.lead(last) - (axis.lead(first) + axis.extent(first)) - interior_extent;
    const float gap = free_space / static_cast<float>(items.size() - 1);

    float cursor = axis.lead(first) + axis.extent(first) + gap;
    for (std::size_t k = 1; k + 1 < order.size(); ++k) {
        const std::size_t i = order[k];
        axis.setLead(moves[i], cursor);
        cursor += axis.extent(items[i]) + gap;
    }
    return moves;
}
