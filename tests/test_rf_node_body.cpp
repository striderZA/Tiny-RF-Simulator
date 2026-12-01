#include "imgui.h"
#include "imnodes.h"
#include "node_graph_widget.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

// Hand-drawn RF node chrome (node_graph/AGENTS.md, Local Contracts): the body is a filled box
// inside the 96x64 node body, the frame is stroke-only over a transparent base, and the selection
// cue is amber on the outline and title rule, drawn only while the node is selected.
namespace {

constexpr float kBodyW = 96.0f;
constexpr float kBodyH = 64.0f;
constexpr float kSlack = 4.0f; // halo and anti-aliasing fringe, in px
constexpr ImU32 kAccent = IM_COL32(40, 180, 120, 255);

struct ImGuiFixture_test_rf_node_body {
    ImGuiFixture_test_rf_node_body() {
        ImGui::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int w = 0, h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~ImGuiFixture_test_rf_node_body() { ImGui::DestroyContext(); }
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

bool hasColour(const std::vector<ImDrawVert> &verts, ImU32 col) {
    return std::any_of(verts.begin(), verts.end(),
                       [col](const ImDrawVert &v) { return v.col == col; });
}

bool insideRect(ImVec2 p, ImVec2 min, ImVec2 max, float slack) {
    return p.x >= min.x - slack && p.x <= max.x + slack && p.y >= min.y - slack &&
           p.y <= max.y + slack;
}

// True when an amber vertex lies on the vertical edge at `edge_x` and off the title rule's row. The
// outline's straight edges are built from corner end points (not mid-height vertices), and the
// rule's end points sit on the same edges at `rule_y`, so the row test separates outline from rule.
bool cueOnVerticalEdge(const std::vector<ImDrawVert> &verts, ImVec2 min, ImVec2 max, float edge_x,
                       float rule_y) {
    return std::any_of(verts.begin(), verts.end(), [&](const ImDrawVert &v) {
        return v.col == NodeGraphWidget::kRfSelectionCue && std::abs(v.pos.x - edge_x) <= kSlack &&
               v.pos.y >= min.y && v.pos.y <= max.y && std::abs(v.pos.y - rule_y) > kSlack;
    });
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_body,
                 "RF body fills the 96x64 body box with the body colour", "[node_graph][rf_node]") {
    const auto verts = drawnVertices([](ImDrawList *dl) {
        NodeGraphWidget::drawRfNodeBody(dl, ImVec2(0.0f, 0.0f), ImVec2(kBodyW, kBodyH), kAccent,
                                        false);
    });
    REQUIRE(hasColour(verts, NodeGraphWidget::kRfBodyFill));
    REQUIRE(!hasColour(verts, NodeGraphWidget::kRfBodyFillHovered));
    for (const ImDrawVert &v : verts) {
        if (v.col != NodeGraphWidget::kRfBodyFill)
            continue;
        INFO("fill vertex " << v.pos.x << ", " << v.pos.y);
        CHECK(insideRect(v.pos, ImVec2(0.0f, 0.0f), ImVec2(kBodyW, kBodyH), 1.0f));
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_body, "Hovering the body brightens its fill",
                 "[node_graph][rf_node]") {
    const auto idle = drawnVertices([](ImDrawList *dl) {
        NodeGraphWidget::drawRfNodeBody(dl, ImVec2(0.0f, 0.0f), ImVec2(kBodyW, kBodyH), kAccent,
                                        false);
    });
    const auto hovered = drawnVertices([](ImDrawList *dl) {
        NodeGraphWidget::drawRfNodeBody(dl, ImVec2(0.0f, 0.0f), ImVec2(kBodyW, kBodyH), kAccent,
                                        true);
    });
    CHECK(hasColour(hovered, NodeGraphWidget::kRfBodyFillHovered));
    CHECK(!hasColour(hovered, NodeGraphWidget::kRfBodyFill));
    CHECK(hasColour(idle, NodeGraphWidget::kRfBodyFill));
    CHECK(!hasColour(idle, NodeGraphWidget::kRfBodyFillHovered));
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_body,
                 "Selection cue is drawn only while the node is selected",
                 "[node_graph][rf_node]") {
    const ImVec2 node_min(0.0f, 0.0f);
    const ImVec2 node_max(112.0f, 80.0f);
    const auto unselected = drawnVertices([&](ImDrawList *dl) {
        NodeGraphWidget::drawRfNodeFrame(dl, node_min, node_max, 12.0f, kAccent, false, false);
    });
    const auto selected = drawnVertices([&](ImDrawList *dl) {
        NodeGraphWidget::drawRfNodeFrame(dl, node_min, node_max, 12.0f, kAccent, false, true);
    });
    CHECK(!hasColour(unselected, NodeGraphWidget::kRfSelectionCue));
    REQUIRE(hasColour(selected, NodeGraphWidget::kRfSelectionCue));
    for (const ImDrawVert &v : selected) {
        if (v.col != NodeGraphWidget::kRfSelectionCue)
            continue;
        INFO("cue vertex " << v.pos.x << ", " << v.pos.y);
        CHECK(insideRect(v.pos, node_min, node_max, kSlack));
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_body,
                 "Selected outline is amber along both node edges, not only the rule",
                 "[node_graph][rf_node]") {
    const ImVec2 node_min(0.0f, 0.0f);
    const ImVec2 node_max(112.0f, 80.0f);
    const auto unselected = drawnVertices([&](ImDrawList *dl) {
        NodeGraphWidget::drawRfNodeFrame(dl, node_min, node_max, 12.0f, kAccent, false, false);
    });
    const auto selected = drawnVertices([&](ImDrawList *dl) {
        NodeGraphWidget::drawRfNodeFrame(dl, node_min, node_max, 12.0f, kAccent, false, true);
    });
    const float rule_y = 12.0f;
    CHECK(!cueOnVerticalEdge(unselected, node_min, node_max, node_min.x, rule_y));
    CHECK(!cueOnVerticalEdge(unselected, node_min, node_max, node_max.x, rule_y));
    CHECK(cueOnVerticalEdge(selected, node_min, node_max, node_min.x, rule_y));
    CHECK(cueOnVerticalEdge(selected, node_min, node_max, node_max.x, rule_y));
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_body,
                 "Frame has a transparent base: only the outline and title rule",
                 "[node_graph][rf_node]") {
    const ImVec2 node_min(0.0f, 0.0f);
    const ImVec2 node_max(112.0f, 80.0f);
    const float rule_y = 12.0f;
    const auto verts = drawnVertices([&](ImDrawList *dl) {
        NodeGraphWidget::drawRfNodeFrame(dl, node_min, node_max, rule_y, kAccent, false, false);
    });
    REQUIRE(!verts.empty());
    for (const ImDrawVert &v : verts) {
        INFO("frame vertex " << v.pos.x << ", " << v.pos.y);
        const bool on_outline =
            std::abs(v.pos.x - node_min.x) <= kSlack || std::abs(v.pos.x - node_max.x) <= kSlack ||
            std::abs(v.pos.y - node_min.y) <= kSlack || std::abs(v.pos.y - node_max.y) <= kSlack;
        const bool on_rule = std::abs(v.pos.y - rule_y) <= 1.5f;
        CHECK((on_outline || on_rule));
    }
}

TEST_CASE("Every ImNodes node colour is pushed transparent before BeginNode",
          "[node_graph][rf_node]") {
    // The seven colours ImNodes copies at BeginNode for a node's box, title bar and outline.
    const ImNodesCol expected[] = {
        ImNodesCol_NodeBackground,
        ImNodesCol_NodeBackgroundHovered,
        ImNodesCol_NodeBackgroundSelected,
        ImNodesCol_NodeOutline,
        ImNodesCol_TitleBar,
        ImNodesCol_TitleBarHovered,
        ImNodesCol_TitleBarSelected,
    };
    REQUIRE(std::size(NodeGraphWidget::kRfNodeChromeCols) == std::size(expected));
    for (ImNodesCol col : expected) {
        INFO("ImNodes colour " << static_cast<int>(col));
        CHECK(std::find(std::begin(NodeGraphWidget::kRfNodeChromeCols),
                        std::end(NodeGraphWidget::kRfNodeChromeCols),
                        col) != std::end(NodeGraphWidget::kRfNodeChromeCols));
    }
    CHECK((NodeGraphWidget::kRfNodeChromeBase & IM_COL32_A_MASK) == 0);
}
