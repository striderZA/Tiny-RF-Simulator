// Overlay drawing (TRS-68): the drawn result of an OverlayGraph on a draw
// list. Pure drawing over the classified model; see git_overlay_view.h.
#include "git_overlay_view.h"

#include "ui_tokens.h"

#include "imgui.h"

namespace simulator::git_overlay {
namespace {

// Live canvas node body size (node_graph_widget.cpp BODY_W / BODY_H).
constexpr float kBodyW = 96.0f;
constexpr float kBodyH = 64.0f;
constexpr float kBodyRounding = 4.0f;

ImVec2 at(const ImVec2 &origin, float x, float y) { return ImVec2(origin.x + x, origin.y + y); }

void drawGhostBox(ImDrawList *dl, const ImVec2 &origin, float x, float y, ImU32 fill, ImU32 outline,
                  const char *title) {
    const ImVec2 min = at(origin, x, y);
    const ImVec2 max = at(origin, x + kBodyW, y + kBodyH);
    dl->AddRectFilled(min, max, fill, kBodyRounding);
    dl->AddRect(min, max, outline, kBodyRounding, 0, 1.5f);
    dl->AddText(min, kOverlayGhostText, title);
}

} // namespace

void drawOverlayDiff(ImDrawList *draw_list, const OverlayGraph &graph, const ImVec2 &origin) {
    if (draw_list == nullptr)
        return;

    // Summary line at the canvas top-left.
    if (!graph.summary.empty())
        draw_list->AddText(origin, ImGui::GetColorU32(ImGuiCol_Text), graph.summary.c_str());

    for (const OverlayNodeState &node : graph.nodes) {
        switch (node.kind) {
        case OverlayKind::RemovedOld:
            if (!node.has_pos)
                break;
            drawGhostBox(draw_list, origin, node.old_x, node.old_y, kOverlayRemovedFill,
                         kOverlayRemovedOutline, node.old_label.c_str());
            break;
        case OverlayKind::MovedLive:
            if (!node.has_pos)
                break;
            // Faint ghost at the old position; the live node keeps its own
            // chrome, plus the amber moved cue drawn here as a halo.
            drawGhostBox(draw_list, origin, node.old_x, node.old_y, kOverlayMovedGhost,
                         kOverlayMovedGhost, node.old_label.c_str());
            draw_list->AddRect(at(origin, node.new_x - 3.0f, node.new_y - 3.0f),
                               at(origin, node.new_x + kBodyW + 3.0f, node.new_y + kBodyH + 3.0f),
                               kOverlayMovedCue, kBodyRounding + 3.0f, 0, 2.0f);
            break;
        case OverlayKind::ChangedLive:
            draw_list->AddRect(at(origin, node.new_x - 3.0f, node.new_y - 3.0f),
                               at(origin, node.new_x + kBodyW + 3.0f, node.new_y + kBodyH + 3.0f),
                               kOverlayChangedCue, kBodyRounding + 3.0f, 0, 2.0f);
            break;
        case OverlayKind::AddedLive:
            draw_list->AddRect(at(origin, node.new_x, node.new_y),
                               at(origin, node.new_x + kBodyW, node.new_y + kBodyH),
                               kOverlayAddedCue, kBodyRounding, 0, 2.0f);
            break;
        }
    }

    // Removed links as red polylines between their resolved endpoints.
    for (const OverlayLinkState &link : graph.removed_links) {
        const auto from = graph.link_endpoints.find(link.old_from);
        const auto to = graph.link_endpoints.find(link.old_to);
        if (from == graph.link_endpoints.end() || to == graph.link_endpoints.end())
            continue;
        draw_list->AddLine(
            at(origin, from->second.first + kBodyW, from->second.second + kBodyH * 0.5f),
            at(origin, to->second.first, to->second.second + kBodyH * 0.5f), kOverlayRemovedLink,
            1.5f);
    }
}

void drawOldGraphPane(ImDrawList *draw_list, const OverlayGraph &graph, const ImVec2 &origin) {
    if (draw_list == nullptr)
        return;

    if (!graph.summary.empty())
        draw_list->AddText(origin, ImGui::GetColorU32(ImGuiCol_Text), graph.summary.c_str());

    for (const OverlayNodeState &node : graph.nodes) {
        if (!node.has_pos)
            continue;
        drawGhostBox(draw_list, origin, node.old_x, node.old_y,
                     ui_tokens::imU32FromRgb(ui_tokens::kCanvasNodeBg, 255),
                     ui_tokens::imU32FromRgb(ui_tokens::kCanvasNodeOutline, 255),
                     node.old_label.c_str());
    }

    for (const OverlayOldLink &link : graph.old_links) {
        const auto from = graph.link_endpoints.find(link.old_from);
        const auto to = graph.link_endpoints.find(link.old_to);
        if (from == graph.link_endpoints.end() || to == graph.link_endpoints.end())
            continue;
        draw_list->AddLine(
            at(origin, from->second.first + kBodyW, from->second.second + kBodyH * 0.5f),
            at(origin, to->second.first, to->second.second + kBodyH * 0.5f),
            ui_tokens::imU32FromRgb(ui_tokens::kCanvasLink, 255), 1.0f);
    }
}

} // namespace simulator::git_overlay
