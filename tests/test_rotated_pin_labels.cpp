#include "imgui.h"
#include "imnodes.h"
#include "node_graph_engine.h"
#include "node_graph_widget.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

// Headless pin-label layout (node_graph/AGENTS.md, Connector layout). An SP4T's four throw labels
// share one side of the 96x64 body, a 16 px pitch. The test reads the label rectangles and font
// sizes the widget actually drew (ConnectorAnchor::label_min/label_max/font_size), not a rebuilt
// estimate, at 0/90/180/270 with the 13 px base font and with a 24 px one.
namespace {

constexpr float kBodyW = 96.0f;
constexpr float kBodyH = 64.0f;
constexpr float kSymbolHalfW = 24.0f; // canonical symbol box, 48x32
constexpr float kSymbolHalfH = 16.0f;
constexpr float kLabelGap = 2.0f; // minimum clearance between labels on one side
constexpr float kStripW = 22.0f;  // vertical-side connector strip, 24 px less the 2 px inset
constexpr float kPitch = kBodyH / 4.0f;
constexpr float kDefaultFontSize = 13.0f;
constexpr float kLargeFontSize = 24.0f;
constexpr float kEpsilon = 0.01f;

struct Rect {
    float x0, y0, x1, y1;
};

bool overlaps(const Rect &a, const Rect &b) {
    return a.x0 < b.x1 - kEpsilon && b.x0 < a.x1 - kEpsilon && a.y0 < b.y1 - kEpsilon &&
           b.y0 < a.y1 - kEpsilon;
}

bool contains(const Rect &outer, const Rect &inner) {
    return inner.x0 >= outer.x0 - kEpsilon && inner.x1 <= outer.x1 + kEpsilon &&
           inner.y0 >= outer.y0 - kEpsilon && inner.y1 <= outer.y1 + kEpsilon;
}

Rect rectOf(const NodeGraphWidget::ConnectorAnchor &a) {
    return {a.label_min.x, a.label_min.y, a.label_max.x, a.label_max.y};
}

struct ImGuiFixture_test_rotated_pin_labels {
    ImGuiFixture_test_rotated_pin_labels() {
        ImGui::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        // No renderer backend: build the font atlas by hand, as the other widget tests do.
        unsigned char *pixels = nullptr;
        int w = 0, h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~ImGuiFixture_test_rotated_pin_labels() {
        ImGui::GetIO().FontGlobalScale = 1.0f;
        ImNodes::DestroyContext();
        ImGui::DestroyContext();
    }
};

// One widget frame. The widget lays the node out and records its connectors during draw().
void layoutFrame(NodeGraphWidget &widget) {
    ImGui::GetIO().MousePos = ImVec2(-1000.0f, -1000.0f);
    ImGui::GetIO().MouseDown[0] = false;
    // The headless fixture has no renderer to upload atlas changes between frames.
    unsigned char *pixels = nullptr;
    int w = 0, h = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(900.0f, 600.0f));
    bool open = true;
    widget.draw("Label probe", &open);
    ImGui::EndFrame();
}

// The SP4T's connectors at footprint rotation `quarters` with the base font scaled by
// `font_scale`: COM on the input side, T1..T4 on the output side.
std::vector<NodeGraphWidget::ConnectorAnchor> switchAnchors(int quarters, float font_scale) {
    ImGui::GetIO().FontGlobalScale = font_scale;
    NodeGraphEngine engine;
    const int sw = engine.addNode("SP4T Switch", nullptr, 1, 4);
    engine.setNodePinLabels(sw, {"COM"}, {"T1", "T2", "T3", "T4"});
    engine.setNodeFootprintRotation(sw, quarters);
    engine.setNodeRotation(sw, quarters);

    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(sw, ImVec2(250.0f, 110.0f));
    layoutFrame(widget);
    return widget.observedConnectors();
}

// Checks the drawn labels of one SP4T at `quarters` for a base font of `base_font` px: each label
// inside the body and clear of the symbol box, drawn no larger than `max_font`, its box equal to
// its text's advance at the drawn size, within its side's cap, and no two labels overlapping. A
// trimmed label ends with "..."; an untrimmed one is its throw name.
void checkLabels(int quarters, float base_font, float max_font) {
    CAPTURE(quarters, base_font);
    const bool rotated = quarters % 2 == 1;
    const auto anchors = switchAnchors(quarters, base_font / kDefaultFontSize);
    REQUIRE(anchors.size() == 5);

    const ImVec2 centre = anchors.front().body_center;
    const float bw = rotated ? kBodyH : kBodyW;
    const float bh = rotated ? kBodyW : kBodyH;
    const Rect body{centre.x - bw * 0.5f, centre.y - bh * 0.5f, centre.x + bw * 0.5f,
                    centre.y + bh * 0.5f};
    const float sw = rotated ? kSymbolHalfH : kSymbolHalfW;
    const float sh = rotated ? kSymbolHalfW : kSymbolHalfH;
    const Rect symbol{centre.x - sw, centre.y - sh, centre.x + sw, centre.y + sh};

    std::vector<Rect> rects;
    int throws = 0;
    for (const auto &a : anchors) {
        CAPTURE(a.label, a.font_size);
        const Rect r = rectOf(a);
        rects.push_back(r);
        CHECK(contains(body, r));
        CHECK_FALSE(overlaps(r, symbol));
        CHECK(a.font_size > 0.0f);
        CHECK(a.font_size <= max_font + kEpsilon);
        // The single COM label has room for a larger font at this orientation; this ensures the
        // large-font fixture is not silently exercising the default font again.
        if (base_font == kLargeFontSize && quarters == 1 && a.input)
            CHECK(a.font_size > 19.0f);

        // The drawn box is the text's advance at the size it is drawn.
        const float advance = ImGui::GetFont()
                                  ->CalcTextSizeA(base_font, FLT_MAX, 0.0f, a.label.c_str(),
                                                  a.label.c_str() + a.label.size())
                                  .x *
                              (a.font_size / base_font);
        CHECK(std::abs((r.x1 - r.x0) - advance) <= 0.5f);

        if (a.input)
            continue;
        ++throws;
        const bool vertical_side = std::abs(a.point.x - centre.x) > std::abs(a.point.y - centre.y);
        CHECK(r.x1 - r.x0 <= (vertical_side ? kStripW : kPitch - kLabelGap) + kEpsilon);
        if (vertical_side)
            CHECK(r.y1 - r.y0 <= kPitch - kLabelGap + kEpsilon);
        const bool trimmed = a.label.size() >= 3 && a.label.substr(a.label.size() - 3) == "...";
        if (!trimmed)
            CHECK((a.label == "T1" || a.label == "T2" || a.label == "T3" || a.label == "T4"));
    }
    CHECK(throws == 4);

    for (size_t i = 0; i < rects.size(); ++i) {
        for (size_t j = i + 1; j < rects.size(); ++j) {
            CAPTURE(anchors[i].label, anchors[j].label);
            CHECK_FALSE(overlaps(rects[i], rects[j]));
        }
    }
}

} // namespace

TEST_CASE_METHOD(
    ImGuiFixture_test_rotated_pin_labels,
    "SP4T throw labels at the 13 px font are drawn in full and clear at every rotation",
    "[node_graph][rf_node][connectors][rotation]") {
    for (const int quarters : {0, 1, 2, 3}) {
        CAPTURE(quarters);
        checkLabels(quarters, kDefaultFontSize, kDefaultFontSize);
        for (const auto &a : switchAnchors(quarters, 1.0f)) {
            CAPTURE(a.label, a.font_size);
            if (!a.input) {
                CHECK(a.label.find("...") == std::string::npos);
                CHECK(a.font_size >= kDefaultFontSize - kEpsilon);
            }
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rotated_pin_labels,
                 "SP4T throw labels at a 24 px font shrink or trim and never overflow or collide",
                 "[node_graph][rf_node][connectors][rotation]") {
    for (const int quarters : {0, 1, 2, 3}) {
        CAPTURE(quarters);
        checkLabels(quarters, kLargeFontSize, kLargeFontSize);
    }
}
