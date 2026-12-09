#include "node_graph_engine.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <string>

TEST_CASE("NodeGraphEngine can add and remove nodes", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode node1;
    SignalNode node2;

    const int id1 = engine.addNode("Generator 0", &node1, false, true);
    engine.addNode("Amplifier 0", &node2, true, true);

    REQUIRE(engine.nodes().size() == 2);
    REQUIRE(engine.nodes()[0].label == "Generator 0");
    REQUIRE(engine.nodes()[1].label == "Amplifier 0");

    SECTION("removes the first node by its ID") {
        engine.removeNode(id1);
        REQUIRE(engine.nodes().size() == 1);
    }

    SECTION("removes the requested ID when signal nodes are shared") {
        NodeGraphEngine shared_engine;
        SignalNode shared_node;
        SignalNode sink_node;

        const int first_id = shared_engine.addNode("First", &shared_node, 0, 1);
        const int second_id = shared_engine.addNode("Second", &shared_node, 0, 1);
        const int sink_id = shared_engine.addNode("Sink", &sink_node, 1, 0);
        const int first_output = shared_engine.nodes()[0].output_pin_ids[0];
        const int second_output = shared_engine.nodes()[1].output_pin_ids[0];
        const int sink_input = shared_engine.nodes()[2].input_pin_ids[0];

        const int first_link = shared_engine.addLink(first_output, sink_input);
        const int second_link = shared_engine.addLink(second_output, sink_input);
        REQUIRE(shared_engine.addProbePin(first_output));
        REQUIRE(shared_engine.addProbePin(second_output));

        shared_engine.removeNode(second_id);

        REQUIRE(shared_engine.nodes().size() == 2);
        REQUIRE(shared_engine.nodes()[0].node_id == first_id);
        REQUIRE(shared_engine.nodes()[1].node_id == sink_id);
        REQUIRE(shared_engine.links().size() == 1);
        REQUIRE(shared_engine.links()[0].link_id == first_link);
        REQUIRE(shared_engine.links()[0].start_pin_id == first_output);
        REQUIRE(shared_engine.links()[0].link_id != second_link);
        REQUIRE(shared_engine.probePins().size() == 1);
        REQUIRE(shared_engine.probePins()[0] == first_output);
    }
}

TEST_CASE("NodeGraphEngine can link nodes and query topology", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode gen_node;
    SignalNode amp_node;

    int gen_id = engine.addNode("Generator", &gen_node, false, true);
    int amp_id = engine.addNode("Amplifier", &amp_node, true, true);

    auto &gen = engine.nodes()[0];
    auto &amp = engine.nodes()[1];

    engine.addLink(gen.output_pin_ids[0], amp.input_pin_ids[0]);
    REQUIRE(engine.links().size() == 1);

    auto source = engine.getSourceForInput(amp.input_pin_ids[0]);
    REQUIRE(source.node == &gen_node);
    REQUIRE(source.output_index == 0);
}

TEST_CASE("NodeGraphEngine removes links when node is deleted", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode gen_node;
    SignalNode amp_node;

    engine.addNode("Generator", &gen_node, false, true);
    engine.addNode("Amplifier", &amp_node, true, true);

    int gen_pin = engine.nodes()[0].output_pin_ids[0];
    int amp_pin = engine.nodes()[1].input_pin_ids[0];

    engine.addLink(gen_pin, amp_pin);
    engine.removeNode(engine.nodes()[0].node_id);

    REQUIRE(engine.links().empty());
    REQUIRE(engine.getSourceForInput(amp_pin).node == nullptr);
}

TEST_CASE("NodeGraphEngine multi-probe", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode node1;
    SignalNode node2;

    engine.addNode("Generator", &node1, false, true);
    engine.addNode("Amplifier", &node2, true, true);

    auto first_output = engine.nodes()[0].output_pin_ids[0];
    auto second_output = engine.nodes()[1].output_pin_ids[0];

    // Initially empty
    REQUIRE(engine.probePins().empty());

    // Add probes
    REQUIRE(engine.addProbePin(first_output));
    REQUIRE(engine.probePins().size() == 1);
    REQUIRE(engine.probeSlotForPin(first_output) == 0);
    REQUIRE(engine.probeColorSlotForPin(first_output) == 0);

    REQUIRE(engine.addProbePin(second_output));
    REQUIRE(engine.probePins().size() == 2);
    REQUIRE(engine.probeSlotForPin(second_output) == 1);
    REQUIRE(engine.probeColorSlotForPin(second_output) == 1);

    // Remove probe: the remaining probe keeps its colour even though its slot shifts.
    REQUIRE(engine.removeProbePin(first_output));
    REQUIRE(engine.probePins().size() == 1);
    REQUIRE(engine.probeSlotForPin(first_output) == -1);
    REQUIRE(engine.probeColorSlotForPin(first_output) == -1);
    REQUIRE(engine.probeSlotForPin(second_output) == 0);
    REQUIRE(engine.probeColorSlotForPin(second_output) == 1);

    // Cannot re-add same pin
    REQUIRE_FALSE(engine.removeProbePin(999));
    REQUIRE_FALSE(engine.addProbePin(second_output)); // already added
}

TEST_CASE("NodeGraphEngine removeNode clears probes", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode node;

    engine.addNode("Generator", &node, false, true);
    auto &n = engine.nodes()[0];

    engine.addProbePin(n.output_pin_ids[0]);
    REQUIRE(engine.probePins().size() == 1);

    engine.removeNode(n.node_id);
    REQUIRE(engine.probePins().empty());
}

TEST_CASE("NodeGraphEngine getSourcesForInput returns multiple sources", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode gen1;
    SignalNode gen2;
    SignalNode amp;

    engine.addNode("Gen1", &gen1, false, true);
    engine.addNode("Gen2", &gen2, false, true);
    engine.addNode("Amp", &amp, true, true);

    auto &g1 = engine.nodes()[0];
    auto &g2 = engine.nodes()[1];
    auto &a = engine.nodes()[2];

    engine.addLink(g1.output_pin_ids[0], a.input_pin_ids[0]);
    engine.addLink(g2.output_pin_ids[0], a.input_pin_ids[0]);

    auto sources = engine.getSourcesForInput(a.input_pin_ids[0]);
    REQUIRE(sources.size() == 2);
    REQUIRE(sources[0].node == &gen1);
    REQUIRE(sources[1].node == &gen2);
}

TEST_CASE("NodeGraphEngine setNextIds controls subsequent IDs", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode node;

    engine.setNextIds(42, 142, 1042);
    int id = engine.addNode("Test", &node, 1, 1);
    REQUIRE(id == 42);

    const auto &n = engine.nodes()[0];
    REQUIRE(n.input_pin_ids[0] == 142);
    REQUIRE(n.output_pin_ids[0] == 143);

    int link_id = engine.addLink(n.input_pin_ids[0], n.output_pin_ids[0]);
    REQUIRE(link_id == 1042);
}

TEST_CASE("NodeGraphEngine removeAllLinks clears all links", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode src, dst;

    engine.addNode("Src", &src, false, true);
    engine.addNode("Dst", &dst, true, true);
    auto &g = engine.nodes()[0];
    auto &a = engine.nodes()[1];

    engine.addLink(g.output_pin_ids[0], a.input_pin_ids[0]);
    REQUIRE(engine.links().size() == 1);

    engine.removeAllLinks();
    REQUIRE(engine.links().empty());
}

TEST_CASE("NodeGraphEngine group counter accessors", "[node_graph]") {
    NodeGraphEngine engine;
    SignalNode n1, n2;

    engine.addNode("A", &n1, false, true);
    engine.addNode("B", &n2, true, true);

    // Check default starting values
    REQUIRE(engine.nextGroupId() == 50000);
    REQUIRE(engine.nextBoundaryPinId() == 100000);

    // After adding a group, the counter advances
    int gid = engine.addGroup("g1", {engine.nodes()[0].node_id, engine.nodes()[1].node_id});
    REQUIRE(gid == 50000);
    REQUIRE(engine.nextGroupId() == 50001);

    // setNextGroupId / setNextBoundaryPinId
    engine.setNextGroupId(999);
    REQUIRE(engine.nextGroupId() == 999);

    engine.setNextBoundaryPinId(1999);
    REQUIRE(engine.nextBoundaryPinId() == 1999);

    SECTION("firstOutputBoundaryPin follows the group's cross-boundary output link") {
        NodeGraphEngine g;
        SignalNode gen;
        SignalNode amp;
        SignalNode meter;
        SignalNode load;
        g.addNode("Generator", &gen, false, true); // outside, drives a member input
        g.addNode("Amplifier", &amp, true, true);  // member
        g.addNode("Meter", &meter, true, true);    // member, drives an outside input
        g.addNode("Load", &load, true, false);     // outside
        const int gen_out = g.nodes()[0].output_pin_ids[0];
        const int amp_in = g.nodes()[1].input_pin_ids[0];
        const int meter_out = g.nodes()[2].output_pin_ids[0];
        const int load_in = g.nodes()[3].input_pin_ids[0];

        // Groups need at least two members.
        const int group_id = g.addGroup("Sub", {g.nodes()[1].node_id, g.nodes()[2].node_id});
        REQUIRE(group_id > 0);
        REQUIRE(g.firstOutputBoundaryPin(group_id) == -1); // no cross-boundary link
        REQUIRE(g.firstOutputBoundaryPin(99999) == -1);    // unknown group

        // A link *into* the group synthesizes an input boundary pin, which a
        // collapsed-block Ctrl+click cannot target.
        g.addLink(gen_out, amp_in);
        g.rebuildGroupBoundaryPins(group_id);
        REQUIRE(g.groupById(group_id)->boundary_pins.size() == 1);
        REQUIRE(g.firstOutputBoundaryPin(group_id) == -1);

        // A link *out of* the group is the target.
        const int out_link = g.addLink(meter_out, load_in);
        g.rebuildGroupBoundaryPins(group_id);
        REQUIRE(g.groupById(group_id)->boundary_pins.size() == 2);
        REQUIRE(g.firstOutputBoundaryPin(group_id) == meter_out);

        // Removing it leaves only the input boundary pin again.
        g.removeLink(out_link);
        g.rebuildGroupBoundaryPins(group_id);
        REQUIRE(g.firstOutputBoundaryPin(group_id) == -1);
    }
}

TEST_CASE("themeColor returns a non-zero color for every NodeKind", "[node_graph][appearance]") {
    REQUIRE(themeColor(NodeKind::Unknown) != 0u);
    REQUIRE(themeColor(NodeKind::Generator) != 0u);
    REQUIRE(themeColor(NodeKind::Amplifier) != 0u);
    REQUIRE(themeColor(NodeKind::Splitter) != 0u);
    REQUIRE(themeColor(NodeKind::Mixer) != 0u);
    REQUIRE(themeColor(NodeKind::Adc) != 0u);
    REQUIRE(themeColor(NodeKind::PFB) != 0u);
    REQUIRE(themeColor(NodeKind::IdealFilter) != 0u);
    REQUIRE(themeColor(NodeKind::CoaxCable) != 0u);
    REQUIRE(themeColor(NodeKind::GroupCollapsed) != 0u);
    REQUIRE(themeColor(NodeKind::Equalizer) == 0xFF99D334u); // #34D399 in IM_COL32 order
}

// ImGui's default IM_COL32 packs 0xAABBGGRR: red in the low byte, blue in bits 16-23.
// Adc is #60A5FA (blue). On a channel-swapped value the low byte would be 0xFA.
TEST_CASE("themeColor uses the IM_COL32 channel order", "[node_graph][appearance]") {
    const uint32_t adc = themeColor(NodeKind::Adc);
    REQUIRE((adc & 0xFFu) == 0x60u);
    REQUIRE(((adc >> 8) & 0xFFu) == 0xA5u);
    REQUIRE(((adc >> 16) & 0xFFu) == 0xFAu);
    REQUIRE((adc >> 24) == 0xFFu);
    REQUIRE(adc == 0xFFFAA560u);
}

TEST_CASE("themeColor returns a distinct color per NodeKind", "[node_graph][appearance]") {
    REQUIRE(themeColor(NodeKind::Generator) != themeColor(NodeKind::Amplifier));
    REQUIRE(themeColor(NodeKind::Mixer) != themeColor(NodeKind::Adc));
    REQUIRE(themeColor(NodeKind::PFB) != themeColor(NodeKind::IdealFilter));
    REQUIRE(themeColor(NodeKind::CoaxCable) != themeColor(NodeKind::Unknown));
}

TEST_CASE("GraphNode rotation_quarters defaults to zero and setNodeRotation stores it",
          "[node_graph][rotation]") {
    NodeGraphEngine engine;
    SignalNode signal;
    const int id = engine.addNode("Amplifier 0", &signal, true, true);

    REQUIRE(engine.nodes()[0].rotation_quarters == 0);
    REQUIRE(normalizeRotationQuarters(-1) == 3);
    REQUIRE(normalizeRotationQuarters(4) == 0);
    REQUIRE(normalizeRotationQuarters(5) == 1);
    REQUIRE(normalizeRotationQuarters(-4) == 0);
    REQUIRE(normalizeRotationQuarters(0) == 0);

    engine.setNodeRotation(id, 7);
    REQUIRE(engine.nodes()[0].rotation_quarters == 3);
    REQUIRE_FALSE(engine.setNodeRotation(999, 1)); // unknown node refused
    REQUIRE(engine.nodes()[0].rotation_quarters == 3);
}
