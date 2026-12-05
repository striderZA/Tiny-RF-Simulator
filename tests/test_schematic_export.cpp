// Schematic SVG exporter: position sourcing, topological fallback, XML
// escaping, kind accents, probe badges, group outlines, and highlight
// dimming. UI-free over NodeGraphEngine.
#include "schematic_export.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sstream>
#include <string>

namespace {

schematic_export::LabelStyle testStyle() {
    schematic_export::LabelStyle style;
    style.kind_for_label = [](const std::string &label) {
        if (label.rfind("Generator", 0) == 0)
            return NodeKind::Generator;
        if (label.rfind("Amplifier", 0) == 0)
            return NodeKind::Amplifier;
        return NodeKind::Unknown;
    };
    style.abbreviated_label = [](const std::string &label) {
        if (label.rfind("Amplifier", 0) == 0)
            return "AMP" + label.substr(std::string("Amplifier").size());
        return label;
    };
    return style;
}

// A 3-node chain Generator 1 -> Amplifier 2 -> Amplifier 3, positions supplied
// for every node like a serialized project would.
NodeGraphEngine chainGraph() {
    NodeGraphEngine graph;
    graph.addNode("Generator 1", nullptr, 0, 1);
    graph.addNode("Amplifier 2", nullptr, 1, 1);
    graph.addNode("Amplifier 3", nullptr, 1, 1);
    graph.addLink(graph.outputPinId(1), graph.inputPinId(2));
    graph.addLink(graph.outputPinId(2), graph.inputPinId(3));
    return graph;
}

schematic_export::PositionMap chainPositions() {
    schematic_export::PositionMap positions;
    positions[1] = {0.0f, 0.0f};
    positions[2] = {200.0f, 100.0f};
    positions[3] = {400.0f, 0.0f};
    return positions;
}

} // namespace

TEST_CASE("renderSvg emits a self-contained svg with node boxes and links", "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    const std::string svg = schematic_export::renderSvg(graph, chainPositions(), testStyle());

    REQUIRE(svg.rfind("<svg xmlns=\"http://www.w3.org/2000/svg\"", 0) == 0);
    REQUIRE(svg.find("viewBox=\"") != std::string::npos);
    // Every node title appears, abbreviated per the style.
    REQUIRE(svg.find("Generator 1") != std::string::npos);
    REQUIRE(svg.find("AMP 2") != std::string::npos);
    REQUIRE(svg.find("AMP 3") != std::string::npos);
    // Links: one polyline per engine link.
    REQUIRE(svg.find("<polyline") != std::string::npos);
    REQUIRE(svg.find("</svg>") != std::string::npos);
}

TEST_CASE("positions come only from the snapshot: supplied positions set node geometry",
          "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    const std::string svg = schematic_export::renderSvg(graph, chainPositions(), testStyle());
    // Node 2 at (200,100): its rect must start there (the engine carries no
    // positions, so without the map this rect would sit at the fallback grid).
    REQUIRE(svg.find("<rect x=\"200\" y=\"100\"") != std::string::npos);
    REQUIRE(svg.find("<rect x=\"400\" y=\"0\"") != std::string::npos);
}

TEST_CASE("layoutMissingTopologically layers unplaced nodes by graph depth and keeps placed ones",
          "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    schematic_export::PositionMap positions; // only node 1 placed
    positions[1] = {37.0f, -5.0f};
    const auto laid = schematic_export::layoutMissingTopologically(graph, positions);

    REQUIRE(laid.at(1).x == 37.0f); // untouched
    REQUIRE(laid.at(1).y == -5.0f);
    // Depth 1 and 2 nodes land in columns 1 and 2 of the fallback grid
    // (node width 112 + the 80 px column gap).
    const float col_step = 192.0f;
    REQUIRE(laid.at(2).x == col_step);
    REQUIRE(laid.at(3).x == 2.0f * col_step);
    REQUIRE(laid.at(2).y == 0.0f);
    REQUIRE(laid.at(3).y == 0.0f);
}

TEST_CASE("a fully absent position map lays every node out by depth", "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    const std::string svg = schematic_export::renderSvg(graph, {}, testStyle());
    REQUIRE(svg.find("<rect") != std::string::npos);
    // Three distinct columns (112 px node + 80 px gap).
    REQUIRE(svg.find("<rect x=\"0\" y=\"0\"") != std::string::npos);
    REQUIRE(svg.find("<rect x=\"192\" y=\"0\"") != std::string::npos);
    REQUIRE(svg.find("<rect x=\"384\" y=\"0\"") != std::string::npos);
}

TEST_CASE("node labels and attributes are XML-escaped", "[schematic_export]") {
    NodeGraphEngine graph;
    graph.addNode("Odd<&> \"Amp\" 1", nullptr, 0, 1);
    const std::string svg = schematic_export::renderSvg(graph, {}, testStyle());
    REQUIRE(svg.find("Odd&lt;&amp;&gt; &quot;Amp&quot; 1") != std::string::npos);
    REQUIRE(svg.find("Odd<&>") == std::string::npos);
}

TEST_CASE("probed outputs carry a P<n> badge", "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    REQUIRE(graph.addProbePin(graph.outputPinId(1)));
    const std::string svg = schematic_export::renderSvg(graph, chainPositions(), testStyle());
    REQUIRE(svg.find("OUT P1") != std::string::npos);
    // The unprobed outputs stay plain.
    REQUIRE(svg.find("OUT P2") == std::string::npos);
}

TEST_CASE("part numbers print under the node title", "[schematic_export]") {
    NodeGraphEngine graph;
    graph.addNode("Amplifier 1", nullptr, 0, 1);
    graph.setNodePartNumber(1, "ZX60-33LN+");
    const std::string svg = schematic_export::renderSvg(graph, {}, testStyle());
    REQUIRE(svg.find("ZX60-33LN+") != std::string::npos);
}

TEST_CASE("groups draw an outline around their members", "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    REQUIRE(graph.addGroup("Front end", {1, 2}) > 0);
    const std::string svg = schematic_export::renderSvg(graph, chainPositions(), testStyle());
    REQUIRE(svg.find("Front end") != std::string::npos);
    REQUIRE(svg.find("opacity=\"0.8\"") != std::string::npos);
}

TEST_CASE("highlight dims untraversed links and widens emphasized node strokes",
          "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    schematic_export::LabelStyle style = testStyle();
    const std::string plain = schematic_export::renderSvg(graph, chainPositions(), style);
    REQUIRE(plain.find("stroke-width:1.5") != std::string::npos);
    REQUIRE(plain.find("opacity=\"0.25\"") == std::string::npos);

    const std::string lit =
        schematic_export::renderSvg(graph, chainPositions(), style,
                                    schematic_export::nodesForStageLabels(graph, {"Amplifier 2"}));
    // Node 2 emphasized, the rest dimmed; the link into node 2 stays lit.
    REQUIRE(lit.find("stroke-width:2.5") != std::string::npos);
    REQUIRE(lit.find("opacity=\"0.35\"") != std::string::npos);
    REQUIRE(lit.find("opacity=\"0.25\"") == std::string::npos);
}

TEST_CASE("nodesForStageLabels matches exact labels only", "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    const auto ids = schematic_export::nodesForStageLabels(graph, {"Amplifier 2", "Missing"});
    REQUIRE(ids.size() == 1);
    REQUIRE(ids[0] == 2);
}

TEST_CASE("an empty graph renders a valid empty svg", "[schematic_export]") {
    NodeGraphEngine graph;
    const std::string svg = schematic_export::renderSvg(graph, {}, testStyle());
    REQUIRE(svg.find("</svg>") != std::string::npos);
}

TEST_CASE("accent colours differ per kind through the token header", "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    const std::string svg = schematic_export::renderSvg(graph, chainPositions(), testStyle());
    // Generator green 4ADE80, Amplifier orange FB923C (themeColor()); kind
    // accents stay raw hex, the canvas roles ride the CSS variables.
    REQUIRE(svg.find("#4ADE80") != std::string::npos);
    REQUIRE(svg.find("#FB923C") != std::string::npos);
}

TEST_CASE("group outline renders around placed members with width and height",
          "[schematic_export]") {
    // Regression: the bounding box used a brace-initializer whose field order
    // swapped the sentinels, which skipped every group.
    NodeGraphEngine graph = chainGraph();
    REQUIRE(graph.addGroup("Front end", {1, 2}) > 0);
    const std::string svg = schematic_export::renderSvg(graph, chainPositions(), testStyle());
    // Members 1 and 2: node 1 at (0,0), node 2 at (200,100); the union spans
    // x 0..312, y 0..172, and the 10 px pad on each side grows it to
    // x -10, y -10, w 332, h 192.
    REQUIRE(svg.find("<rect x=\"-10\" y=\"-10\" width=\"332\" height=\"192\" rx=\"8\"") !=
            std::string::npos);
}

TEST_CASE("canvas roles ride CSS variables with the token's value as fallback",
          "[schematic_export]") {
    NodeGraphEngine graph = chainGraph();
    const std::string svg = schematic_export::renderSvg(graph, chainPositions(), testStyle());
    REQUIRE(svg.find("style=\"fill:var(--sch-node-bg,#232330)") != std::string::npos);
    REQUIRE(svg.find("style=\"stroke:var(--sch-link,#B4B4C8)") != std::string::npos);
}
