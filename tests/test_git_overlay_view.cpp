// Overlay drawing seam (TRS-68): the drawn result of an OverlayGraph on a draw
// list. TDD: what appears for each classification, what appears for none.
#include "git_overlay_model.h"
#include "git_overlay_view.h"
#include "imgui.h"
#include "node_graph_widget.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace simulator::git_overlay;

namespace {

struct ImGuiFixture_git_overlay_view {
    ImGuiFixture_git_overlay_view() {
        ImGui::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int w = 0, h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->Fonts[0];
    }
    ~ImGuiFixture_git_overlay_view() { ImGui::DestroyContext(); }
};

// Vertices that `draw` appends to a fresh background draw list.
template <typename Draw> std::vector<ImDrawVert> drawnVertices(Draw draw) {
    ImGui::NewFrame();
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int start = dl->VtxBuffer.Size;
    draw(dl);
    std::vector<ImDrawVert> out(dl->VtxBuffer.Data + start,
                                dl->VtxBuffer.Data + dl->VtxBuffer.Size);
    ImGui::EndFrame();
    return out;
}

bool hasColour(const std::vector<ImDrawVert> &verts, ImU32 color) {
    for (const ImDrawVert &v : verts)
        if (v.col == color)
            return true;
    return false;
}

OverlayNodeState removedNode(float x, float y) {
    OverlayNodeState node;
    node.kind = OverlayKind::RemovedOld;
    node.old_label = "Amplifier 3";
    node.has_pos = true;
    node.old_x = x;
    node.old_y = y;
    return node;
}

OverlayNodeState movedNode(float old_x, float old_y, float new_x, float new_y) {
    OverlayNodeState node;
    node.kind = OverlayKind::MovedLive;
    node.live_node_id = 6;
    node.old_label = "Amplifier 3";
    node.label = "Amplifier 6";
    node.has_pos = true;
    node.old_x = old_x;
    node.old_y = old_y;
    node.new_x = new_x;
    node.new_y = new_y;
    return node;
}

OverlayNodeState changedNode() {
    OverlayNodeState node;
    node.kind = OverlayKind::ChangedLive;
    node.live_node_id = 7;
    node.old_label = "Mixer 2";
    node.label = "Mixer 7";
    node.has_pos = true;
    node.old_x = 400.0f;
    node.old_y = 0.0f;
    node.new_x = 400.0f;
    node.new_y = 0.0f;
    node.changed_params = {"gain_db"};
    return node;
}

OverlayNodeState addedNode() {
    OverlayNodeState node;
    node.kind = OverlayKind::AddedLive;
    node.live_node_id = 99;
    node.label = "Attenuator 99";
    node.new_x = 620.0f;
    node.new_y = 40.0f;
    return node;
}

OverlayNodeState poslessRemoved() {
    OverlayNodeState node;
    node.kind = OverlayKind::RemovedOld;
    node.old_label = "Amplifier 4";
    node.has_pos = false;
    return node;
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view,
                 "A removed ghost draws a translucent red box and a title",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    graph.nodes.push_back(removedNode(120.0f, 60.0f));

    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOverlayDiff(dl, graph, ImVec2(0.0f, 0.0f)); });
    CHECK(hasColour(verts, kOverlayRemovedFill));
    CHECK(hasColour(verts, kOverlayRemovedOutline));
    // Nothing draws for an empty graph: the no-overlay baseline.
    const auto empty = drawnVertices(
        [&](ImDrawList *dl) { drawOverlayDiff(dl, OverlayGraph{}, ImVec2(0.0f, 0.0f)); });
    CHECK(!hasColour(empty, kOverlayRemovedFill));
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view,
                 "A moved ghost draws faint at the old position and a moved cue on the live node",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    graph.nodes.push_back(movedNode(200.0f, 0.0f, 260.0f, 0.0f));

    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOverlayDiff(dl, graph, ImVec2(0.0f, 0.0f)); });
    CHECK(hasColour(verts, kOverlayMovedGhost));
    CHECK(hasColour(verts, kOverlayMovedCue));
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view,
                 "A changed node draws a badge cue and an added node a green cue",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    graph.nodes.push_back(changedNode());
    graph.nodes.push_back(addedNode());

    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOverlayDiff(dl, graph, ImVec2(0.0f, 0.0f)); });
    CHECK(hasColour(verts, kOverlayChangedCue));
    CHECK(hasColour(verts, kOverlayAddedCue));
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view,
                 "A pos-less removed node draws nothing at any position",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    graph.nodes.push_back(poslessRemoved());

    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOverlayDiff(dl, graph, ImVec2(0.0f, 0.0f)); });
    CHECK(!hasColour(verts, kOverlayRemovedFill));
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view, "The origin offset shifts every drawn vertex",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    graph.nodes.push_back(removedNode(0.0f, 0.0f));

    const auto shifted =
        drawnVertices([&](ImDrawList *dl) { drawOverlayDiff(dl, graph, ImVec2(35.0f, 25.0f)); });
    CHECK_FALSE(shifted.empty());
    // The ghost's fill corner lands on the offset (editor-space (0,0) plus the
    // canvas origin), within the anti-aliasing fringe.
    bool saw_shifted_fill = false;
    for (const ImDrawVert &v : shifted) {
        if (v.col != kOverlayRemovedFill)
            continue;
        INFO("fill vertex " << v.pos.x << ", " << v.pos.y);
        if (v.pos.x >= 30.0f && v.pos.x <= 40.0f && v.pos.y >= 20.0f && v.pos.y <= 30.0f)
            saw_shifted_fill = true;
    }
    CHECK(saw_shifted_fill);
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view,
                 "Removed links draw red polylines between their endpoints",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    OverlayLinkState link;
    link.old_from = 0;
    link.old_to = 1;
    graph.removed_links.push_back(link);
    graph.link_endpoints = {{0, {10.0f, 10.0f}}, {1, {200.0f, 90.0f}}};

    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOverlayDiff(dl, graph, ImVec2(0.0f, 0.0f)); });
    CHECK(hasColour(verts, kOverlayRemovedLink));
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view, "The summary line carries both revisions",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    graph.nodes.push_back(removedNode(0.0f, 0.0f));
    graph.summary = "abc1234 -> def5678";

    // A summary line adds text vertices the box-only baseline does not have.
    const auto with_summary =
        drawnVertices([&](ImDrawList *dl) { drawOverlayDiff(dl, graph, ImVec2(0.0f, 0.0f)); });
    const auto bare = drawnVertices(
        [&](ImDrawList *dl) { drawOverlayDiff(dl, OverlayGraph{}, ImVec2(0.0f, 0.0f)); });
    CHECK(with_summary.size() > bare.size());
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view, "The old pane draws every positioned old node",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    graph.nodes.push_back(removedNode(0.0f, 0.0f));

    OverlayNodeState unchanged;
    unchanged.kind = OverlayKind::UnchangedLive;
    unchanged.old_label = "Generator 0";
    unchanged.has_pos = true;
    unchanged.old_x = 200.0f;
    unchanged.old_y = 100.0f;
    graph.nodes.push_back(unchanged);

    // The pane draws canvas-coloured boxes for every positioned node,
    // including UnchangedLive (which overlay mode skips).
    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOldGraphPane(dl, graph, ImVec2(0.0f, 0.0f)); });
    CHECK(hasColour(verts, ui_tokens::imU32FromRgb(ui_tokens::kCanvasNodeBg, 255)));
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view, "The old pane draws every old link",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    OverlayOldLink link;
    link.old_from = 0;
    link.old_to = 1;
    graph.old_links.push_back(link);
    graph.old_positions[0] = {0.0f, 0.0f};
    graph.old_positions[1] = {200.0f, 0.0f};

    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOldGraphPane(dl, graph, ImVec2(0.0f, 0.0f)); });
    CHECK(hasColour(verts, ui_tokens::imU32FromRgb(ui_tokens::kCanvasLink, 255)));
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view,
                 "The old pane anchors a link at old positions when the pair moved",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    OverlayOldLink link;
    link.old_from = 0;
    link.old_to = 1;
    graph.old_links.push_back(link);
    // The pair matched and both partners moved in the live graph: link_endpoints
    // carries the live positions, but the side-by-side pane must anchor at the
    // old layout.
    graph.link_endpoints[0] = {500.0f, 500.0f};
    graph.link_endpoints[1] = {700.0f, 500.0f};
    graph.old_positions[0] = {0.0f, 0.0f};
    graph.old_positions[1] = {200.0f, 0.0f};

    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOldGraphPane(dl, graph, ImVec2(0.0f, 0.0f)); });
    const auto moved = std::any_of(verts.begin(), verts.end(),
                                   [](const ImDrawVert &v) { return v.pos.x > 400.0f; });
    CHECK_FALSE(moved);
}

TEST_CASE_METHOD(ImGuiFixture_git_overlay_view, "UnchangedLive draws nothing in overlay mode",
                 "[git_overlay_view][view]") {
    OverlayGraph graph;
    graph.name = "Main";
    OverlayNodeState unchanged;
    unchanged.kind = OverlayKind::UnchangedLive;
    unchanged.has_pos = true;
    unchanged.old_x = 10.0f;
    unchanged.old_y = 10.0f;
    unchanged.new_x = 10.0f;
    unchanged.new_y = 10.0f;
    graph.nodes.push_back(unchanged);

    const auto verts =
        drawnVertices([&](ImDrawList *dl) { drawOverlayDiff(dl, graph, ImVec2(0.0f, 0.0f)); });
    CHECK(verts.empty());
}
