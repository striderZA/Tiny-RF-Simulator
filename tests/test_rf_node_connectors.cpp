#include "imgui.h"
#include "imnodes.h"
#include "node_graph_engine.h"
#include "node_graph_widget.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cfloat>
#include <cmath>
#include <string>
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

// One widget frame with the mouse at `mouse` and the left button held when `down`. Reports the pin
// and the link ImNodes hovers once the editor closes (hover resolves at EndNodeEditor), -1 when
// none.
struct FrameProbe {
    int pin;
    int link;
};

FrameProbe probeFrame(NodeGraphWidget &widget, ImVec2 mouse, bool down) {
    ImGui::GetIO().MousePos = mouse;
    ImGui::GetIO().MouseDown[0] = down;
    ImGui::NewFrame();
    // Fixed window so the canvas is large enough to hold both nodes and every connector.
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(900.0f, 600.0f));
    bool open = true;
    widget.draw("Connector probe", &open);
    FrameProbe probe{-1, -1};
    if (!ImNodes::IsPinHovered(&probe.pin))
        probe.pin = -1;
    if (!ImNodes::IsLinkHovered(&probe.link))
        probe.link = -1;
    ImGui::EndFrame();
    return probe;
}

int framePointer(NodeGraphWidget &widget, ImVec2 mouse, bool down) {
    return probeFrame(widget, mouse, down).pin;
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

constexpr float kConnectorStripWidth = 22.0f;

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Circulator and directional coupler connectors split their sides evenly",
                 "[node_graph][rf_node][connectors]") {
    NodeGraphEngine engine;
    const int circulator = engine.addNode("Circulator", nullptr, 3, 3);
    const int coupler = engine.addNode("Directional Coupler", nullptr, 4, 4);
    engine.setNodePinLabels(circulator, {"1", "2", "3"}, {"1", "2", "3"});
    engine.setNodePinLabels(coupler, {"1", "2", "3", "4"}, {"1", "2", "3", "4"});
    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(circulator, ImVec2(100.0f, 110.0f));
    ImNodes::SetNodeEditorSpacePos(coupler, ImVec2(400.0f, 110.0f));
    hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));

    const auto anchors = widget.observedConnectors();
    REQUIRE(anchors.size() == 14); // circulator: 3+3; coupler: 4+4
    auto checkNode = [&](const GraphNode &node) {
        for (bool input : {true, false}) {
            const auto &pins = input ? node.input_pin_ids : node.output_pin_ids;
            REQUIRE(pins.size() >= 2);
            const auto first = anchorFor(anchors, pins.front());
            const float centre = first.body_center.y;
            const float pitch = kBodyH / static_cast<float>(pins.size());
            for (size_t k = 0; k < pins.size(); ++k) {
                const auto a = anchorFor(anchors, pins[k]);
                REQUIRE(a.input == input);
                const float offset =
                    (static_cast<float>(k) - 0.5f * static_cast<float>(pins.size() - 1));
                CAPTURE(pins[k], a.point.y, centre);
                CHECK(near(a.point.y, centre + offset * pitch));
                CHECK(hoveredPinAt(widget, a.point) == pins[k]);
                CHECK(a.label == std::to_string(k + 1));
                CHECK(ImGui::CalcTextSize(a.label.c_str()).x <= kConnectorStripWidth);
            }
        }
    };
    checkNode(engine.nodes()[0]);
    checkNode(engine.nodes()[1]);
}

// Connector labels (node_graph/AGENTS.md, Local Contracts). The label is drawn in the strip between
// the body edge and the symbol box, so it is shown in full whenever it fits that strip. The RF
// switches use "COM" in and "T1"/"T2" out, and an unlabelled connector shows "IN"/"OUT".
// kConnectorStripWidth is the 24 px strip less the 2 px inset, as in the widget.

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
        const auto anchor = anchorFor(anchors, pin);
        const std::string &text = anchor.label;
        CHECK(text.size() >= 3);
        CHECK(text.substr(text.size() - 3) == "...");
        CHECK(anchor.label_max.x - anchor.label_min.x <= kConnectorStripWidth);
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

// Routed links (node_graph/AGENTS.md, Connector anchors). A wire wired backwards to a rotated
// switch must leave its body clear, and hover, click, and the drawn geometry must agree on that
// route.
namespace {

const GraphNode &nodeById(const NodeGraphEngine &engine, int node_id) {
    const auto &nodes = engine.nodes();
    const auto it = std::find_if(nodes.begin(), nodes.end(),
                                 [node_id](const GraphNode &n) { return n.node_id == node_id; });
    REQUIRE(it != nodes.end());
    return *it;
}

const GraphLink &linkById(const NodeGraphEngine &engine, int link_id) {
    const auto &links = engine.links();
    const auto it = std::find_if(links.begin(), links.end(),
                                 [link_id](const GraphLink &l) { return l.link_id == link_id; });
    REQUIRE(it != links.end());
    return *it;
}

constexpr int kRouteSamples = 64;
constexpr float kBodyMargin = 0.5f; // px a sample may sit on a body edge without counting as inside

struct Route {
    int count = 0;
    ImNodes::LinkRouteSegment seg[16];
};

Route routeOf(int link_id) {
    Route route;
    route.count = ImNodes::GetLinkRouteSegments(link_id, route.seg, 16);
    REQUIRE(route.count >= 1);
    REQUIRE(route.count <= 16);
    return route;
}

ImVec2 evalSegment(const ImNodes::LinkRouteSegment &s, float t) {
    return ImVec2(s.p0.x + (s.p3.x - s.p0.x) * t, s.p0.y + (s.p3.y - s.p0.y) * t);
}

// A route segment is straight: its control points divide p0->p3 evenly and lie on that line, so
// the drawn wire is a line, not a curve.
bool segmentIsStraight(const ImNodes::LinkRouteSegment &s) {
    const float dx = s.p3.x - s.p0.x;
    const float dy = s.p3.y - s.p0.y;
    const float len = std::hypot(dx, dy);
    if (len < 1e-4f)
        return near(s.p0.x, s.p3.x, 1e-3f) && near(s.p0.y, s.p3.y, 1e-3f);
    const auto offset = [&](ImVec2 p) {
        return std::abs(dx * (p.y - s.p0.y) - dy * (p.x - s.p0.x)) / len;
    };
    const float along1 = ((s.p1.x - s.p0.x) * dx + (s.p1.y - s.p0.y) * dy) / (len * len);
    const float along2 = ((s.p2.x - s.p0.x) * dx + (s.p2.y - s.p0.y) * dy) / (len * len);
    return offset(s.p1) <= 1e-3f && offset(s.p2) <= 1e-3f && near(along1, 1.0f / 3.0f, 1e-3f) &&
           near(along2, 2.0f / 3.0f, 1e-3f) && s.num_segments == 1;
}

float segmentLength(const ImNodes::LinkRouteSegment &s) {
    return std::hypot(s.p3.x - s.p0.x, s.p3.y - s.p0.y);
}

// Angle between consecutive segment directions in degrees; 0 is a straight continuation.
float bendAngleDeg(const ImNodes::LinkRouteSegment &a, const ImNodes::LinkRouteSegment &b) {
    const float ax = a.p3.x - a.p0.x;
    const float ay = a.p3.y - a.p0.y;
    const float bx = b.p3.x - b.p0.x;
    const float by = b.p3.y - b.p0.y;
    const float la = std::hypot(ax, ay);
    const float lb = std::hypot(bx, by);
    if (la < 1e-4f || lb < 1e-4f)
        return 0.0f;
    const float c = std::max(-1.0f, std::min(1.0f, (ax * bx + ay * by) / (la * lb)));
    return std::acos(c) * 180.0f / 3.14159265358979323846f;
}

// Points along the drawn route, kRouteSamples per segment, in drawing order.
std::vector<ImVec2> sampleRoute(const Route &route) {
    std::vector<ImVec2> points;
    for (int s = 0; s < route.count; ++s) {
        for (int k = 0; k <= kRouteSamples; ++k)
            points.push_back(evalSegment(route.seg[s], static_cast<float>(k) / kRouteSamples));
    }
    return points;
}

struct Body {
    ImVec2 min;
    ImVec2 max;
};

// The RF body of a node, from its connectors' body centre and footprint: 96x64, swapped at odd
// turns. Not the ImNodes node rect, which also covers the title bar.
Body bodyOf(const std::vector<NodeGraphWidget::ConnectorAnchor> &anchors, const GraphNode &node,
            int quarters) {
    const int pin =
        node.input_pin_ids.empty() ? node.output_pin_ids.front() : node.input_pin_ids.front();
    const ImVec2 centre = anchorFor(anchors, pin).body_center;
    const ImVec2 half = (quarters & 1) ? ImVec2(32.0f, 48.0f) : ImVec2(48.0f, 32.0f);
    return {ImVec2(centre.x - half.x, centre.y - half.y),
            ImVec2(centre.x + half.x, centre.y + half.y)};
}

bool strictlyInside(ImVec2 p, const Body &b, float margin) {
    return p.x > b.min.x + margin && p.x < b.max.x - margin && p.y > b.min.y + margin &&
           p.y < b.max.y - margin;
}

float distanceToBody(ImVec2 p, const Body &b) {
    const float dx = std::max({b.min.x - p.x, 0.0f, p.x - b.max.x});
    const float dy = std::max({b.min.y - p.y, 0.0f, p.y - b.max.y});
    return std::hypot(dx, dy);
}

bool samePoint(ImVec2 a, ImVec2 b) { return near(a.x, b.x) && near(a.y, b.y); }

// An amplifier wired backwards to an SP4T (1:4) switch: amplifier out -> COM, T2 -> amplifier in.
// Only the switch's footprint rotation varies between cases.
struct SwitchChain {
    NodeGraphEngine engine;
    int amp = -1;
    int sw = -1;
    int to_com = -1;
    int from_t2 = -1;

    explicit SwitchChain(int switch_quarters) {
        amp = engine.addNode("Amplifier", nullptr, 1, 1);
        sw = engine.addNode("SP4T Switch (1:4)", nullptr, 1, 4);
        engine.setNodePinLabels(sw, {"COM"}, {"T1", "T2", "T3", "T4"});
        const int amp_out = nodeById(engine, amp).output_pin_ids.front();
        const int amp_in = nodeById(engine, amp).input_pin_ids.front();
        const int com = nodeById(engine, sw).input_pin_ids.front();
        const int t2 = nodeById(engine, sw).output_pin_ids[1];
        to_com = engine.addLink(amp_out, com);
        from_t2 = engine.addLink(t2, amp_in);
        REQUIRE(engine.setNodeFootprintRotation(sw, switch_quarters));
    }
};

// Places the amplifier and the switch on one row, then runs a frame so every pin is anchored.
void layoutRow(NodeGraphWidget &widget, const SwitchChain &chain, float amp_x, float switch_x) {
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(chain.amp, ImVec2(amp_x, 150.0f));
    ImNodes::SetNodeEditorSpacePos(chain.sw, ImVec2(switch_x, 150.0f));
    hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));
}

} // namespace

TEST_CASE_METHOD(
    ImGuiFixture_test_rf_node_connectors,
    "Rotating only the RF switch keeps both wires out of every body and on their ports",
    "[node_graph][rf_node][connectors][rotation][route]") {
    struct Row {
        float amp_x;
        float switch_x;
    };
    const Row rows[] = {{100.0f, 400.0f}, {400.0f, 100.0f}, {100.0f, 216.0f}, {216.0f, 100.0f}};
    for (const Row &row : rows) {
        for (int q = 0; q < 4; ++q) {
            CAPTURE(row.amp_x, row.switch_x, q);
            SwitchChain chain(q);
            NodeGraphWidget widget(chain.engine, NodeGraphWidgetActions{});
            layoutRow(widget, chain, row.amp_x, row.switch_x);
            const auto anchors = widget.observedConnectors();
            const Body bodies[2] = {bodyOf(anchors, nodeById(chain.engine, chain.amp), 0),
                                    bodyOf(anchors, nodeById(chain.engine, chain.sw), q)};
            for (const int link_id : {chain.to_com, chain.from_t2}) {
                CAPTURE(link_id);
                const GraphLink link = linkById(chain.engine, link_id);
                const Route route = routeOf(link_id);
                CHECK(samePoint(route.seg[0].p0, anchorFor(anchors, link.start_pin_id).point));
                CHECK(samePoint(route.seg[route.count - 1].p3,
                                anchorFor(anchors, link.end_pin_id).point));
                for (int s = 0; s < route.count; ++s)
                    CHECK(segmentIsStraight(route.seg[s]));
                REQUIRE(route.count >= 2);
                CHECK(segmentLength(route.seg[0]) >= ImNodes::kLinkRouteMinBend - kPointTolerance);
                CHECK(segmentLength(route.seg[route.count - 1]) >=
                      ImNodes::kLinkRouteMinBend - kPointTolerance);
                int inside = 0;
                for (const ImVec2 p : sampleRoute(route)) {
                    for (const Body &b : bodies)
                        inside += strictlyInside(p, b, kBodyMargin) ? 1 : 0;
                }
                CHECK(inside == 0);
            }
        }
    }
}

TEST_CASE_METHOD(
    ImGuiFixture_test_rf_node_connectors,
    "Hover and click on a rotated switch's wires land on the drawn route, not the body",
    "[node_graph][rf_node][connectors][rotation][route]") {
    struct Row {
        float amp_x;
        float switch_x;
    };
    const Row rows[] = {{100.0f, 400.0f}, {400.0f, 100.0f}};
    for (const Row &row : rows) {
        for (int q = 0; q < 4; ++q) {
            CAPTURE(row.amp_x, row.switch_x, q);
            SwitchChain chain(q);
            NodeGraphWidget widget(chain.engine, NodeGraphWidgetActions{});
            layoutRow(widget, chain, row.amp_x, row.switch_x);
            const auto anchors = widget.observedConnectors();
            const Body bodies[2] = {bodyOf(anchors, nodeById(chain.engine, chain.amp), 0),
                                    bodyOf(anchors, nodeById(chain.engine, chain.sw), q)};
            const int links[2] = {chain.to_com, chain.from_t2};

            // Each wire's probe point: the point of its route farthest from both bodies and the
            // other wire, so the probe can only hit this wire.
            ImVec2 probe[2];
            for (int i = 0; i < 2; ++i) {
                CAPTURE(links[i]);
                const auto other_points = sampleRoute(routeOf(links[1 - i]));
                float best = -1.0f;
                for (const ImVec2 p : sampleRoute(routeOf(links[i]))) {
                    float clear = FLT_MAX;
                    for (const Body &b : bodies)
                        clear = std::min(clear, distanceToBody(p, b));
                    for (const ImVec2 o : other_points)
                        clear = std::min(clear, std::hypot(p.x - o.x, p.y - o.y));
                    if (clear > best) {
                        best = clear;
                        probe[i] = p;
                    }
                }
                CAPTURE(best);
                CHECK(best > 8.0f);
                CHECK(probeFrame(widget, probe[i], false).link == links[i]);
            }

            // The switch centre is inside its body, away from both wires.
            const ImVec2 centre((bodies[1].min.x + bodies[1].max.x) * 0.5f,
                                (bodies[1].min.y + bodies[1].max.y) * 0.5f);
            CHECK(probeFrame(widget, centre, false).link == -1);

            // A click on a wire's route selects that wire and no other.
            for (int i = 0; i < 2; ++i) {
                CAPTURE(links[i]);
                probeFrame(widget, probe[i], false);
                probeFrame(widget, probe[i], true);
                probeFrame(widget, probe[i], false);
                CHECK(ImNodes::IsLinkSelected(links[i]));
                CHECK_FALSE(ImNodes::IsLinkSelected(links[1 - i]));
            }
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "Forward links use straight sharp-corner segments with a minimum stub at each pin",
                 "[node_graph][rf_node][connectors][route]") {
    NodeGraphEngine engine;
    const int a = engine.addNode("Amplifier", nullptr, 1, 1);
    const int b = engine.addNode("Amplifier", nullptr, 1, 1);
    const int link_id = engine.addLink(nodeById(engine, a).output_pin_ids.front(),
                                       nodeById(engine, b).input_pin_ids.front());

    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(a, ImVec2(100.0f, 150.0f));
    ImNodes::SetNodeEditorSpacePos(b, ImVec2(400.0f, 230.0f));
    hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));

    const auto anchors = widget.observedConnectors();
    const auto link = linkById(engine, link_id);
    const ImVec2 p0 = anchorFor(anchors, link.start_pin_id).point;
    const ImVec2 p3 = anchorFor(anchors, link.end_pin_id).point;
    const Route route = routeOf(link_id);
    REQUIRE(route.count >= 3);
    for (int s = 0; s < route.count; ++s) {
        CAPTURE(s);
        CHECK(segmentIsStraight(route.seg[s]));
        if (s + 1 < route.count)
            CHECK(samePoint(route.seg[s].p3, route.seg[s + 1].p0));
    }
    CHECK(samePoint(route.seg[0].p0, p0));
    CHECK(samePoint(route.seg[route.count - 1].p3, p3));

    const float min_stub = ImNodes::kLinkRouteMinBend;
    CHECK(segmentLength(route.seg[0]) >= min_stub - kPointTolerance);
    CHECK(segmentLength(route.seg[route.count - 1]) >= min_stub - kPointTolerance);
    // The stub leaves the output pin to the right and enters the input pin from the left.
    CHECK(route.seg[0].p3.x > route.seg[0].p0.x);
    CHECK(route.seg[route.count - 1].p0.x < route.seg[route.count - 1].p3.x);
    // Offset nodes bend sharply at both stub ends instead of drawing a smooth curve.
    CHECK(bendAngleDeg(route.seg[0], route.seg[1]) > 5.0f);
    CHECK(bendAngleDeg(route.seg[route.count - 2], route.seg[route.count - 1]) > 5.0f);

    // Hit-testing follows the straight segments, not the old curve.
    for (int s = 0; s < route.count; ++s) {
        CAPTURE(s);
        const ImVec2 mid((route.seg[s].p0.x + route.seg[s].p3.x) * 0.5f,
                         (route.seg[s].p0.y + route.seg[s].p3.y) * 0.5f);
        CHECK(probeFrame(widget, mid, false).link == link_id);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_node_connectors,
                 "A visible detour over its endpoint title can be hovered and selected",
                 "[node_graph][rf_node][connectors][rotation][route]") {
    NodeGraphEngine engine;
    const int left = engine.addNode("Amplifier", nullptr, 1, 1);
    const int sw = engine.addNode("SP4T Switch", nullptr, 1, 4);
    const int right = engine.addNode("Amplifier", nullptr, 1, 1);
    const int com = nodeById(engine, sw).input_pin_ids.front();
    const int t2 = nodeById(engine, sw).output_pin_ids[1];
    const int com_link = engine.addLink(nodeById(engine, left).output_pin_ids.front(), com);
    const int t2_link = engine.addLink(t2, nodeById(engine, right).input_pin_ids.front());
    REQUIRE(engine.setNodeFootprintRotation(sw, 2));

    NodeGraphWidget widget(engine, NodeGraphWidgetActions{});
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeEditorSpacePos(left, ImVec2(80.0f, 150.0f));
    ImNodes::SetNodeEditorSpacePos(sw, ImVec2(320.0f, 150.0f));
    ImNodes::SetNodeEditorSpacePos(right, ImVec2(570.0f, 150.0f));
    hoveredPinAt(widget, ImVec2(-1000.0f, -1000.0f));
    const auto anchors = widget.observedConnectors();
    const Body body = bodyOf(anchors, nodeById(engine, sw), 2);
    const ImVec2 node_min = ImNodes::GetNodeScreenSpacePos(sw);
    const ImVec2 node_size = ImNodes::GetNodeDimensions(sw);
    const Body node_rect{node_min, ImVec2(node_min.x + node_size.x, node_min.y + node_size.y)};
    const auto other_wire = sampleRoute(routeOf(t2_link));
    ImVec2 target;
    float best_clearance = -1.0f;
    for (const ImVec2 p : sampleRoute(routeOf(com_link))) {
        if (!strictlyInside(p, node_rect, 1.0f) || strictlyInside(p, body, 0.0f))
            continue;
        float clearance = FLT_MAX;
        for (const ImVec2 other : other_wire)
            clearance = std::min(clearance, std::hypot(p.x - other.x, p.y - other.y));
        for (const auto &anchor : anchors)
            clearance = std::min(clearance, std::hypot(p.x - anchor.point.x, p.y - anchor.point.y));
        if (clearance > best_clearance) {
            best_clearance = clearance;
            target = p;
        }
    }
    REQUIRE(best_clearance > ImNodes::GetStyle().PinHoverRadius);
    CHECK(probeFrame(widget, target, false).link == com_link);
    probeFrame(widget, target, true);
    probeFrame(widget, target, false);
    CHECK(ImNodes::IsLinkSelected(com_link));
    CHECK_FALSE(ImNodes::IsNodeSelected(sw));

    const ImVec2 body_center((body.min.x + body.max.x) * 0.5f, (body.min.y + body.max.y) * 0.5f);
    CHECK(probeFrame(widget, body_center, false).link == -1);
    probeFrame(widget, body_center, true);
    probeFrame(widget, body_center, false);
    CHECK(ImNodes::IsNodeSelected(sw));
}
