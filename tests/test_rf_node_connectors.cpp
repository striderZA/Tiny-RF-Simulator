#include "imgui.h"
#include "imnodes.h"
#include "node_graph_engine.h"
#include "node_graph_widget.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

// Headless connector probe (node_graph/AGENTS.md, Local Contracts). Each connector is a zero-width
// attribute beside the RF body, so a single connector sits on the body axis and ImNodes hit-tests
// it at the point drawNodes computed. Follows the TRS-62 prototype probe: the pin hovered at the
// connector point is that pin, and 30 px outside the node edge no pin is hovered.
namespace {

constexpr float kFarOffset = 30.0f;     // well outside ImNodes' 10 px PinHoverRadius
constexpr float kNodeWidth = 112.0f;    // 96 px body plus 8 px ImNodes padding per side
constexpr float kBodyH = 64.0f;         // RF body height, split into equal connector slots
constexpr float kPointTolerance = 0.5f; // px, sub-pixel layout rounding

struct ImGuiFixture_test_rf_node_connectors {
    ImGuiFixture_test_rf_node_connectors() {
        ImGui::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        // No renderer backend: build the font atlas by hand, as the widget tests do.
        unsigned char *pixels = nullptr;
        int w = 0, h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~ImGuiFixture_test_rf_node_connectors() {
        ImNodes::DestroyContext();
        ImGui::DestroyContext();
    }
};

// One widget frame with the mouse at `mouse`. Returns the pin ImNodes reports hovered after the
// editor closes (the frame resolves hover at EndNodeEditor), or -1 when no pin is hovered.
int hoveredPinAt(NodeGraphWidget &widget, ImVec2 mouse) {
    ImGui::GetIO().MousePos = mouse;
    ImGui::NewFrame();
    // Fixed window so the canvas is large enough to hold both nodes and every connector.
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(900.0f, 600.0f));
    bool open = true;
    widget.draw("Connector probe", &open);
    int hovered = -1;
    if (!ImNodes::IsPinHovered(&hovered))
        hovered = -1;
    ImGui::EndFrame();
    return hovered;
}

bool near(float a, float b, float tolerance = kPointTolerance) {
    return std::abs(a - b) <= tolerance;
}

NodeGraphWidget::ConnectorAnchor
anchorFor(const std::vector<NodeGraphWidget::ConnectorAnchor> &anchors, int pin_id) {
    const auto it = std::find_if(anchors.begin(), anchors.end(),
                                 [pin_id](const auto &a) { return a.pin_id == pin_id; });
    REQUIRE(it != anchors.end());
    return *it;
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Single connectors sit on the body axis and hit-test at their points",
                 "[node_graph][rf_node][connectors]") {
    NodeGraphEngine engine;
    const int amp = engine.addNode("Amplifier", nullptr, 1, 1);
    const int in_pin = engine.nodes().front().input_pin_ids.front();
    const int out_pin = engine.nodes().front().output_pin_ids.front();

    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(amp, ImVec2(250.0f, 110.0f));
    // Frame 1 lays the node out and registers it; the mouse is nowhere near it.
    hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));

    const ImVec2 node_min = ImNodes::GetNodeScreenSpacePos(amp);
    const ImVec2 node_size = ImNodes::GetNodeDimensions(amp);
    CHECK(near(node_size.x, kNodeWidth, 1.0f));

    const auto anchors = widget.observedConnectors();
    REQUIRE(anchors.size() == 2);
    const auto in = anchorFor(anchors, in_pin);
    const auto out = anchorFor(anchors, out_pin);
    REQUIRE(in.input);
    REQUIRE_FALSE(out.input);

    // Computed connector points: input on the node's left edge, output on its right edge, both on
    // the body axis (the body centre height).
    CHECK(near(in.point.x, node_min.x));
    CHECK(near(out.point.x, node_min.x + node_size.x));
    CHECK(near(in.point.y, in.body_center.y));
    CHECK(near(out.point.y, out.body_center.y));

    // Probe each point: the connector's own pin is hovered there, and none is 30 px outside.
    for (const auto &anchor : {in, out}) {
        const float outward = anchor.input ? -kFarOffset : kFarOffset;
        CAPTURE(anchor.pin_id, anchor.point.x, anchor.point.y);
        CHECK(hoveredPinAt(widget, anchor.point) == anchor.pin_id);
        CHECK(hoveredPinAt(widget, ImVec2(anchor.point.x + outward, anchor.point.y)) == -1);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Two connectors on one side split the body height evenly",
                 "[node_graph][rf_node][connectors]") {
    NodeGraphEngine engine;
    const int splitter = engine.addNode("Splitter", nullptr, 1, 2);
    const int mixer = engine.addNode("Mixer", nullptr, 2, 1);
    const std::vector<int> split_outputs = engine.nodes()[0].output_pin_ids;
    const std::vector<int> mix_inputs = engine.nodes()[1].input_pin_ids;

    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(splitter, ImVec2(100.0f, 110.0f));
    ImNodes::SetNodeEditorSpacePos(mixer, ImVec2(400.0f, 110.0f));
    hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));

    const auto anchors = widget.observedConnectors();
    REQUIRE(anchors.size() == 6); // splitter: 1 in, 2 out; mixer: 2 in, 1 out

    // Each side is split into equal slots, so its slot centres are symmetric about the body axis.
    auto checkSide = [&](const std::vector<int> &pins, bool input) {
        REQUIRE(pins.size() >= 2);
        const auto first = anchorFor(anchors, pins.front());
        const float centre = first.body_center.y;
        const float pitch = kBodyH / static_cast<float>(pins.size());
        float sum = 0.0f;
        for (size_t k = 0; k < pins.size(); ++k) {
            const auto a = anchorFor(anchors, pins[k]);
            REQUIRE(a.input == input);
            sum += a.point.y;
            const float offset =
                (static_cast<float>(k) - 0.5f * static_cast<float>(pins.size() - 1));
            CAPTURE(pins[k], a.point.y, centre);
            CHECK(near(a.point.y, centre + offset * pitch));
            CHECK(hoveredPinAt(widget, a.point) == pins[k]);
        }
        CHECK(near(sum / static_cast<float>(pins.size()), centre));
    };
    checkSide(split_outputs, false);
    checkSide(mix_inputs, true);
}

// Connector labels (node_graph/AGENTS.md, Local Contracts). The label is drawn in the strip between
// the body edge and the symbol box, so it is shown in full whenever it fits that strip. The RF
// switches use "COM" in and "T1"/"T2" out, and an unlabelled connector shows "IN"/"OUT".
// kConnectorStripWidth is the 24 px strip less the 2 px inset, as in the widget.
constexpr float kConnectorStripWidth = 22.0f;

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "RF switch pin labels are drawn in full beside the symbol",
                 "[node_graph][rf_node][connectors]") {
    NodeGraphEngine engine;
    const int sw = engine.addNode("SPDT Switch", nullptr, 1, 2);
    engine.setNodePinLabels(sw, {"COM"}, {"T1", "T2"});
    const auto &node = engine.nodes().front();
    const int com = node.input_pin_ids.front();
    const int t1 = node.output_pin_ids[0];
    const int t2 = node.output_pin_ids[1];

    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(sw, ImVec2(250.0f, 110.0f));
    hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));

    const auto anchors = widget.observedConnectors();
    REQUIRE(anchors.size() == 3);
    CHECK(anchorFor(anchors, com).label == "COM");
    CHECK(anchorFor(anchors, t1).label == "T1");
    CHECK(anchorFor(anchors, t2).label == "T2");
    // Each drawn label fits the strip, so it is never elided.
    for (const int pin : {com, t1, t2}) {
        CAPTURE(pin);
        CHECK(ImGui::CalcTextSize(anchorFor(anchors, pin).label.c_str()).x <= kConnectorStripWidth);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Unlabelled connectors show IN and OUT, and long labels are trimmed",
                 "[node_graph][rf_node][connectors]") {
    NodeGraphEngine engine;
    const int amp = engine.addNode("Amplifier", nullptr, 1, 1);
    const int long_node = engine.addNode("Long", nullptr, 1, 1);
    engine.setNodePinLabels(long_node, {"RF INPUT PORT"}, {"RF OUTPUT PORT"});
    const auto nodes = engine.nodes();
    const int in_pin = nodes[0].input_pin_ids.front();
    const int out_pin = nodes[0].output_pin_ids.front();
    const int long_in = nodes[1].input_pin_ids.front();
    const int long_out = nodes[1].output_pin_ids.front();

    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(amp, ImVec2(100.0f, 110.0f));
    ImNodes::SetNodeEditorSpacePos(long_node, ImVec2(400.0f, 110.0f));
    hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));

    const auto anchors = widget.observedConnectors();
    REQUIRE(anchors.size() == 4);
    CHECK(anchorFor(anchors, in_pin).label == "IN");
    CHECK(anchorFor(anchors, out_pin).label == "OUT");
    // A label wider than the strip is trimmed with "..." and still fits it.
    for (const int pin : {long_in, long_out}) {
        CAPTURE(pin);
        const std::string &text = anchorFor(anchors, pin).label;
        CHECK(text.size() >= 3);
        CHECK(text.substr(text.size() - 3) == "...");
        CHECK(ImGui::CalcTextSize(text.c_str()).x <= kConnectorStripWidth);
    }
}
