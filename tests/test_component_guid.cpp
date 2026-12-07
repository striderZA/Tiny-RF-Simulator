// TRS-69: stable per-component GUIDs. Tests the shared helper in
// common/component_guid.h: generation shape/uniqueness, the sanitation gate,
// and the deterministic live-circuit fallback.
#include "component_guid.h"

#include "circuit_runtime.h"
#include "component_type_registry.h"
#include "editor_commands.h"
#include "graph_editor_actions.h"
#include "node_graph_engine.h"

#include <catch2/catch_test_macros.hpp>
#include <set>
#include <string>

namespace {

const ComponentTypeDescriptor &descriptor(std::string_view type) {
    const auto *desc = ComponentTypeRegistry::instance().find(type);
    REQUIRE(desc != nullptr);
    return *desc;
}

const GraphNode *findNode(const CircuitRuntime &runtime, int node_id) {
    for (const GraphNode &node : runtime.graph().nodes()) {
        if (node.node_id == node_id)
            return &node;
    }
    return nullptr;
}

} // namespace

TEST_CASE("setNodeGuid stores and updates a node's stable GUID", "[component_guid][node_graph]") {
    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    auto *component = runtime.createComponent(descriptor("generator").create);
    REQUIRE(component != nullptr);
    REQUIRE(actions.setNodeGuid(component->graphNodeId(), "guid-one"));
    const GraphNode *node = findNode(runtime, component->graphNodeId());
    REQUIRE(node != nullptr);
    CHECK(node->guid == "guid-one");
    CHECK(actions.setNodeGuid(component->graphNodeId(), "guid-two"));
    CHECK(findNode(runtime, component->graphNodeId())->guid == "guid-two");
    CHECK_FALSE(actions.setNodeGuid(-1, "missing"));
}

TEST_CASE("every component created through EditorCommands gets its own GUID",
          "[component_guid][editor]") {
    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    EditorCommands commands(runtime, actions);
    auto *first = commands.createComponent(descriptor("generator").create);
    auto *second = commands.createComponent(descriptor("amplifier").create);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    const GraphNode *a = findNode(runtime, first->graphNodeId());
    const GraphNode *b = findNode(runtime, second->graphNodeId());
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(simulator::component_guid::isStable(a->guid));
    CHECK(simulator::component_guid::isStable(b->guid));
    CHECK(a->guid != b->guid);
}

TEST_CASE("generate() emits distinct canonical 8-4-4-4-12 lowercase hex GUIDs",
          "[component_guid]") {
    std::set<std::string> seen;
    for (int i = 0; i < 1000; ++i) {
        const std::string guid = simulator::component_guid::generate();
        REQUIRE(guid.size() == 36);
        // Shape: hex groups separated by dashes at 8, 13, 18, 23.
        static const std::string hex = "0123456789abcdef";
        for (std::size_t pos = 0; pos < guid.size(); ++pos) {
            if (pos == 8 || pos == 13 || pos == 18 || pos == 23)
                REQUIRE(guid[pos] == '-');
            else
                REQUIRE(hex.find(guid[pos]) != std::string::npos);
        }
        REQUIRE(seen.insert(guid).second); // all distinct
        // RFC 4122 version 4 (first digit of the third group, position 14)
        // and variant 10xx (first digit of the fourth group, position 19).
        CHECK(guid[14] == '4');
        CHECK(std::string("89ab").find(guid[19]) != std::string::npos);
    }
}

TEST_CASE("isStable() rejects empty, whitespace, control, and brace characters",
          "[component_guid]") {
    CHECK(simulator::component_guid::isStable(simulator::component_guid::generate()));
    CHECK(simulator::component_guid::isStable("3f2b1a90-1234-4a5b-8c6d-0e1f2a3b4c5d"));
    CHECK(simulator::component_guid::isStable("component-100-node-10001"));
    CHECK_FALSE(simulator::component_guid::isStable(""));
    CHECK_FALSE(simulator::component_guid::isStable("\tguid"));
    CHECK_FALSE(simulator::component_guid::isStable("guid\n"));
    CHECK_FALSE(simulator::component_guid::isStable("{some-guid}"));
    CHECK_FALSE(simulator::component_guid::isStable("has space inside"));
}

TEST_CASE("fallbackFor() derives a distinct stable string from the ids", "[component_guid]") {
    CHECK(simulator::component_guid::fallbackFor(100, 10001) == "component-100-node-10001");
    CHECK(simulator::component_guid::fallbackFor(100, 10001) ==
          simulator::component_guid::fallbackFor(100, 10001));
    CHECK(simulator::component_guid::fallbackFor(100, 10001) !=
          simulator::component_guid::fallbackFor(101, 10001));
    CHECK(simulator::component_guid::fallbackFor(100, 10001) !=
          simulator::component_guid::fallbackFor(100, 10002));
}

TEST_CASE("undo of a component deletion restores its GUID", "[component_guid][undo]") {
    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    EditorCommands commands(runtime, actions);
    auto *component = commands.createComponent(descriptor("generator").create);
    REQUIRE(component != nullptr);
    // Capture the node id before the removal: removeComponent destroys the
    // engine, so the pointer dangles afterwards.
    const int node_id = component->graphNodeId();
    const GraphNode *node = findNode(runtime, node_id);
    REQUIRE(node != nullptr);
    const std::string created_guid = node->guid;
    CHECK_FALSE(created_guid.empty());

    REQUIRE(commands.removeComponent(node_id));
    REQUIRE(runtime.components().size() == 0);
    REQUIRE(commands.undo());
    REQUIRE(runtime.components().size() == 1);
    const GraphNode *restored = findNode(runtime, node_id);
    REQUIRE(restored != nullptr);
    CHECK(restored->guid == created_guid);
}

TEST_CASE("every component creation path mints a GUID exactly once", "[component_guid][editor]") {
    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    // Raw runtime creation covers the library-instantiate path and the seed
    // circuit, which bypass EditorCommands::createComponent.
    auto *raw = runtime.createComponent(descriptor("generator").create);
    REQUIRE(raw != nullptr);
    const GraphNode *raw_node = findNode(runtime, raw->graphNodeId());
    REQUIRE(raw_node != nullptr);
    CHECK(simulator::component_guid::isStable(raw_node->guid));

    // A component created through EditorCommands does not get a second GUID
    // minted over the runtime's.
    EditorCommands commands(runtime, actions);
    auto *via_commands = commands.createComponent(descriptor("amplifier").create);
    REQUIRE(via_commands != nullptr);
    const GraphNode *commands_node = findNode(runtime, via_commands->graphNodeId());
    REQUIRE(commands_node != nullptr);
    CHECK(simulator::component_guid::isStable(commands_node->guid));

    // The explicit setter still overrides (the serializer's migration path).
    CHECK(actions.setNodeGuid(via_commands->graphNodeId(), "aaaa0000-0000-4000-8000-000000000009"));
    CHECK(findNode(runtime, via_commands->graphNodeId())->guid ==
          "aaaa0000-0000-4000-8000-000000000009");
}
