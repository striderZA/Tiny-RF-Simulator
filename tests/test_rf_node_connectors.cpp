#include "imgui.h"
#include "imnodes.h"
#include "node_graph_engine.h"
#include "node_graph_widget.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <utility>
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

// One widget frame with the mouse at `mouse` and the left button held when `down`. Returns the pin
// ImNodes reports hovered after the editor closes (the frame resolves hover at EndNodeEditor), or
// -1 when no pin is hovered.
int framePointer(NodeGraphWidget &widget, ImVec2 mouse, bool down) {
    ImGui::GetIO().MousePos = mouse;
    ImGui::GetIO().MouseDown[0] = down;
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

int hoveredPinAt(NodeGraphWidget &widget, ImVec2 mouse) {
    return framePointer(widget, mouse, false);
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

// Clockwise quarter turns in screen space (y down), written independently of the widget's helper.
std::pair<float, float> quarterTurn(float x, float y, int quarters) {
    switch (quarters) {
    case 1:
        return {-y, x};
    case 2:
        return {-x, -y};
    case 3:
        return {y, -x};
    default:
        return {x, y};
    }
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

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Rotated footprints move each pin to its side and hit-test there",
                 "[node_graph][rf_node][connectors][rotation]") {
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        NodeGraphEngine engine;
        const int amp = engine.addNode("Amplifier", nullptr, 1, 1);
        REQUIRE(engine.setNodeFootprintRotation(amp, q));
        const int in_pin = engine.nodes().front().input_pin_ids.front();
        const int out_pin = engine.nodes().front().output_pin_ids.front();

        NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
        ImNodes::EditorContextSet(widget.context());
        ImNodes::SetNodeEditorSpacePos(amp, ImVec2(250.0f, 110.0f));
        hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));

        const auto anchors = widget.observedConnectors();
        REQUIRE(anchors.size() == 2);
        for (const int pin : {in_pin, out_pin}) {
            const auto a = anchorFor(anchors, pin);
            CAPTURE(pin, a.input);
            // Canonical: input on the left edge, output on the right, 8 px outside the 96 px body.
            const auto [dx, dy] = quarterTurn(a.input ? -56.0f : 56.0f, 0.0f, q);
            CHECK(near(a.point.x, a.body_center.x + dx));
            CHECK(near(a.point.y, a.body_center.y + dy));
            // The pin hit-tests at its point, and not 30 px outward from it.
            const float len = std::hypot(dx, dy);
            CHECK(hoveredPinAt(widget, a.point) == pin);
            CHECK(hoveredPinAt(widget, ImVec2(a.point.x + dx / len * kFarOffset,
                                              a.point.y + dy / len * kFarOffset)) == -1);
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Existing links and new drags follow rotated ports",
                 "[node_graph][rf_node][connectors][rotation]") {
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        NodeGraphEngine engine;
        const int src = engine.addNode("Amplifier", nullptr, 1, 1);
        const int dst = engine.addNode("Amplifier", nullptr, 1, 1);
        const int out_pin = engine.nodes()[0].output_pin_ids.front();
        const int in_pin = engine.nodes()[1].input_pin_ids.front();
        const int link = engine.addLink(out_pin, in_pin);
        REQUIRE(engine.setNodeFootprintRotation(src, q));
        REQUIRE(engine.setNodeFootprintRotation(dst, q));

        std::vector<std::pair<int, int>> created;
        NodeGraphWidgetActions actions;
        actions.connectLink = [&created](int a, int b) {
            created.emplace_back(a, b);
            return LinkCreationResult{};
        };
        NodeGraphWidget widget(engine, actions);
        ImNodes::EditorContextSet(widget.context());
        ImNodes::SetNodeEditorSpacePos(src, ImVec2(100.0f, 150.0f));
        ImNodes::SetNodeEditorSpacePos(dst, ImVec2(400.0f, 150.0f));
        hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));
        REQUIRE(engine.links().size() == 1);
        CHECK(engine.links().front().start_pin_id == out_pin);
        CHECK(engine.links().front().end_pin_id == in_pin);

        const auto anchors = widget.observedConnectors();
        const ImVec2 from = anchorFor(anchors, out_pin).point;
        const ImVec2 to = anchorFor(anchors, in_pin).point;
        engine.removeLink(link);
        CHECK(framePointer(widget, from, true) == out_pin);
        CHECK(framePointer(widget, to, true) == in_pin);
        framePointer(widget, to, false);
        REQUIRE(created.size() == 1);
        const auto [first, second] = created.front();
        CHECK(((first == out_pin && second == in_pin) || (first == in_pin && second == out_pin)));
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Multiport connectors retain their identities in all orientations",
                 "[node_graph][rf_node][connectors][rotation]") {
    NodeGraphEngine engine;
    const int node = engine.addNode("Switch", nullptr, 2, 4);
    const auto inputs = engine.nodes().front().input_pin_ids;
    const auto outputs = engine.nodes().front().output_pin_ids;
    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(node, ImVec2(250.0f, 110.0f));
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        REQUIRE(engine.setNodeFootprintRotation(node, q));
        hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));
        const auto anchors = widget.observedConnectors();
        for (const auto &pins : {inputs, outputs}) {
            const bool input = pins == inputs;
            for (size_t i = 0; i < pins.size(); ++i) {
                const auto a = anchorFor(anchors, pins[i]);
                const float y =
                    (static_cast<float>(i) + 0.5f) * 64.0f / static_cast<float>(pins.size()) -
                    32.0f;
                const auto [x_rot, y_rot] = quarterTurn(input ? -56.0f : 56.0f, y, q);
                CHECK(a.input == input);
                CHECK(near(a.point.x, a.body_center.x + x_rot));
                CHECK(near(a.point.y, a.body_center.y + y_rot));
                CHECK(hoveredPinAt(widget, a.point) == pins[i]);
            }
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Ctrl-click probes the selected rotated output at every orientation",
                 "[node_graph][rf_node][connectors][rotation]") {
    NodeGraphEngine engine;
    const int node = engine.addNode("Splitter", nullptr, 1, 2);
    const int output = engine.nodes().front().output_pin_ids[1];
    NodeGraphWidgetActions actions;
    actions.addProbePin = [&engine](int pin) { return engine.addProbePin(pin); };
    NodeGraphWidget widget(engine, actions);
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(node, ImVec2(250.0f, 110.0f));
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        REQUIRE(engine.setNodeFootprintRotation(node, q));
        hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));
        const auto anchor = anchorFor(widget.observedConnectors(), output);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
        framePointer(widget, anchor.point, true);
        framePointer(widget, anchor.point, false);
        CHECK(engine.probePins() == std::vector<int>{output});
        engine.clearProbes();
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
        hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));
    }
}
