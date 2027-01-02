#include "amplifier_engine.h"
#include "antenna_engine.h"
#include "app.h"
#include "attenuator_engine.h"
#include "circuit_runtime.h"
#include "component_library.h"
#include "component_type_registry.h"
#include "digital_step_attenuator_engine.h"
#include "editor_commands.h"
#include "graph_editor_actions.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "logging_core.h"
#include "pfb_view_manager.h"
#include "project_file_test_support.h"
#include "session_state.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

const ComponentTypeDescriptor &descriptor(std::string_view type) {
    const auto *desc = ComponentTypeRegistry::instance().find(type);
    REQUIRE(desc != nullptr);
    return *desc;
}

struct CommandFixture {
    CircuitRuntime runtime;
    GraphEditorActions actions{runtime};
    EditorCommands commands{runtime, actions};
    int components_changed = 0;

    CommandFixture() {
        commands.onComponentsChanged = [this]() { ++components_changed; };
    }
};

struct ImGuiFixture_test_editor_commands {
    ImGuiFixture_test_editor_commands() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        // Headless frames need a display size and a built font atlas (no renderer backend here).
        ImGui::GetIO().DisplaySize = ImVec2(1920, 1080);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0, atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_editor_commands() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

std::string tempProjectPath(const std::string &name) {
    return (std::filesystem::temp_directory_path() /
            ("editor_commands_" + name + "_" + test_temp_paths::processTag() + ".rfsim"))
        .string();
}

std::string zx60DefinitionPath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/library/amplifiers/mini-circuits/zx60-33ln.json";
}

} // namespace

TEST_CASE("Editor commands start clean and an accepted edit makes the project dirty",
          "[editor_commands]") {
    CommandFixture f;
    REQUIRE_FALSE(f.commands.isDirty());

    auto *generator = f.commands.createComponent(descriptor("generator").create);
    REQUIRE(generator != nullptr);
    REQUIRE(f.commands.isDirty());
    REQUIRE(f.components_changed == 1);
}

TEST_CASE("markClean records the saved revision and later edits dirty it again",
          "[editor_commands]") {
    CommandFixture f;
    f.commands.createComponent(descriptor("generator").create);
    const std::uint64_t revision = f.commands.revision();

    f.commands.markClean();
    REQUIRE_FALSE(f.commands.isDirty());
    REQUIRE(f.commands.revision() == revision);

    f.commands.markModified();
    REQUIRE(f.commands.isDirty());
    REQUIRE(f.commands.revision() > revision);
}

TEST_CASE("Rejected topology commands leave the revision untouched", "[editor_commands]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    f.commands.markClean();
    const std::uint64_t clean = f.commands.revision();

    // Input-to-output is not a valid link direction.
    REQUIRE_FALSE(f.commands.connect(amplifier->inputPinId(), generator->outputPinId()));
    REQUIRE_FALSE(f.commands.disconnect(987654));
    REQUIRE_FALSE(f.commands.removeComponent(987654));
    REQUIRE_FALSE(f.commands.removeProbePin(generator->outputPinId()));
    REQUIRE_FALSE(f.commands.removeGroup(987654));
    REQUIRE_FALSE(f.commands.renameGroup(987654, "missing"));
    REQUIRE_FALSE(f.commands.setGroupCollapsed(987654, true));
    REQUIRE(f.commands.revision() == clean);
    REQUIRE_FALSE(f.commands.isDirty());
    REQUIRE(f.components_changed == 2);
}

TEST_CASE("Accepted topology commands each advance the revision", "[editor_commands]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    std::uint64_t revision = f.commands.revision();
    const auto advanced = [&]() {
        const bool moved = f.commands.revision() > revision;
        revision = f.commands.revision();
        return moved;
    };

    const auto link = f.commands.connect(generator->outputPinId(), amplifier->inputPinId());
    REQUIRE(link.has_value());
    REQUIRE(advanced());
    REQUIRE(amplifier->node().inputs[0] == &generator->node().outputs[0]);

    // Probe add and remove are project edits (issue #204): they advance the revision.
    REQUIRE(f.commands.addProbePin(generator->outputPinId()));
    REQUIRE(advanced());
    REQUIRE(f.commands.removeProbePin(generator->outputPinId()));
    REQUIRE(advanced());

    const int group =
        f.commands.createGroup("Chain", {generator->graphNodeId(), amplifier->graphNodeId()});
    REQUIRE(group >= 0);
    REQUIRE(advanced());
    REQUIRE(f.commands.renameGroup(group, "Renamed"));
    REQUIRE(advanced());
    REQUIRE(f.commands.setGroupCollapsed(group, true));
    REQUIRE(advanced());

    // Selection is not project state.
    f.commands.selectGroup(group);
    REQUIRE_FALSE(advanced());

    REQUIRE(f.commands.removeGroup(group));
    REQUIRE(advanced());
    REQUIRE(f.commands.disconnect(*link));
    REQUIRE(advanced());
    REQUIRE(amplifier->node().inputs[0] == nullptr);
}

TEST_CASE("Removing a component notifies component-bound views before returning",
          "[editor_commands]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(f.commands.connect(generator->outputPinId(), amplifier->inputPinId()));
    const int seen_before = f.components_changed;

    // The hook must observe the post-removal registry, with surviving inputs
    // already rewired, so a view rebuilt from it can never bind a dead engine.
    std::size_t components_at_hook = 0;
    const Spectrum *amp_input_at_hook = &generator->node().outputs[0];
    f.commands.onComponentsChanged = [&]() {
        ++f.components_changed;
        components_at_hook = f.runtime.components().size();
        amp_input_at_hook = amplifier->node().inputs[0];
    };

    REQUIRE(f.commands.removeComponent(generator->graphNodeId()));
    REQUIRE(f.components_changed == seen_before + 1);
    REQUIRE(components_at_hook == 1);
    REQUIRE(amp_input_at_hook == nullptr);
}

TEST_CASE("componentsAdded adopts components created outside the command service",
          "[editor_commands]") {
    CommandFixture f;
    // e.g. ComponentLibrary::instantiate() creates through the runtime directly.
    f.runtime.createComponent(descriptor("amplifier").create);
    REQUIRE_FALSE(f.commands.isDirty());

    f.commands.componentsAdded();
    REQUIRE(f.commands.isDirty());
    REQUIRE(f.components_changed == 1);
}

TEST_CASE("addLibraryPart adds the part in one revision", "[editor_commands][agent]") {
    CommandFixture f;
    ComponentLibrary library;
    library.loadFile(zx60DefinitionPath());
    const auto definitions = library.all();
    REQUIRE(definitions.size() == 1);

    const std::uint64_t revision_before = f.commands.revision();
    const ComponentAddResult result = f.commands.addLibraryPart(library, *definitions.front());

    REQUIRE(result.component != nullptr);
    CHECK(result.params.status == ParamWriteStatus::Unchanged);
    CHECK(result.params.ok());
    CHECK(f.runtime.components().size() == 1);
    CHECK(f.commands.revision() == revision_before + 1);
    CHECK(f.components_changed == 1);

    bool found_part_number = false;
    for (const auto &node : f.runtime.graph().nodes()) {
        if (node.node_id == result.component->graphNodeId()) {
            CHECK(node.part_number == "ZX60-33LN+");
            found_part_number = true;
        }
    }
    CHECK(found_part_number);
}

TEST_CASE("Parameters given to addLibraryPart override the part's values",
          "[editor_commands][agent]") {
    CommandFixture f;
    ComponentLibrary library;
    library.loadFile(zx60DefinitionPath());
    const auto definitions = library.all();
    REQUIRE(definitions.size() == 1);

    const std::uint64_t revision_before = f.commands.revision();
    const nlohmann::ordered_json params = {{"gain_dB", 20}};
    const ComponentAddResult result =
        f.commands.addLibraryPart(library, *definitions.front(), params);

    REQUIRE(result.component != nullptr);
    CHECK(result.params.status == ParamWriteStatus::Applied);
    const nlohmann::json state = result.component->serialize();
    CHECK(state["gain_dB"].get<double>() == 20.0);
    CHECK(state["nf_dB"].get<double>() == 1.1);
    CHECK(f.commands.revision() == revision_before + 1);
    CHECK(f.components_changed == 1);
}

TEST_CASE("An add whose parameters are rejected leaves nothing behind",
          "[editor_commands][agent]") {
    CommandFixture f;
    const std::size_t component_count_before = f.runtime.components().size();
    const std::uint64_t revision_before = f.commands.revision();
    const int callbacks_before = f.components_changed;
    const nlohmann::ordered_json params = {{"nope", 1}};

    const ComponentAddResult result =
        f.commands.createComponentWithParams(descriptor("amplifier").create, params);

    CHECK(result.component == nullptr);
    CHECK(result.params.status == ParamWriteStatus::UnknownKey);
    CHECK(f.runtime.components().size() == component_count_before);
    CHECK(f.commands.revision() == revision_before);
    CHECK(f.components_changed == callbacks_before);
}

TEST_CASE("PFB view sync follows the registry and keeps surviving views' visibility",
          "[editor_commands][pfb_views]") {
    CircuitRuntime runtime;
    SessionState state;
    PFBViewManager views;
    const auto &pfb = descriptor("pfb");

    auto *first = runtime.createComponent(pfb.create);
    auto *second = runtime.createComponent(pfb.create);
    views.sync(runtime.components(), state);
    REQUIRE(views.size() == 2);

    // Toggle away from whatever the session file holds, so preservation is
    // distinguishable from a reload of the persisted value.
    const bool second_grid = !views.gridVisibility()[1];
    views.gridVisibility()[1] = second_grid;

    runtime.createComponent(pfb.create);
    views.sync(runtime.components(), state);
    REQUIRE(views.size() == 3);
    REQUIRE(views.gridVisibility()[1] == second_grid);

    REQUIRE(runtime.removeComponent(first->graphNodeId()));
    views.sync(runtime.components(), state);
    REQUIRE(views.size() == 2);
    // The second PFB is now first in registry order and kept its own flag.
    REQUIRE(views.gridVisibility()[0] == second_grid);
    (void)second;

    views.clear();
    REQUIRE(views.size() == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "App test commands share the editor's side effects", "[editor_commands][app]") {
    RfSimulatorApp app;
    REQUIRE_FALSE(app.isDirty());

    auto *pfb = app.testCreateComponent("pfb", 9001);
    REQUIRE(pfb != nullptr);
    REQUIRE(app.testPfbViewCount() == 1);
    REQUIRE(app.isDirty());

    // A component removal through the hook is a real edit after a save.
    const std::string path = tempProjectPath("remove");
    app.saveProject(path);
    REQUIRE_FALSE(app.isDirty());
    const std::uint64_t saved = app.projectRevision();

    REQUIRE(app.testRemoveComponent(pfb->graphNodeId()));
    REQUIRE(app.testPfbViewCount() == 0);
    REQUIRE(app.isDirty());
    REQUIRE(app.projectRevision() > saved);
    // A probe add or remove is a project edit too (issue #204), so it dirties the project.
    auto *generator = app.testCreateComponent("generator", 9002);
    REQUIRE(generator != nullptr);
    app.saveProject(path);
    REQUIRE_FALSE(app.isDirty());
    const int pin = generator->outputPinId();
    REQUIRE(app.testAddProbePin(pin));
    REQUIRE(app.testGraphEngine().probePins() == std::vector<int>{pin});
    REQUIRE(app.isDirty());
    app.saveProject(path);
    REQUIRE_FALSE(app.isDirty());
    // A refused duplicate add changes no project state.
    REQUIRE_FALSE(app.testAddProbePin(pin));
    REQUIRE_FALSE(app.isDirty());
    REQUIRE(app.testRemoveProbePin(pin));
    REQUIRE(app.testGraphEngine().probePins().empty());
    REQUIRE(app.isDirty());
    app.saveProject(path);
    REQUIRE_FALSE(app.isDirty());
    // A refused remove of an absent probe changes no project state.
    REQUIRE_FALSE(app.testRemoveProbePin(pin));
    REQUIRE_FALSE(app.isDirty());
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Graph management app wrappers follow the dirty contract",
                 "[editor_commands][app][graphs]") {
    RfSimulatorApp app;
    app.newProject();
    CHECK(app.addGraph("Spare"));
    CHECK(app.renameGraph(1, "Renamed"));
    CHECK(app.duplicateGraph(0, "Copy"));
    CHECK(app.isDirty()); // collection mutations are project edits

    // A pure switch never dirties the project and never claims a clean point.
    const auto saved_revision = app.projectRevision();
    CHECK(app.switchGraph(1));
    CHECK(app.projectRevision() == saved_revision);
    CHECK(app.isDirty());

    // Saving a multi-graph collection writes the v2 format (TRS-2 step 4).
    const std::string path = tempProjectPath("graphs_dirty");
    std::error_code ec;
    std::filesystem::remove(path, ec);
    CHECK(app.saveProject(path));
    CHECK(std::filesystem::exists(path, ec));
    {
        nlohmann::json file = project_file_test_support::readSavedDocument(path);
        CHECK(file.at("version") == 2);
        CHECK(file["graphs"].size() == 3);
        CHECK(file.at("active_graph") == 1);
    }

    // A v1-shaped file round-trips: the two deletions below bring the
    // collection back to one default-Main record.
    CHECK(app.deleteGraph(2));
    CHECK(app.deleteGraph(1)); // not the active one: no live work discarded
    CHECK(app.saveProject(path));
    CHECK_FALSE(app.isDirty());
    {
        nlohmann::json file = project_file_test_support::readSavedDocument(path);
        CHECK(file.at("version") == 1); // single default-Main record stays v1
        CHECK_FALSE(file.contains("graphs"));
    }
    // The collection is back to one record, active at 0: switching to it is
    // the already-active refusal, which leaves the clean state alone.
    CHECK_FALSE(app.switchGraph(0));
    CHECK_FALSE(app.isDirty());
    std::filesystem::remove(path, ec);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Switching a loaded multi-graph project clears undo",
                 "[editor_commands][app][graphs][switch]") {
    const std::string path = tempProjectPath("graphs_switch_undo");
    {
        RfSimulatorApp app;
        app.newProject();
        auto *generator = app.testCreateComponent("generator", 10101);
        REQUIRE(generator != nullptr);
        CHECK(app.addGraph("Spare"));
        REQUIRE(app.saveProject(path));
        REQUIRE_FALSE(app.isDirty());
    }
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(path));
        REQUIRE(app.componentCount() == 1);
        REQUIRE(app.testEditorCommands().canUndo() == false);

        // Edits inside the live graph are undoable there...
        auto *amplifier = app.testCreateComponent("amplifier", 10102);
        REQUIRE(amplifier != nullptr);
        REQUIRE(app.testEditorCommands().canUndo());
        // ...and switching to the stored record starts the history over, like
        // New and a project load. The amplifier was added on Main, so the
        // capture keeps it in Main's record and switching back restores both.
        REQUIRE(app.switchGraph(1));
        CHECK_FALSE(app.testEditorCommands().canUndo());
        CHECK(app.componentCount() == 0); // the Spare record was empty
        REQUIRE(app.switchGraph(0));
        CHECK_FALSE(app.testEditorCommands().canUndo());
        CHECK(app.componentCount() == 2);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Deleting the active graph discards its live work",
                 "[editor_commands][app][graphs]") {
    RfSimulatorApp app;
    app.newProject();
    auto *generator = app.testCreateComponent("generator", 10101);
    REQUIRE(generator != nullptr);
    CHECK(app.addGraph("Spare"));
    CHECK(app.renameGraph(1, "Renamed"));
    const nlohmann::json renamed_state =
        app.testProjectSerializer().graphCollection().graphs[1].state;
    const auto epoch_before = app.testProjectEpoch();

    // Deleting the active record activates the next one; the discarded work
    // must not leak into the surviving records and the app-level follow-ups
    // run like a switch (history cleared, selection cleared, epoch bumped).
    CHECK(app.deleteGraph(0));
    CHECK(app.componentCount() == 0); // the next record was empty: live work is gone
    CHECK_FALSE(app.testEditorCommands().canUndo());
    CHECK(app.testProjectEpoch() == epoch_before + 1); // the switch follow-ups ran
    const GraphCollection &collection = app.testProjectSerializer().graphCollection();
    CHECK(collection.active == 0);
    CHECK(collection.graphs[0].name == "Renamed");
    CHECK(collection.graphs[0].state == renamed_state); // no discarded work leaked in
    std::error_code ec;
    std::filesystem::remove(tempProjectPath("graphs_dirty"), ec);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Project load and New rebuild PFB views from the circuit",
                 "[editor_commands][app]") {
    const std::string path = tempProjectPath("pfb_views");
    {
        RfSimulatorApp app;
        REQUIRE(app.testCreateComponent("pfb", 9101) != nullptr);
        REQUIRE(app.testCreateComponent("pfb", 9102) != nullptr);
        app.saveProject(path);
        REQUIRE_FALSE(app.isDirty());
    }
    {
        RfSimulatorApp app;
        REQUIRE(app.testPfbViewCount() == 0);
        app.loadProject(path);
        REQUIRE_FALSE(app.isDirty());
        REQUIRE(app.testPfbViewCount() == 2);

        app.newProject();
        REQUIRE(app.testPfbViewCount() == 0);
        REQUIRE_FALSE(app.isDirty());
    }
    std::filesystem::remove(path);
}

namespace {

// Stands in for the widget's imnodes positions: the command reads and writes through the hooks.
struct PositionStore {
    std::map<int, LayoutPoint> positions;
    // Number of writes that throw before they store, so a test can fail one undo/redo step once.
    int fail_next_writes = 0;

    void attach(EditorCommands &commands) {
        commands.readNodePosition = [this](int node_id) { return positions[node_id]; };
        commands.writeNodePosition = [this](int node_id, LayoutPoint position) {
            if (fail_next_writes-- > 0)
                throw std::runtime_error("position write failed");
            positions[node_id] = position;
        };
        // Pan is zero here, so a node's editor position is its grid position.
        commands.readNodeGridPosition = [this](int node_id) { return positions[node_id]; };
        commands.writeNodeGridPosition = [this](int node_id, LayoutPoint grid_position) {
            if (fail_next_writes-- > 0)
                throw std::runtime_error("position write failed");
            positions[node_id] = grid_position;
        };
    }

    bool at(int node_id, float x, float y) const {
        const auto it = positions.find(node_id);
        return it != positions.end() && it->second.x == x && it->second.y == y;
    }
};

} // namespace

TEST_CASE("moveNodes places every listed node as one revision and one-step undo restores them",
          "[editor_commands][layout]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int a = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    store.positions[a] = LayoutPoint{10.0f, 20.0f};
    store.positions[b] = LayoutPoint{300.0f, 40.0f};

    const std::uint64_t before = f.commands.revision();
    const std::size_t records_before = f.commands.undoCount();
    REQUIRE(f.commands.moveNodes({{a, {50.0f, 20.0f}}, {b, {50.0f, 40.0f}}}).empty());
    REQUIRE(store.at(a, 50.0f, 20.0f));
    REQUIRE(store.at(b, 50.0f, 40.0f));
    REQUIRE(f.commands.revision() == before + 1);
    REQUIRE(f.commands.undoCount() == records_before + 1);
    REQUIRE(f.commands.canUndo());
    REQUIRE(f.commands.undoLabel() == "Arrange nodes");

    REQUIRE(f.commands.undo());
    REQUIRE(store.at(a, 10.0f, 20.0f));
    REQUIRE(store.at(b, 300.0f, 40.0f));
    REQUIRE(f.commands.revision() == before + 2);

    // Undo is one step: the layout record is consumed, and the earlier component adds are next.
    REQUIRE(f.commands.undoCount() == records_before);
    REQUIRE(f.commands.undoLabel() != "Arrange nodes");
    REQUIRE(f.commands.redoLabel() == "Arrange nodes");

    REQUIRE(f.commands.redo());
    REQUIRE(store.at(a, 50.0f, 20.0f));
    REQUIRE(store.at(b, 50.0f, 40.0f));
    REQUIRE(f.commands.undoLabel() == "Arrange nodes");
}

TEST_CASE("moveNodes refuses a node inside a collapsed subcircuit and changes nothing",
          "[editor_commands][layout]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int a = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    store.positions[a] = LayoutPoint{10.0f, 20.0f};
    store.positions[b] = LayoutPoint{300.0f, 40.0f};
    const int group = f.commands.createGroup("Front end", {a, b});
    REQUIRE(group != -1);
    REQUIRE(f.commands.setGroupCollapsed(group, true));
    const std::uint64_t revision = f.commands.revision();
    const std::size_t records = f.commands.undoCount();

    const std::string error = f.commands.moveNodes({{a, {99.0f, 99.0f}}, {b, {99.0f, 40.0f}}});
    REQUIRE_FALSE(error.empty());
    REQUIRE(error.find("Front end") != std::string::npos);
    REQUIRE(store.at(a, 10.0f, 20.0f));
    REQUIRE(store.at(b, 300.0f, 40.0f));
    REQUIRE(f.commands.revision() == revision);
    REQUIRE(f.commands.undoCount() == records);
}

TEST_CASE("a layout that moves nothing leaves the revision and the undo record alone",
          "[editor_commands][layout]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int a = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    store.positions[a] = LayoutPoint{10.0f, 20.0f};
    store.positions[b] = LayoutPoint{300.0f, 40.0f};
    REQUIRE(f.commands.moveNodes({{a, {50.0f, 20.0f}}, {b, {50.0f, 40.0f}}}).empty());
    const std::uint64_t revision = f.commands.revision();
    const std::size_t records = f.commands.undoCount();

    SECTION("the earlier layout stays undoable and the no-op adds no record") {
        REQUIRE(f.commands.moveNodes({{a, {50.0f, 20.0f}}, {b, {50.0f, 40.0f}}}).empty());
        REQUIRE(f.commands.revision() == revision);
        REQUIRE(f.commands.undoCount() == records);
        REQUIRE(f.commands.undoLabel() == "Arrange nodes");
        REQUIRE(f.commands.undo());
        REQUIRE(store.at(a, 10.0f, 20.0f));
        REQUIRE(store.at(b, 300.0f, 40.0f));
    }

    SECTION("a no-op layout from an empty history leaves nothing to undo") {
        f.commands.clearHistory();
        REQUIRE_FALSE(f.commands.canUndo());

        REQUIRE(f.commands.moveNodes({{a, {50.0f, 20.0f}}, {b, {50.0f, 40.0f}}}).empty());
        REQUIRE(f.commands.revision() == revision);
        REQUIRE_FALSE(f.commands.canUndo());
    }
}

TEST_CASE("a later project edit is undone before the layout", "[editor_commands][layout]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int a = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    store.positions[a] = LayoutPoint{10.0f, 20.0f};
    store.positions[b] = LayoutPoint{300.0f, 40.0f};
    REQUIRE(f.commands.moveNodes({{a, {50.0f, 20.0f}}, {b, {50.0f, 40.0f}}}).empty());

    auto *later = f.commands.createComponent(descriptor("generator").create);
    REQUIRE(later != nullptr);
    const int later_node = later->graphNodeId();

    REQUIRE(f.commands.undo());
    REQUIRE(f.commands.undoLabel() == "Arrange nodes");
    REQUIRE(f.runtime.components().size() == 2);
    bool later_present = false;
    for (const GraphNode &node : f.runtime.graph().nodes())
        later_present = later_present || node.node_id == later_node;
    REQUIRE_FALSE(later_present);
    REQUIRE(store.at(a, 50.0f, 20.0f));

    REQUIRE(f.commands.undo());
    REQUIRE(store.at(a, 10.0f, 20.0f));
    REQUIRE(store.at(b, 300.0f, 40.0f));
}

TEST_CASE("moveNodes refuses a list that names the same node twice", "[editor_commands][layout]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int a = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    store.positions[a] = LayoutPoint{10.0f, 20.0f};
    const std::uint64_t revision = f.commands.revision();

    REQUIRE_FALSE(f.commands.moveNodes({{a, {50.0f, 20.0f}}, {a, {60.0f, 20.0f}}}).empty());
    REQUIRE(store.at(a, 10.0f, 20.0f));
    REQUIRE(f.commands.revision() == revision);
}

namespace {

// Selects exactly `ids` in the widget's ImNodes context, as a box or Ctrl-click selection does.
void selectNodes(NodeGraphWidget &widget, const std::vector<int> &ids) {
    ImNodes::EditorContextSet(widget.context());
    ImNodes::ClearNodeSelection();
    for (int id : ids)
        ImNodes::SelectNode(id);
}

// Draws one headless frame of the node editor, as the app does on each update.
void drawFrame(NodeGraphWidget &widget) {
    ImGui::NewFrame();
    bool open = true;
    widget.draw("Node Editor", &open);
    ImGui::EndFrame();
}

// Draws one headless frame with a Delete key state and either the Node Editor or another
// window owning focus, so tests can tell a canvas shortcut from a global one.
void drawFrameFocusing(NodeGraphWidget &widget, bool focus_editor, bool delete_down) {
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, delete_down);
    ImGui::NewFrame();
    if (focus_editor)
        ImGui::SetNextWindowFocus();
    bool open = true;
    widget.draw("Node Editor", &open);
    if (!focus_editor) {
        ImGui::SetNextWindowFocus();
        ImGui::Begin("Other");
        ImGui::End();
    }
    ImGui::EndFrame();
    ImGui::Render();
}

// Draws one headless frame in which a text field in another window takes the keyboard, so the
// next frame starts with io.WantTextInput set.
void drawFrameActivatingTextInput() {
    static char name_buffer[32] = "field";
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
    ImGui::NewFrame();
    ImGui::SetNextWindowFocus();
    ImGui::Begin("Other");
    ImGui::SetKeyboardFocusHere();
    ImGui::InputText("Name", name_buffer, sizeof(name_buffer));
    ImGui::End();
    ImGui::EndFrame();
    ImGui::Render();
}

// Draws one headless frame in which Delete is down, a text field still holds the keyboard
// (ImGui publishes io.WantTextInput at frame start), and the Node Editor takes focus. A
// canvas-hosted Name field and the Delete that follows it arrive in exactly this order.
void drawFrameTakingFocusFromTextInput(NodeGraphWidget &widget) {
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
    ImGui::NewFrame();
    REQUIRE(ImGui::GetIO().WantTextInput);
    ImGui::SetNextWindowFocus();
    bool open = true;
    widget.draw("Node Editor", &open);
    ImGui::EndFrame();
    ImGui::Render();
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Node editor align moves the selected nodes and one-step undo restores them",
                 "[editor_commands][app][layout]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9201)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9202)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(100.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(300.0f, 60.0f));
    selectNodes(widget, {a, b});

    widget.alignSelection(AlignMode::Top);
    REQUIRE(widget.layoutMessage().empty());
    REQUIRE(widget.editorPositionForSave(a).y == 40.0f);
    REQUIRE(widget.editorPositionForSave(b).y == 40.0f);
    REQUIRE(widget.editorPositionForSave(b).x == 300.0f);
    REQUIRE(app.testEditorCommands().undoLabel() == "Arrange nodes");

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(widget.editorPositionForSave(a).y == 40.0f);
    REQUIRE(widget.editorPositionForSave(b).y == 60.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Node editor refuses align when a collapsed member is still selected after frames",
                 "[editor_commands][app][layout]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9301)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9302)->graphNodeId();
    const int c = app.testCreateComponent("generator", 9303)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(100.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(300.0f, 60.0f));
    widget.setNodeEditorSpacePosition(c, ImVec2(500.0f, 80.0f));
    drawFrame(widget);
    selectNodes(widget, {a, b, c});
    const int group = app.testCreateGroup("Front end", {a, b});
    REQUIRE(group != -1);
    REQUIRE(app.testSetGroupCollapsed(group, true));
    // The first frame after the collapse drops the hidden members from ImNodes; later frames
    // must still name the subcircuit.
    drawFrame(widget);
    drawFrame(widget);

    // Only C is a live entry, so the Align entries must not count the two stale ones.
    REQUIRE(widget.layoutSelectionCount() == 1);
    const std::size_t records = app.testEditorCommands().undoCount();
    widget.alignSelection(AlignMode::Top);
    REQUIRE(widget.layoutMessage().find("\"Front end\"") != std::string::npos);
    REQUIRE(widget.layoutMessage().find("no longer") == std::string::npos);
    REQUIRE(widget.editorPositionForSave(c).y == 80.0f);
    REQUIRE(app.testEditorCommands().undoCount() == records);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Node editor refuses align for a collapsed member before any frame is drawn",
                 "[editor_commands][app][layout]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9311)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9312)->graphNodeId();
    const int c = app.testCreateComponent("generator", 9313)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(100.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(300.0f, 60.0f));
    widget.setNodeEditorSpacePosition(c, ImVec2(500.0f, 80.0f));
    selectNodes(widget, {a, b, c});
    const int group = app.testCreateGroup("Front end", {a, b});
    REQUIRE(group != -1);
    REQUIRE(app.testSetGroupCollapsed(group, true));

    const std::size_t records = app.testEditorCommands().undoCount();
    widget.alignSelection(AlignMode::Top);
    REQUIRE(widget.layoutMessage().find("\"Front end\"") != std::string::npos);
    REQUIRE(widget.editorPositionForSave(c).y == 80.0f);
    REQUIRE(app.testEditorCommands().undoCount() == records);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Node editor refuses align when a collapsed subcircuit block is selected",
                 "[editor_commands][app][layout]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9321)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9322)->graphNodeId();
    const int c = app.testCreateComponent("generator", 9323)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(100.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(300.0f, 60.0f));
    widget.setNodeEditorSpacePosition(c, ImVec2(500.0f, 80.0f));
    const int group = app.testCreateGroup("Front end", {a, b});
    REQUIRE(group != -1);
    REQUIRE(app.testSetGroupCollapsed(group, true));
    drawFrame(widget); // draws the collapsed block
    selectNodes(widget, {group, c});

    widget.alignSelection(AlignMode::Top);
    REQUIRE(widget.layoutMessage().find("collapsed subcircuit \"Front end\"") != std::string::npos);
    REQUIRE(widget.editorPositionForSave(c).y == 80.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Expanding a selected subcircuit leaves stale entries that do not refuse layout",
                 "[editor_commands][app][layout]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9331)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9332)->graphNodeId();
    const int c = app.testCreateComponent("generator", 9333)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(100.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(300.0f, 60.0f));
    widget.setNodeEditorSpacePosition(c, ImVec2(500.0f, 80.0f));
    drawFrame(widget);
    const int group = app.testCreateGroup("Front end", {a, b});
    REQUIRE(group != -1);
    REQUIRE(app.testSetGroupCollapsed(group, true));
    drawFrame(widget);
    selectNodes(widget, {group});
    drawFrame(widget);
    // Expanding drops the block from ImNodes, leaving a stale entry in the selection.
    REQUIRE(app.testSetGroupCollapsed(group, false));
    drawFrame(widget);

    // Select the expanded members without clearing, so the stale block entry stays in ImNodes.
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SelectNode(a);
    ImNodes::SelectNode(b);
    REQUIRE(widget.layoutSelectionCount() == 2);
    widget.alignSelection(AlignMode::Top);
    REQUIRE(widget.layoutMessage().empty());
    REQUIRE(widget.editorPositionForSave(a).y == 40.0f);
    REQUIRE(widget.editorPositionForSave(b).y == 40.0f);
    REQUIRE(widget.editorPositionForSave(c).y == 80.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands, "New project drops the layout undo record",
                 "[editor_commands][app][layout]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9401)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9402)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(100.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(300.0f, 60.0f));
    selectNodes(widget, {a, b});
    widget.alignSelection(AlignMode::Top);
    REQUIRE(app.testEditorCommands().undoLabel() == "Arrange nodes");
    REQUIRE(app.testEditorCommands().canUndo());

    app.newProject();
    REQUIRE_FALSE(app.testEditorCommands().canUndo());
    REQUIRE(app.testEditorCommands().undoCount() == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Grid snapping is off by default and the widget toggle sets it",
                 "[editor_commands][app][grid]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9501)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(101.0f, 43.0f));
    const auto snapFlagSet = []() {
        return (ImNodes::GetStyle().Flags & ImNodesStyleFlags_GridSnapping) != 0;
    };

    drawFrame(widget);
    REQUIRE_FALSE(widget.gridSnapping());
    REQUIRE_FALSE(snapFlagSet());

    widget.setGridSnapping(true);
    drawFrame(widget);
    REQUIRE(snapFlagSet());

    widget.setGridSnapping(false);
    drawFrame(widget);
    REQUIRE_FALSE(snapFlagSet());
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Snap selection to grid rounds each selected node onto the grid",
                 "[editor_commands][app][grid]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9511)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9512)->graphNodeId();
    const int c = app.testCreateComponent("generator", 9513)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(101.0f, 43.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(305.0f, 61.0f));
    widget.setNodeEditorSpacePosition(c, ImVec2(101.0f, 43.0f));
    ImNodes::EditorContextSet(widget.context());
    ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
    selectNodes(widget, {a, b});
    const std::uint64_t revision = app.projectRevision();

    widget.snapSelectionToGrid();

    REQUIRE(widget.layoutMessage().empty());
    REQUIRE(widget.editorPositionForSave(a).x == 96.0f);
    REQUIRE(widget.editorPositionForSave(a).y == 48.0f);
    REQUIRE(widget.editorPositionForSave(b).x == 312.0f);
    REQUIRE(widget.editorPositionForSave(b).y == 72.0f);
    REQUIRE(widget.editorPositionForSave(c).x == 101.0f);
    REQUIRE(widget.editorPositionForSave(c).y == 43.0f);
    REQUIRE(app.projectRevision() != revision);
    // The command restores the drag-snap bit it borrowed, so the toggle stays off.
    REQUIRE_FALSE(widget.gridSnapping());
    REQUIRE((ImNodes::GetStyle().Flags & ImNodesStyleFlags_GridSnapping) == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Snap selection to grid on an already snapped selection changes nothing",
                 "[editor_commands][app][grid]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9521)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9522)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(96.0f, 48.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(312.0f, 72.0f));
    widget.setGridSnapping(true);
    drawFrame(widget);
    selectNodes(widget, {a, b});
    const std::uint64_t revision = app.projectRevision();

    widget.snapSelectionToGrid();

    REQUIRE(app.projectRevision() == revision);
    REQUIRE(widget.editorPositionForSave(a).x == 96.0f);
    REQUIRE(widget.editorPositionForSave(b).y == 72.0f);
    REQUIRE(widget.gridSnapping());
    REQUIRE((ImNodes::GetStyle().Flags & ImNodesStyleFlags_GridSnapping) != 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Snap selection to grid refuses a selected collapsed subcircuit",
                 "[editor_commands][app][grid]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9531)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9532)->graphNodeId();
    const int c = app.testCreateComponent("generator", 9533)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(101.0f, 43.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(305.0f, 61.0f));
    widget.setNodeEditorSpacePosition(c, ImVec2(101.0f, 43.0f));
    const int group = app.testCreateGroup("Front end", {a, b});
    REQUIRE(group != -1);
    REQUIRE(app.testSetGroupCollapsed(group, true));
    drawFrame(widget); // draws the collapsed block
    selectNodes(widget, {group, c});
    const std::uint64_t revision = app.projectRevision();

    widget.snapSelectionToGrid();

    REQUIRE(widget.layoutMessage().find("collapsed subcircuit \"Front end\"") != std::string::npos);
    REQUIRE(widget.editorPositionForSave(c).x == 101.0f);
    REQUIRE(app.projectRevision() == revision);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Delete removes the selection only while the Node Editor is focused",
                 "[editor_commands][app][delete]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int node = app.testCreateComponent("amplifier", 9701)->graphNodeId();
    // Registers the node in the ImNodes pool, which a selection needs before the first draw.
    widget.setNodeEditorSpacePosition(node, ImVec2(100.0f, 40.0f));
    const size_t before = app.componentCount();
    selectNodes(widget, {node});

    // Another window owns focus: Delete must not reach the canvas.
    drawFrameFocusing(widget, /*focus_editor=*/false, /*delete_down=*/false);
    drawFrameFocusing(widget, false, true);
    CHECK(app.componentCount() == before);

    // The Node Editor owns focus: Delete removes the selection.
    drawFrameFocusing(widget, true, false);
    drawFrameFocusing(widget, true, true);
    CHECK(app.componentCount() == before - 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Delete is ignored while a text field owns the keyboard",
                 "[editor_commands][app][delete]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int node = app.testCreateComponent("amplifier", 9711)->graphNodeId();
    // Registers the node in the ImNodes pool, which a selection needs before the first draw.
    widget.setNodeEditorSpacePosition(node, ImVec2(100.0f, 40.0f));
    const size_t before = app.componentCount();
    selectNodes(widget, {node});

    // The field holds the keyboard when the canvas takes focus and Delete arrives. The first
    // frame requests the field's focus, the second activates it, so the third starts with
    // io.WantTextInput set.
    drawFrameActivatingTextInput();
    drawFrameActivatingTextInput();
    drawFrameTakingFocusFromTextInput(widget);
    CHECK(app.componentCount() == before);
}

namespace {

const GraphNode *findNode(const CircuitRuntime &runtime, int node_id) {
    for (const GraphNode &node : runtime.graph().nodes()) {
        if (node.node_id == node_id)
            return &node;
    }
    return nullptr;
}

std::vector<int> nodePins(const CircuitRuntime &runtime, int node_id, bool outputs) {
    const GraphNode *node = findNode(runtime, node_id);
    return node ? (outputs ? node->output_pin_ids : node->input_pin_ids) : std::vector<int>{};
}

bool hasLink(const CircuitRuntime &runtime, int start_pin, int end_pin) {
    for (const GraphLink &link : runtime.graph().links()) {
        if (link.start_pin_id == start_pin && link.end_pin_id == end_pin)
            return true;
    }
    return false;
}

double gainOf(const CircuitRuntime &runtime, int node_id) {
    const IComponentEngine *component = runtime.components().find(node_id);
    REQUIRE(component != nullptr);
    return component->serialize().at("gain_dB").get<double>();
}

} // namespace

TEST_CASE("Undo and redo a component add", "[editor_commands][undo]") {
    CommandFixture f;
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(amplifier != nullptr);
    const int component_id = amplifier->id();
    const int node_id = amplifier->graphNodeId();
    const int input_pin = amplifier->inputPinId();
    const int output_pin = amplifier->outputPinId();
    REQUIRE(f.commands.undoLabel() == "Add Amplifier " + std::to_string(component_id));

    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.components().size() == 0);
    REQUIRE(findNode(f.runtime, node_id) == nullptr);
    REQUIRE(f.commands.canRedo());
    REQUIRE(f.commands.redoLabel() == "Add Amplifier " + std::to_string(component_id));

    REQUIRE(f.commands.redo());
    const IComponentEngine *restored = f.runtime.components().find(node_id);
    REQUIRE(restored != nullptr);
    CHECK(restored->id() == component_id);
    CHECK(restored->graphNodeId() == node_id);
    CHECK(restored->inputPinId() == input_pin);
    CHECK(restored->outputPinId() == output_pin);
    CHECK(f.runtime.components().size() == 1);
}

TEST_CASE("Undoing a removal restores ids, links, probes, groups and position",
          "[editor_commands][undo]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    auto *mixer = f.commands.createComponent(descriptor("mixer").create);
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    REQUIRE(mixer != nullptr);

    const int amplifier_id = amplifier->id();
    const int amplifier_node = amplifier->graphNodeId();
    const std::vector<int> inputs = nodePins(f.runtime, amplifier_node, false);
    const std::vector<int> outputs = nodePins(f.runtime, amplifier_node, true);
    const int generator_output = generator->outputPinId();
    const int mixer_input = nodePins(f.runtime, mixer->graphNodeId(), false).front();
    REQUIRE(f.commands.connect(generator_output, inputs.front()).has_value());
    REQUIRE(f.commands.connect(outputs.front(), mixer_input).has_value());
    REQUIRE(f.commands.addProbePin(outputs.front()));
    const int group = f.commands.createGroup("Chain", {generator->graphNodeId(), amplifier_node});
    REQUIRE(group != -1);
    store.positions[amplifier_node] = LayoutPoint{240.0f, 96.0f};
    const std::vector<int> probes_before = f.runtime.graph().probePins();

    REQUIRE(f.commands.removeComponent(amplifier_node));
    REQUIRE(f.commands.undoLabel() == "Remove Amplifier " + std::to_string(amplifier_id));
    REQUIRE(findNode(f.runtime, amplifier_node) == nullptr);
    REQUIRE(f.runtime.graph().groupById(group) == nullptr);

    REQUIRE(f.commands.undo());
    const IComponentEngine *restored = f.runtime.components().find(amplifier_node);
    REQUIRE(restored != nullptr);
    CHECK(restored->id() == amplifier_id);
    CHECK(restored->graphNodeId() == amplifier_node);
    CHECK(nodePins(f.runtime, amplifier_node, false) == inputs);
    CHECK(nodePins(f.runtime, amplifier_node, true) == outputs);
    CHECK(hasLink(f.runtime, generator_output, inputs.front()));
    CHECK(hasLink(f.runtime, outputs.front(), mixer_input));
    CHECK(f.runtime.graph().probePins() == probes_before);
    const Group *restored_group = f.runtime.graph().groupById(group);
    REQUIRE(restored_group != nullptr);
    CHECK(restored_group->member_node_ids ==
          std::vector<int>{generator->graphNodeId(), amplifier_node});
    CHECK(store.at(amplifier_node, 240.0f, 96.0f));

    REQUIRE(f.commands.redo());
    CHECK(findNode(f.runtime, amplifier_node) == nullptr);
    CHECK(f.runtime.graph().groupById(group) == nullptr);
    CHECK(f.runtime.graph().links().empty());
}

TEST_CASE("Undo and redo connect and disconnect", "[editor_commands][undo]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    const int output = generator->outputPinId();
    const int input = amplifier->inputPinId();

    REQUIRE(f.commands.connect(output, input).has_value());
    REQUIRE(f.commands.undoLabel() == "Connect");
    REQUIRE(f.runtime.graph().links().size() == 1);

    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.graph().links().empty());
    REQUIRE(amplifier->node().inputs[0] == nullptr);

    REQUIRE(f.commands.redo());
    REQUIRE(f.runtime.graph().links().size() == 1);
    REQUIRE(hasLink(f.runtime, output, input));
    REQUIRE(amplifier->node().inputs[0] == &generator->node().outputs[0]);

    // Redo created a fresh link id, so read the live one before disconnecting.
    const int link_id = f.runtime.graph().links().front().link_id;
    REQUIRE(f.commands.disconnect(link_id));
    REQUIRE(f.commands.undoLabel() == "Disconnect");
    REQUIRE(f.runtime.graph().links().empty());

    REQUIRE(f.commands.undo());
    REQUIRE(hasLink(f.runtime, output, input));
    REQUIRE(amplifier->node().inputs[0] == &generator->node().outputs[0]);
    REQUIRE(f.commands.redo());
    REQUIRE(f.runtime.graph().links().empty());
}

TEST_CASE("Undo a parameter edit restores the serialized state", "[editor_commands][undo]") {
    CommandFixture f;
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    const int node_id = amplifier->graphNodeId();
    REQUIRE(gainOf(f.runtime, node_id) == 0.0);

    REQUIRE(f.commands.setComponentParams(node_id, {{"gain_dB", 15.0}}).status ==
            ParamWriteStatus::Applied);
    REQUIRE(gainOf(f.runtime, node_id) == 15.0);
    REQUIRE(f.commands.undoLabel() == "Edit Amplifier " + std::to_string(amplifier->id()));

    REQUIRE(f.commands.undo());
    REQUIRE(gainOf(f.runtime, node_id) == 0.0);
}
TEST_CASE("RX role change refuses a linked non-generator source", "[editor_commands][antenna]") {
    CommandFixture f;
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    auto *antenna = f.commands.createComponent(descriptor("antenna").create);
    REQUIRE(amplifier);
    REQUIRE(antenna);
    REQUIRE(f.commands.connect(amplifier->outputPinId(), antenna->inputPinId()).has_value());
    f.runtime.update(0.0);
    const std::uint64_t revision = f.commands.revision();
    nlohmann::ordered_json params = nlohmann::ordered_json::object();
    params["role"] = "RX";

    const ParamWriteResult refused = f.commands.setComponentParams(antenna->graphNodeId(), params);
    CHECK(refused.status == ParamWriteStatus::TypeMismatch);
    CHECK(refused.path == "role");
    CHECK(refused.expected.find("generator") != std::string::npos);
    CHECK(antenna->antennaRole() == 0);
    CHECK(f.commands.revision() == revision);
    REQUIRE(f.runtime.graph().links().size() == 1);
    CHECK(antenna->node().inputs[0] == &amplifier->node().outputs[0]);
}

TEST_CASE("RX role change keeps a generator connection undoable", "[editor_commands][antenna]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *antenna = f.commands.createComponent(descriptor("antenna").create);
    REQUIRE(generator);
    REQUIRE(antenna);
    REQUIRE(f.commands.connect(generator->outputPinId(), antenna->inputPinId()).has_value());

    nlohmann::ordered_json params = nlohmann::ordered_json::object();
    params["role"] = 1;
    REQUIRE(f.commands.setComponentParams(antenna->graphNodeId(), params).status ==
            ParamWriteStatus::Applied);
    REQUIRE(antenna->antennaRole() == 1);
    f.runtime.update(0.0);
    CHECK(antenna->node().inputs[0] == &generator->node().outputs[0]);

    REQUIRE(f.commands.undo());
    CHECK(antenna->antennaRole() == 0);
    REQUIRE(f.commands.redo());
    CHECK(antenna->antennaRole() == 1);
    f.runtime.update(0.0);
    CHECK(antenna->node().inputs[0] == &generator->node().outputs[0]);
}

TEST_CASE("RX role change accepts a linked TX antenna source", "[editor_commands][antenna]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *tx = f.commands.createComponent(descriptor("antenna").create);
    auto *rx = f.commands.createComponent(descriptor("antenna").create);
    REQUIRE(generator);
    REQUIRE(tx);
    REQUIRE(rx);
    REQUIRE(f.commands.connect(generator->outputPinId(), tx->inputPinId()).has_value());
    REQUIRE(f.commands.connect(tx->outputPinId(), rx->inputPinId()).has_value());

    nlohmann::ordered_json params = nlohmann::ordered_json::object();
    params["role"] = "RX";
    REQUIRE(f.commands.setComponentParams(rx->graphNodeId(), params).status ==
            ParamWriteStatus::Applied);
    REQUIRE(rx->antennaRole() == 1);
    f.runtime.update(0.0);
    CHECK(rx->node().inputs[0] == &tx->node().outputs[0]);

    REQUIRE(f.commands.undo());
    CHECK(rx->antennaRole() == 0);
    REQUIRE(f.commands.redo());
    CHECK(rx->antennaRole() == 1);
    f.runtime.update(0.0);
    CHECK(rx->node().inputs[0] == &tx->node().outputs[0]);
}

TEST_CASE("RX role change refuses an antenna that already feeds an RX antenna",
          "[editor_commands][antenna]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *tx = f.commands.createComponent(descriptor("antenna").create);
    auto *rx = f.commands.createComponent(descriptor("antenna").create);
    REQUIRE(generator);
    REQUIRE(tx);
    REQUIRE(rx);
    REQUIRE(static_cast<AntennaEngine *>(rx)->setRole(AntennaEngine::Role::Rx));
    REQUIRE(f.commands.connect(generator->outputPinId(), tx->inputPinId()).has_value());
    REQUIRE(f.commands.connect(tx->outputPinId(), rx->inputPinId()).has_value());
    f.runtime.update(0.0);
    const std::uint64_t revision = f.commands.revision();

    nlohmann::ordered_json params = nlohmann::ordered_json::object();
    params["role"] = "RX";
    const ParamWriteResult refused = f.commands.setComponentParams(tx->graphNodeId(), params);
    CHECK(refused.status == ParamWriteStatus::TypeMismatch);
    CHECK(refused.path == "role");
    CHECK(refused.expected.find("RX antenna") != std::string::npos);
    CHECK(tx->antennaRole() == 0);
    CHECK(f.commands.revision() == revision);
    REQUIRE(f.runtime.graph().links().size() == 2);
    f.runtime.update(0.0);
    CHECK(tx->node().inputs[0] == &generator->node().outputs[0]);
    CHECK(rx->node().inputs[0] == &tx->node().outputs[0]);
}

TEST_CASE("Undo and redo probe add and remove keep slot order", "[editor_commands][undo]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    const int first = generator->outputPinId();
    const int second = amplifier->outputPinId();

    REQUIRE(f.commands.addProbePin(first));
    REQUIRE(f.commands.addProbePin(second));
    REQUIRE(f.commands.undoLabel() == "Add probe");
    REQUIRE(f.runtime.graph().probePins() == std::vector<int>{first, second});

    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.graph().probePins() == std::vector<int>{first});
    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.graph().probePins().empty());

    REQUIRE(f.commands.redo());
    REQUIRE(f.commands.redo());
    REQUIRE(f.runtime.graph().probePins() == std::vector<int>{first, second});

    // Removing the first probe leaves the second in slot 0; undo restores both slots.
    REQUIRE(f.commands.removeProbePin(first));
    REQUIRE(f.commands.undoLabel() == "Remove probe");
    REQUIRE(f.runtime.graph().probePins() == std::vector<int>{second});
    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.graph().probePins() == std::vector<int>{first, second});
    REQUIRE(f.commands.redo());
    REQUIRE(f.runtime.graph().probePins() == std::vector<int>{second});
}

TEST_CASE("Undo group create, rename, collapse and remove", "[editor_commands][undo]") {
    CommandFixture f;
    const int a = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    const int group = f.commands.createGroup("Chain", {a, b});
    REQUIRE(group != -1);
    REQUIRE(f.commands.undoLabel() == "Create group Chain");
    REQUIRE(f.commands.renameGroup(group, "Front end"));
    REQUIRE(f.commands.undoLabel() == "Rename group");
    REQUIRE(f.commands.setGroupCollapsed(group, false));
    REQUIRE(f.commands.undoLabel() == "Expand group");
    REQUIRE(f.commands.removeGroup(group));
    REQUIRE(f.commands.undoLabel() == "Remove group Front end");
    REQUIRE(f.runtime.graph().groupById(group) == nullptr);

    REQUIRE(f.commands.undo());
    const Group *restored = f.runtime.graph().groupById(group);
    REQUIRE(restored != nullptr);
    CHECK(restored->name == "Front end");
    CHECK(restored->member_node_ids == std::vector<int>{a, b});
    CHECK_FALSE(restored->collapsed);

    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.graph().groupById(group) != nullptr);
    CHECK(f.runtime.graph().isGroupCollapsed(group));

    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.graph().groupById(group) != nullptr);
    CHECK(f.runtime.graph().groupById(group)->name == "Chain");

    REQUIRE(f.commands.undo());
    CHECK(f.runtime.graph().groupById(group) == nullptr);
}

TEST_CASE("Undo a group collapse restores members and their positions", "[editor_commands][undo]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int a = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    store.positions[a] = LayoutPoint{10.0f, 20.0f};
    store.positions[b] = LayoutPoint{30.0f, 40.0f};
    const int group = f.commands.createGroup("Front end", {a, b});
    REQUIRE(group != -1);
    REQUIRE(f.commands.setGroupCollapsed(group, false));

    // Collapsing hides the members, but the widget keeps their cached grid positions, so the
    // collapse itself changes no position.
    REQUIRE(f.commands.setGroupCollapsed(group, true));
    REQUIRE(f.runtime.graph().isGroupCollapsed(group));

    REQUIRE(f.commands.undo());
    REQUIRE_FALSE(f.runtime.graph().isGroupCollapsed(group));
    const Group *restored = f.runtime.graph().groupById(group);
    REQUIRE(restored != nullptr);
    CHECK(restored->member_node_ids == std::vector<int>{a, b});
    CHECK(store.at(a, 10.0f, 20.0f));
    CHECK(store.at(b, 30.0f, 40.0f));
}

TEST_CASE("Undo a library part swap restores the predecessor under its ids",
          "[editor_commands][undo]") {
    CommandFixture f;
    ComponentLibrary library;
    library.loadFile(zx60DefinitionPath());
    ComponentLibrary whole_library;
    whole_library.scan(std::string(PROJECT_SOURCE_DIR) + "/component_data/library");
    const auto definitions = library.all();
    REQUIRE(definitions.size() == 1);
    const ComponentDefinition *successor = nullptr;
    for (const ComponentDefinition *definition : whole_library.all()) {
        if (definition && definition->part_number == "AM1143")
            successor = definition;
    }
    REQUIRE(successor != nullptr);

    auto *generator = f.commands.createComponent(descriptor("generator").create);
    const ComponentAddResult placed = f.commands.addLibraryPart(library, *definitions.front());
    REQUIRE(placed.component != nullptr);
    const int predecessor_id = placed.component->id();
    const int predecessor_node = placed.component->graphNodeId();
    const std::vector<int> predecessor_inputs = nodePins(f.runtime, predecessor_node, false);
    const std::vector<int> predecessor_outputs = nodePins(f.runtime, predecessor_node, true);
    const int generator_output = generator->outputPinId();
    REQUIRE(f.commands.connect(generator_output, predecessor_inputs.front()).has_value());

    const ComponentSwapResult swap =
        f.commands.swapLibraryPart(whole_library, *successor, predecessor_node);
    REQUIRE(swap.component != nullptr);
    REQUIRE(swap.new_graph_node_id != predecessor_node);
    REQUIRE(findNode(f.runtime, predecessor_node) == nullptr);
    REQUIRE(hasLink(f.runtime, generator_output,
                    nodePins(f.runtime, swap.new_graph_node_id, false).front()));

    REQUIRE(f.commands.undo());
    REQUIRE(findNode(f.runtime, swap.new_graph_node_id) == nullptr);
    const IComponentEngine *restored = f.runtime.components().find(predecessor_node);
    REQUIRE(restored != nullptr);
    CHECK(restored->id() == predecessor_id);
    CHECK(nodePins(f.runtime, predecessor_node, false) == predecessor_inputs);
    CHECK(nodePins(f.runtime, predecessor_node, true) == predecessor_outputs);
    CHECK(hasLink(f.runtime, generator_output, predecessor_inputs.front()));
    CHECK(f.runtime.graph().links().size() == 1);
}

TEST_CASE("A new edit clears the redo stack", "[editor_commands][undo]") {
    CommandFixture f;
    f.commands.createComponent(descriptor("generator").create);
    REQUIRE(f.commands.undo());
    REQUIRE(f.commands.canRedo());

    f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE_FALSE(f.commands.canRedo());
    REQUIRE(f.commands.redoLabel().empty());
    REQUIRE_FALSE(f.commands.redo());
}

TEST_CASE("Undo and redo never change the runtime epoch", "[editor_commands][undo]") {
    CommandFixture f;
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(f.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    const std::uint64_t epoch = f.runtime.epoch();

    REQUIRE(f.commands.removeComponent(generator->graphNodeId()));
    REQUIRE(f.commands.undo());
    REQUIRE(f.commands.redo());

    CHECK(f.runtime.epoch() == epoch);
}

TEST_CASE("An edit group pushes one record labelled by the outermost group",
          "[editor_commands][undo]") {
    CommandFixture f;
    const std::size_t records = f.commands.undoCount();
    f.commands.beginEditGroup("Outer");
    f.commands.createComponent(descriptor("generator").create);
    f.commands.createComponent(descriptor("amplifier").create);
    f.commands.beginEditGroup("Inner");
    REQUIRE_FALSE(f.commands.endEditGroup());
    REQUIRE(f.commands.undoCount() == records);
    // A group is open, so undo must not split it.
    REQUIRE_FALSE(f.commands.undo());

    REQUIRE(f.commands.endEditGroup());
    REQUIRE(f.commands.undoCount() == records + 1);
    REQUIRE(f.commands.undoLabel() == "Outer");

    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.components().size() == 0);
}

TEST_CASE("Undo leaves a key that changed since the record", "[editor_commands][undo]") {
    CommandFixture f;
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    const int node_id = amplifier->graphNodeId();

    // A direct runtime write is not a command, so the record still holds the original state.
    f.runtime.components().find(node_id)->deserialize(nlohmann::json{{"gain_dB", 9.0}});
    REQUIRE(gainOf(f.runtime, node_id) == 9.0);

    REQUIRE(f.commands.undo());
    const IComponentEngine *still_there = f.runtime.components().find(node_id);
    REQUIRE(still_there != nullptr);
    CHECK(gainOf(f.runtime, node_id) == 9.0);
    CHECK(f.runtime.components().size() == 1);
}

TEST_CASE("Undo and redo advance the revision and keep the project dirty",
          "[editor_commands][undo]") {
    CommandFixture f;
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    f.commands.markClean();
    REQUIRE_FALSE(f.commands.isDirty());

    REQUIRE(f.commands.setComponentParams(amplifier->graphNodeId(), {{"gain_dB", 3.0}}).status ==
            ParamWriteStatus::Applied);
    const std::uint64_t edited = f.commands.revision();
    REQUIRE(f.commands.isDirty());

    REQUIRE(f.commands.undo());
    REQUIRE(f.commands.isDirty());
    CHECK(f.commands.revision() > edited);

    REQUIRE(f.commands.redo());
    REQUIRE(f.commands.isDirty());
    CHECK(f.commands.revision() > edited + 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "The seeded default circuit is not part of the first undo record",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    // The app seeds a generator and an amplifier outside the command service.
    REQUIRE(app.componentCount() == 2);
    REQUIRE_FALSE(app.testEditorCommands().canUndo());

    const NodeGraphEngine &graph = app.testGraphEngine();
    int generator_output = -1;
    int amplifier_input = -1;
    for (const GraphNode &node : graph.nodes()) {
        if (node.label.rfind("Generator", 0) == 0)
            generator_output = node.output_pin_ids.front();
        if (node.label.rfind("Amplifier", 0) == 0)
            amplifier_input = node.input_pin_ids.front();
    }
    REQUIRE(generator_output != -1);
    REQUIRE(amplifier_input != -1);

    REQUIRE(app.testEditorCommands().connect(generator_output, amplifier_input).has_value());
    REQUIRE(app.testEditorCommands().undo());

    // Undoing the connect must keep both seeded components and only drop the link.
    CHECK(app.componentCount() == 2);
    CHECK(app.testGraphEngine().links().empty());
}

TEST_CASE("A placed node keeps its position when an unrelated command is undone",
          "[editor_commands][undo]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    const int node = amplifier->graphNodeId();
    // Placed after its add, the way the canvas places a new node: no command records it yet.
    store.positions[node] = LayoutPoint{240.0f, 96.0f};

    REQUIRE(f.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    REQUIRE(f.commands.undo());

    // The connect never touched the node, so undoing it must not move the node.
    REQUIRE(f.runtime.components().size() == 2);
    CHECK(store.at(node, 240.0f, 96.0f));
}

TEST_CASE("A grouped double move undoes to the position before the group",
          "[editor_commands][undo]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int node = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    store.positions[node] = LayoutPoint{10.0f, 20.0f};

    f.commands.beginEditGroup("Arrange twice");
    REQUIRE(f.commands.moveNodes({{node, {50.0f, 20.0f}}}).empty());
    REQUIRE(f.commands.moveNodes({{node, {90.0f, 20.0f}}}).empty());
    REQUIRE(f.commands.endEditGroup());
    REQUIRE(store.at(node, 90.0f, 20.0f));

    REQUIRE(f.commands.undo());
    CHECK(store.at(node, 10.0f, 20.0f));
}

TEST_CASE("A node added and arranged inside a group is redone at its arranged position",
          "[editor_commands][undo]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);

    f.commands.beginEditGroup("Add and arrange");
    auto *added = f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(added != nullptr);
    const int node = added->graphNodeId();
    REQUIRE(f.commands.moveNodes({{node, {120.0f, 40.0f}}}).empty());
    REQUIRE(f.commands.endEditGroup());
    REQUIRE(store.at(node, 120.0f, 40.0f));

    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.components().size() == 0);
    // The widget stops reporting a removed node's position until it is drawn again.
    store.positions.erase(node);

    REQUIRE(f.commands.redo());
    REQUIRE(f.runtime.components().size() == 1);
    CHECK(store.at(node, 120.0f, 40.0f));
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "A canvas add records its placement for undo and redo",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const std::size_t components = app.componentCount();

    const NodeGraphWidget::AddableComponent *add_generator = nullptr;
    for (const auto &addable : widget.addableComponents()) {
        if (addable.menu_label.find("Generator") != std::string::npos)
            add_generator = &addable;
    }
    REQUIRE(add_generator != nullptr);
    add_generator->on_add(ImVec2(240.0f, 96.0f));
    REQUIRE(app.componentCount() == components + 1);
    REQUIRE(app.testEditorCommands().undoLabel().rfind("Add Generator", 0) == 0);

    int added = -1;
    for (const GraphNode &node : app.testGraphEngine().nodes()) {
        if (node.label.rfind("Generator", 0) == 0 &&
            widget.editorPositionForSave(node.node_id).x == 240.0f) {
            added = node.node_id;
        }
    }
    REQUIRE(added != -1);

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.componentCount() == components);
    REQUIRE(app.testEditorCommands().redo());
    REQUIRE(app.componentCount() == components + 1);
    // The placement is part of the record, so the redone node returns to the canvas spot.
    CHECK(widget.editorPositionForSave(added).x == 240.0f);
    CHECK(widget.editorPositionForSave(added).y == 96.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Undoing a connect keeps a canvas-placed node in place",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const std::size_t components = app.componentCount();

    const NodeGraphWidget::AddableComponent *add_generator = nullptr;
    for (const auto &addable : widget.addableComponents()) {
        if (addable.menu_label.find("Generator") != std::string::npos)
            add_generator = &addable;
    }
    REQUIRE(add_generator != nullptr);
    add_generator->on_add(ImVec2(240.0f, 96.0f));

    int added = -1;
    int added_output = -1;
    int amplifier_input = -1;
    for (const GraphNode &node : app.testGraphEngine().nodes()) {
        if (node.label.rfind("Generator", 0) == 0 &&
            widget.editorPositionForSave(node.node_id).x == 240.0f) {
            added = node.node_id;
            added_output = node.output_pin_ids.front();
        }
        if (node.label.rfind("Amplifier", 0) == 0)
            amplifier_input = node.input_pin_ids.front();
    }
    REQUIRE(added != -1);
    REQUIRE(added_output != -1);
    REQUIRE(amplifier_input != -1);

    REQUIRE(app.testEditorCommands().connect(added_output, amplifier_input).has_value());
    REQUIRE(app.testEditorCommands().undo());

    // The connect never touched the node, so the undo drops only the link and keeps the spot.
    CHECK(app.componentCount() == components + 1);
    CHECK(app.testGraphEngine().links().empty());
    CHECK(widget.editorPositionForSave(added).x == 240.0f);
    CHECK(widget.editorPositionForSave(added).y == 96.0f);
}

TEST_CASE("A failed undo keeps its record and the next undo retries", "[editor_commands][undo]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    const int node = generator->graphNodeId();
    store.positions[node] = LayoutPoint{10.0f, 20.0f};

    // One record that adds a component, links it, and moves an existing node, so the undo changes
    // the circuit before the position write fails.
    f.commands.beginEditGroup("Add and move");
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(f.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    REQUIRE(f.commands.moveNodes({{node, {50.0f, 20.0f}}}).empty());
    REQUIRE(f.commands.endEditGroup());
    const std::size_t undo_records = f.commands.undoCount();
    const std::size_t redo_records = f.commands.redoCount();

    store.fail_next_writes = 1;
    REQUIRE_FALSE(f.commands.undo());
    // The record stays on the stack, ready for a retry.
    REQUIRE(f.commands.undoCount() == undo_records);
    REQUIRE(f.commands.redoCount() == redo_records);
    REQUIRE(f.commands.undoLabel() == "Add and move");
    // The circuit is the partially undone state.
    REQUIRE(f.runtime.components().size() == 1);
    REQUIRE(store.at(node, 50.0f, 20.0f));
    // The baseline matches the actual circuit, so nothing else is re-recorded.
    REQUIRE_FALSE(f.commands.commitEdit("Nothing"));

    // The retry resumes where it stopped and completes the record.
    REQUIRE(f.commands.undo());
    REQUIRE(f.commands.undoCount() == undo_records - 1);
    REQUIRE(store.at(node, 10.0f, 20.0f));
    // The circuit is back to the pre-record state: one component and no link.
    REQUIRE(f.runtime.components().size() == 1);
    REQUIRE(f.runtime.graph().links().empty());
    REQUIRE_FALSE(f.commands.commitEdit("Nothing"));
}

TEST_CASE("A failed redo keeps its record and the next redo retries", "[editor_commands][undo]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    auto *generator = f.commands.createComponent(descriptor("generator").create);
    const int node = generator->graphNodeId();
    store.positions[node] = LayoutPoint{10.0f, 20.0f};
    f.commands.beginEditGroup("Add and move");
    auto *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(f.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    REQUIRE(f.commands.moveNodes({{node, {50.0f, 20.0f}}}).empty());
    REQUIRE(f.commands.endEditGroup());
    REQUIRE(f.commands.undo());
    const std::size_t undo_records = f.commands.undoCount();
    REQUIRE(f.runtime.components().size() == 1);
    REQUIRE(f.runtime.graph().links().empty());

    store.fail_next_writes = 1;
    REQUIRE_FALSE(f.commands.redo());
    REQUIRE(f.commands.undoCount() == undo_records);
    REQUIRE(f.commands.redoLabel() == "Add and move");
    REQUIRE(f.runtime.components().size() == 2);
    REQUIRE(store.at(node, 10.0f, 20.0f));
    REQUIRE_FALSE(f.commands.commitEdit("Nothing"));

    REQUIRE(f.commands.redo());
    REQUIRE(f.commands.undoCount() == undo_records + 1);
    REQUIRE(store.at(node, 50.0f, 20.0f));
    // The circuit is back to the post-record state: both components and the link.
    REQUIRE(f.runtime.components().size() == 2);
    REQUIRE(f.runtime.graph().links().size() == 1);
    REQUIRE_FALSE(f.commands.commitEdit("Nothing"));
}

TEST_CASE("A failed closing call during undo consumes the record", "[editor_commands][undo]") {
    CommandFixture f;
    f.commands.createComponent(descriptor("amplifier").create);
    const std::size_t records = f.commands.undoCount();
    f.commands.onComponentsChanged = []() { throw std::runtime_error("view sync failed"); };

    REQUIRE(f.commands.undo());
    f.commands.onComponentsChanged = nullptr;

    CHECK(f.commands.undoCount() == records - 1);
    CHECK(f.runtime.components().size() == 0);
    // The baseline was recaptured on the failed exit, so nothing is re-recorded.
    CHECK_FALSE(f.commands.commitEdit("Nothing"));
}

TEST_CASE("A failed closing call during redo consumes the record", "[editor_commands][undo]") {
    CommandFixture f;
    f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(f.commands.undo());
    REQUIRE(f.commands.canRedo());
    f.commands.onComponentsChanged = []() { throw std::runtime_error("view sync failed"); };

    REQUIRE(f.commands.redo());
    f.commands.onComponentsChanged = nullptr;

    CHECK(f.commands.undoCount() == 1);
    CHECK(f.runtime.components().size() == 1);
    CHECK_FALSE(f.commands.commitEdit("Nothing"));
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "A swap undo label names the predecessor and the new part",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    IComponentEngine *amplifier = app.testCreateComponent("amplifier", 9501);
    REQUIRE(amplifier != nullptr);
    const int node = amplifier->graphNodeId();
    const int component_id = amplifier->id();
    std::string old_label;
    for (const GraphNode &graph_node : app.testGraphEngine().nodes()) {
        if (graph_node.node_id == node)
            old_label = graph_node.label;
    }
    REQUIRE_FALSE(old_label.empty());

    ComponentDefinition definition{};
    definition.type = "amplifier";
    definition.part_number = "TEST-ZX60";
    definition.parameters = nlohmann::json{{"gain_dB", 12.0}};
    REQUIRE(app.testSwapLibraryPart(node, definition).empty());
    REQUIRE(app.testEditorCommands().undoLabel() == "Change " + old_label + " to TEST-ZX60");

    REQUIRE(app.testEditorCommands().undo());
    const IComponentEngine *restored = app.testComponents().find(node);
    REQUIRE(restored != nullptr);
    CHECK(restored->id() == component_id);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "A throw inside a grouped app edit leaves the edit group closed",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    IComponentEngine *amplifier = app.testCreateComponent("amplifier", 9601);
    REQUIRE(amplifier != nullptr);
    // The duplicate path reads the source position from the widget pool.
    app.testGraphWidget().setNodeEditorSpacePosition(amplifier->graphNodeId(),
                                                     ImVec2(100.0f, 40.0f));
    const std::size_t records = app.testEditorCommands().undoCount();
    REQUIRE(app.testEditorCommands().canUndo());

    app.testThrowOnNextDuplicate();
    REQUIRE_THROWS(app.testDuplicateComponent(amplifier->graphNodeId()));

    // The group was closed while the exception unwound.
    REQUIRE(app.testEditorCommands().canUndo());
    auto *generator = app.testCreateComponent("generator", 9602);
    REQUIRE(generator != nullptr);
    REQUIRE(app.testEditorCommands().undoCount() == records + 1);
    REQUIRE(app.testEditorCommands().undo());
}

TEST_CASE("A kept undo still syncs views and advances the revision", "[editor_commands][undo]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int node = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    store.positions[node] = LayoutPoint{10.0f, 20.0f};
    f.commands.beginEditGroup("Add and move");
    f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(f.commands.moveNodes({{node, {50.0f, 20.0f}}}).empty());
    REQUIRE(f.commands.endEditGroup());
    f.commands.markClean();
    const std::uint64_t revision = f.commands.revision();
    const int views = f.components_changed;
    const std::size_t undo_records = f.commands.undoCount();

    // The component is removed before the position write fails, so this attempt is a kept record
    // over a partially undone circuit.
    store.fail_next_writes = 1;
    REQUIRE_FALSE(f.commands.undo());

    REQUIRE(f.runtime.components().size() == 1);
    REQUIRE(f.commands.undoCount() == undo_records);
    // Everything already applied still reaches the views, the revision, and the dirty flag.
    CHECK(f.components_changed > views);
    CHECK(f.commands.revision() > revision);
    CHECK(f.commands.isDirty());
    CHECK_FALSE(f.commands.commitEdit("Nothing"));
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Undo restores an applied requirements change and keeps the selected mode",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e6;
    config.band_stop_Hz = 2.0e6;
    app.testSetSingleModeRequirements(config);

    ReceiverRequirementsSet &requirements = app.testReceiverRequirements();
    ReceiverRequirementsMode second;
    second.name = "Second";
    second.config = config;
    requirements.modes.push_back(second);
    assignReceiverRequirementsModeIds(requirements);
    REQUIRE(requirements.modes.size() == 2);
    REQUIRE(selectReceiverRequirementsMode(requirements, 1));
    const std::uint32_t selected_id = requirements.modes[1].id;
    app.testEditorCommands().clearHistory();

    requirements.modes[0].name = "Renamed";
    app.testNoteWidgetEdit("Edit requirements");
    app.testFlushWidgetEdit();

    REQUIRE(app.testEditorCommands().undoLabel() == "Edit requirements");
    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.testReceiverRequirements().modes[0].name == "Default");
    REQUIRE(app.testReceiverRequirements().selected == 1);
    REQUIRE(app.testReceiverRequirements().modes[1].id == selected_id);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands, "Undo restores an RF budget edit",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    app.testEditorCommands().clearHistory();
    const std::size_t stages = app.testRfBudget().stages.size();
    std::string error;
    REQUIRE(addRfBudgetStage(app.testRfBudget(), "amplifier", error));
    REQUIRE(app.testRfBudget().stages.size() == stages + 1);

    app.testNoteWidgetEdit("Edit RF budget");
    app.testFlushWidgetEdit();

    REQUIRE(app.testEditorCommands().undoLabel() == "Edit RF budget");
    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.testRfBudget().stages.size() == stages);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Undo restores Network Analyzer noise and conversion settings",
                 "[editor_commands][app][undo][network_analyzer]") {
    RfSimulatorApp app;
    app.testEditorCommands().clearHistory();

    // An earlier record must survive: a later mode edit is the record undo removes first.
    REQUIRE(app.testAddComponentAtPosition("amplifier", ImVec2(100.0f, 100.0f)) != nullptr);
    REQUIRE(app.testEditorCommands().undoCount() == 1);
    const std::size_t with_amplifier = app.testComponents().all().size();

    NetworkAnalyzerEngine &na = app.testNetworkAnalyzerEngine();
    REQUIRE(na.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::kT);
    const double default_enr = na.sourceEnrDb();
    na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    na.setSourceEnrDb(22.0);
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    using Product = NetworkAnalyzerEngine::ConversionProduct;
    na.setMeasurementMode(Mode::SingleConversion);
    na.setConversionProduct(Product::Sum);
    app.testNoteWidgetEdit("Set analyzer points");
    app.testFlushWidgetEdit();

    REQUIRE(app.testEditorCommands().undoCount() == 2);
    REQUIRE(app.testEditorCommands().undoLabel() == "Set analyzer points");
    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(na.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::kT);
    REQUIRE(na.sourceEnrDb() == default_enr);
    REQUIRE(na.measurementMode() == Mode::SamePlane);
    REQUIRE(na.conversionProduct() == Product::Difference);
    REQUIRE(app.testComponents().all().size() == with_amplifier);

    // The earlier add is the next record, not skipped by the mode change.
    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.testComponents().all().size() == with_amplifier - 1);

    REQUIRE(app.testEditorCommands().redo());
    REQUIRE(app.testEditorCommands().redo());
    REQUIRE(na.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    REQUIRE(na.sourceEnrDb() == 22.0);
    REQUIRE(na.measurementMode() == Mode::SingleConversion);
    REQUIRE(na.conversionProduct() == Product::Sum);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Panning records nothing and undo after a pan restores grid positions",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9801)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9802)->graphNodeId();
    ImNodes::EditorContextSet(widget.context());
    ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
    widget.setNodeEditorSpacePosition(a, ImVec2(120.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(320.0f, 80.0f));
    app.testEditorCommands().clearHistory();
    const std::size_t records = app.testEditorCommands().undoCount();

    // Panning moves every editor-space position; grid positions must not follow. A pending edit
    // is noted first, so the flush really runs: the interim editor-space hooks would record the
    // pan's four position changes here.
    ImNodes::EditorContextResetPanning(ImVec2(120.0f, -40.0f));
    REQUIRE(widget.editorPositionForSave(a).x == 240.0f);
    app.testNoteWidgetEdit("Pan probe");
    app.testFlushWidgetEdit();
    REQUIRE(app.testEditorCommands().undoCount() == records);
    REQUIRE(app.testEditorCommands().undoLabel().empty());
    REQUIRE(widget.gridPositionForSave(a).x == 120.0f);
    REQUIRE(widget.gridPositionForSave(a).y == 40.0f);

    widget.setNodeEditorSpacePosition(a, ImVec2(220.0f, 120.0f));
    app.testNoteWidgetEdit("Move nodes");
    app.testFlushWidgetEdit();
    REQUIRE(app.testEditorCommands().undoCount() == records + 1);

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(widget.gridPositionForSave(a).x == 120.0f);
    REQUIRE(widget.gridPositionForSave(a).y == 40.0f);
    REQUIRE(widget.gridPositionForSave(b).x == 320.0f);
    REQUIRE(widget.gridPositionForSave(b).y == 80.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "A pan followed by a left click leaves the revision and dirty state unchanged",
                 "[editor_commands][app][pan]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9821)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9822)->graphNodeId();
    ImNodes::EditorContextSet(widget.context());
    ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
    widget.setNodeEditorSpacePosition(a, ImVec2(120.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(320.0f, 80.0f));
    drawFrame(widget); // registers the nodes' screen positions for move detection
    app.testEditorCommands().clearHistory(); // baseline for the control's undo below
    app.testEditorCommands().markClean();
    const std::uint64_t revision = app.projectRevision();

    // A middle-drag pan moves every editor-space position. The next left click
    // anywhere runs detectNodeMoves() and must find no grid-space change.
    ImNodes::EditorContextResetPanning(ImVec2(120.0f, -40.0f));
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    drawFrame(widget);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    drawFrame(widget);
    REQUIRE(app.projectRevision() == revision);
    REQUIRE_FALSE(app.isDirty());

    // Control: a real drag moves grid space (imnodes writes its pool directly,
    // bypassing setNodeEditorSpacePosition's baseline refresh), so the same
    // left click must still record the move as one undoable edit.
    ImNodes::EditorContextSet(widget.context());
    ImNodes::SetNodeGridSpacePos(a, ImVec2(150.0f, 40.0f));
    const std::size_t records = app.testEditorCommands().undoCount();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    drawFrame(widget);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    drawFrame(widget);
    REQUIRE(app.projectRevision() > revision);
    REQUIRE(app.testEditorCommands().undoCount() == records + 1);
    REQUIRE(app.testEditorCommands().undo());
    CHECK(widget.gridPositionForSave(a).x == 120.0f);
    CHECK(widget.gridPositionForSave(a).y == 40.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands, "A multi-item canvas delete is one undo record",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    const int a = app.testCreateComponent("generator", 9811)->graphNodeId();
    const int b = app.testCreateComponent("amplifier", 9812)->graphNodeId();
    const int c = app.testCreateComponent("generator", 9813)->graphNodeId();
    widget.setNodeEditorSpacePosition(a, ImVec2(100.0f, 40.0f));
    widget.setNodeEditorSpacePosition(b, ImVec2(320.0f, 40.0f));
    widget.setNodeEditorSpacePosition(c, ImVec2(100.0f, 200.0f));
    const auto pinsOf = [&app](int node_id, bool outputs) {
        for (const GraphNode &node : app.testGraphEngine().nodes()) {
            if (node.node_id == node_id)
                return outputs ? node.output_pin_ids : node.input_pin_ids;
        }
        return std::vector<int>{};
    };
    const std::vector<int> outputs = pinsOf(a, true);
    const std::vector<int> inputs = pinsOf(b, false);
    REQUIRE_FALSE(outputs.empty());
    REQUIRE_FALSE(inputs.empty());
    const std::optional<int> link_id = app.testConnectLink(outputs.front(), inputs.front());
    REQUIRE(link_id.has_value());
    drawFrame(widget); // registers the three nodes and the link in the pool
    const std::size_t components = app.componentCount();
    const std::size_t records = app.testEditorCommands().undoCount();

    ImNodes::EditorContextSet(widget.context());
    ImNodes::ClearNodeSelection();
    ImNodes::ClearLinkSelection();
    ImNodes::SelectNode(a);
    ImNodes::SelectNode(b);
    ImNodes::SelectNode(c);
    ImNodes::SelectLink(*link_id);
    drawFrameFocusing(widget, /*focus_editor=*/true, /*delete_down=*/false);
    drawFrameFocusing(widget, true, true);

    REQUIRE(app.componentCount() == components - 3);
    REQUIRE(app.testEditorCommands().undoCount() == records + 1);
    REQUIRE(app.testEditorCommands().undoLabel() == "Remove 4 items");

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.componentCount() == components);
    const bool restored_link = std::any_of(
        app.testGraphEngine().links().begin(), app.testGraphEngine().links().end(),
        [&outputs, &inputs](const GraphLink &link) {
            return link.start_pin_id == outputs.front() && link.end_pin_id == inputs.front();
        });
    REQUIRE(restored_link);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands, "Undoing a PFB removal restores its views",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    IComponentEngine *pfb = app.testCreateComponent("pfb", 9821);
    REQUIRE(pfb != nullptr);
    const std::size_t views = app.testPfbViewCount();
    const int node_id = pfb->graphNodeId();
    REQUIRE(app.testRemoveComponent(node_id));
    REQUIRE(app.testPfbViewCount() == views - 1);

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.testPfbViewCount() == views);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "New project and agent revert clear the history", "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    app.testCreateComponent("amplifier", 9831);
    REQUIRE(app.testEditorCommands().canUndo());

    app.newProject();
    REQUIRE_FALSE(app.testEditorCommands().canUndo());
    REQUIRE(app.testEditorCommands().undoCount() == 0);

    const AgentToolResult added = app.testAgentCall(
        "circuit_edit",
        nlohmann::ordered_json{
            {"epoch", app.testProjectEpoch()},
            {"ops", nlohmann::ordered_json::array(
                        {{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}});
    REQUIRE_FALSE(added.is_error);
    REQUIRE(app.testAgentHost().checkpoints().size() == 1);
    REQUIRE(app.testEditorCommands().canUndo());

    app.revertAgentCheckpoint(app.testAgentHost().checkpoints().back().id);
    REQUIRE_FALSE(app.testEditorCommands().canUndo());
    REQUIRE(app.testEditorCommands().undoCount() == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Repeated widget edits before a flush make one record",
                 "[editor_commands][app][undo]") {
    RfSimulatorApp app;
    IComponentEngine *amplifier = app.testCreateComponent("amplifier", 9841);
    REQUIRE(amplifier != nullptr);
    const int node_id = amplifier->graphNodeId();
    app.testEditorCommands().clearHistory();
    const std::size_t records = app.testEditorCommands().undoCount();

    amplifier->deserialize(nlohmann::json{{"gain_dB", 12.0}});
    app.testNoteWidgetEdit("Edit A");
    amplifier->deserialize(nlohmann::json{{"gain_dB", 15.0}});
    app.testNoteWidgetEdit("Edit B");
    app.testFlushWidgetEdit();

    REQUIRE(app.testEditorCommands().undoCount() == records + 1);
    REQUIRE(app.testEditorCommands().undoLabel() == "Edit A");
    const IComponentEngine *restored = app.testComponents().find(node_id);
    REQUIRE(restored != nullptr);
    REQUIRE(restored->serialize().at("gain_dB").get<double>() == 15.0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "A throwing end-edit-group callback does not escape the canvas delete",
                 "[editor_commands][app][delete]") {
    CircuitRuntime runtime;
    const auto *descriptor = ComponentTypeRegistry::instance().find("amplifier");
    REQUIRE(descriptor != nullptr);
    IComponentEngine *component = runtime.createComponent(descriptor->create);
    REQUIRE(component != nullptr);
    const int node = component->graphNodeId();

    NodeGraphWidgetActions actions;
    int begins = 0;
    int ends = 0;
    actions.removeComponent = [&runtime](int id) { return runtime.removeComponent(id); };
    actions.beginEditGroup = [&begins](std::string) { ++begins; };
    actions.endEditGroup = [&ends]() -> bool {
        ++ends;
        throw std::runtime_error("commit failed");
    };
    NodeGraphWidget widget(runtime.graph(), std::move(actions));
    widget.setNodeEditorSpacePosition(node, ImVec2(100.0f, 40.0f));
    selectNodes(widget, {node});
    drawFrame(widget);
    selectNodes(widget, {node});

    // A throw out of the destructor would terminate the process instead of failing here.
    REQUIRE_NOTHROW(drawFrameFocusing(widget, /*focus_editor=*/true, /*delete_down=*/false));
    REQUIRE_NOTHROW(drawFrameFocusing(widget, true, true));
    REQUIRE(begins == 1);
    // The throw happened after the close was attempted, so a skipped close would report 0 here.
    REQUIRE(ends == 1);
    // The failed commit is reported, not swallowed silently.
    std::size_t logged = 0;
    for (const auto &entry : LoggerCore::instance().entries()) {
        if (entry.level == Level::Error &&
            entry.message.find("Canvas delete: the edit record was not committed") !=
                std::string::npos)
            ++logged;
    }
    REQUIRE(logged == 1);
    REQUIRE(runtime.components().size() == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "A notice is shown for four seconds and then clears",
                 "[editor_commands][notice]") {
    CircuitRuntime runtime;
    NodeGraphWidget widget(runtime.graph(), NodeGraphWidgetActions{});
    const std::string text = "Removed Amplifier 101 \xC2\xB7 Ctrl+Z to undo";

    widget.showNotice(text, 10.0);

    REQUIRE(widget.noticeAt(10.0) == text);
    REQUIRE(widget.noticeAt(13.9) == text);
    // Exactly four seconds after it was shown the notice is gone.
    REQUIRE(widget.noticeAt(14.0).empty());
    REQUIRE(widget.noticeAt(20.0).empty());
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "A removal notice appears after the undo history is full",
                 "[editor_commands][app][notice]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    IComponentEngine *generator = app.testCreateComponent("generator", 9931);
    IComponentEngine *amplifier = app.testCreateComponent("amplifier", 9932);
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    const int node = amplifier->graphNodeId();
    const int probe_pin = generator->outputPinId();
    REQUIRE(probe_pin >= 0);

    // Fill the history to its cap so the removal's record evicts an older one instead of
    // growing the undo count.
    while (app.testEditorCommands().undoCount() < EditorHistory::kMaxRecords) {
        REQUIRE(app.testAddProbePin(probe_pin));
        REQUIRE(app.testRemoveProbePin(probe_pin));
    }
    REQUIRE(app.testEditorCommands().undoCount() == EditorHistory::kMaxRecords);

    widget.setNodeEditorSpacePosition(node, ImVec2(100.0f, 40.0f));
    drawFrame(widget); // registers the nodes in the ImNodes pool
    selectNodes(widget, {node});
    const std::size_t pushes = app.testEditorCommands().pushCount();
    drawFrameFocusing(widget, /*focus_editor=*/true, /*delete_down=*/false);
    drawFrameFocusing(widget, true, true);

    REQUIRE(app.testComponents().find(node) == nullptr);
    // The record was pushed even though the stack stayed at its cap.
    REQUIRE(app.testEditorCommands().pushCount() == pushes + 1);
    REQUIRE(app.testEditorCommands().undoCount() == EditorHistory::kMaxRecords);
    REQUIRE(widget.noticeAt(ImGui::GetTime()) == "Removed Amplifier 9932 \xC2\xB7 Ctrl+Z to undo");
}

TEST_CASE("rotateNodes advances rotation one quarter turn per command and one-step undo restores",
          "[editor_commands][rotation]") {
    CommandFixture f;
    const int a = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("generator").create)->graphNodeId();

    const std::uint64_t before = f.commands.revision();
    const std::size_t records_before = f.commands.undoCount();
    REQUIRE(f.commands.rotateNodes({a, b}).empty());
    REQUIRE(f.commands.revision() == before + 1);
    REQUIRE(f.commands.undoCount() == records_before + 1);
    REQUIRE(f.commands.undoLabel() == "Rotate selection 90°");
    for (const GraphNode &node : f.runtime.graph().nodes())
        REQUIRE(node.rotation_quarters == 1);

    REQUIRE(f.commands.rotateNodes({a}) == std::string()); // rotates a live node again
    for (const GraphNode &node : f.runtime.graph().nodes())
        if (node.node_id == a)
            REQUIRE(node.rotation_quarters == 2);

    REQUIRE(f.commands.undo()); // undoes the second rotate: a back to 1, b untouched at 1
    for (const GraphNode &node : f.runtime.graph().nodes())
        REQUIRE(node.rotation_quarters == 1);

    REQUIRE(f.commands.redo());
    for (const GraphNode &node : f.runtime.graph().nodes()) {
        if (node.node_id == a)
            REQUIRE(node.rotation_quarters == 2);
        else
            REQUIRE(node.rotation_quarters == 1);
    }

    // The next undo pops record 2 again (redo moved the cursor back to the top): a returns to 1.
    REQUIRE(f.commands.undo());
    for (const GraphNode &node : f.runtime.graph().nodes())
        REQUIRE(node.rotation_quarters == 1);

    // Undoing the first record returns both nodes to their captured state.
    REQUIRE(f.commands.undo());
    for (const GraphNode &node : f.runtime.graph().nodes())
        REQUIRE(node.rotation_quarters == 0);
}

TEST_CASE("rotateNodes steps the footprint with the glyph and undo/redo restore both",
          "[editor_commands][rotation]") {
    CommandFixture f;
    const int a = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    REQUIRE(f.actions.setNodeRotation(a, 2)); // legacy file: glyph angle, no footprint angle
    f.commands.clearHistory(); // project load captures the restored glyph as the undo baseline

    REQUIRE(f.commands.rotateNodes({a}).empty());
    auto node_of = [&f](int id) {
        return std::find_if(f.runtime.graph().nodes().begin(), f.runtime.graph().nodes().end(),
                            [id](const GraphNode &n) { return n.node_id == id; });
    };
    // The legacy glyph keeps its angle and advances one step; the footprint starts from zero.
    REQUIRE(node_of(a)->rotation_quarters == 3);
    REQUIRE(node_of(a)->footprint_rotation_quarters == 1);

    REQUIRE(f.commands.undo());
    REQUIRE(node_of(a)->rotation_quarters == 2);
    REQUIRE(node_of(a)->footprint_rotation_quarters == 0);

    REQUIRE(f.commands.redo());
    REQUIRE(node_of(a)->rotation_quarters == 3);
    REQUIRE(node_of(a)->footprint_rotation_quarters == 1);
}

TEST_CASE("rotateNodes wraps the footprint at four quarter turns without touching pins",
          "[editor_commands][rotation]") {
    CommandFixture f;
    const int a = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    const GraphNode before =
        *std::find_if(f.runtime.graph().nodes().begin(), f.runtime.graph().nodes().end(),
                      [a](const GraphNode &n) { return n.node_id == a; });
    for (int turn = 0; turn < 4; ++turn)
        REQUIRE(f.commands.rotateNodes({a}).empty());

    const auto after =
        std::find_if(f.runtime.graph().nodes().begin(), f.runtime.graph().nodes().end(),
                     [a](const GraphNode &n) { return n.node_id == a; });
    REQUIRE(after != f.runtime.graph().nodes().end());
    REQUIRE(after->footprint_rotation_quarters == 0);
    REQUIRE(after->rotation_quarters == 0);
    REQUIRE(after->input_pin_ids == before.input_pin_ids);
    REQUIRE(after->output_pin_ids == before.output_pin_ids);
}

TEST_CASE("rotateNodes refuses an unknown node and a collapsed member, changing nothing",
          "[editor_commands][rotation]") {
    CommandFixture f;
    const int a = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    const int group = f.commands.createGroup("Front end", {a, b});
    REQUIRE(f.commands.setGroupCollapsed(group, true));

    const std::uint64_t before = f.commands.revision();
    REQUIRE_FALSE(f.commands.rotateNodes({999}).empty());
    REQUIRE_FALSE(f.commands.rotateNodes({a}).empty());
    REQUIRE(f.commands.revision() == before);
    for (const GraphNode &node : f.runtime.graph().nodes())
        REQUIRE(node.rotation_quarters == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "a duplicate of a rotated node carries its rotation and undo drops it",
                 "[editor_commands][app][rotation]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    IComponentEngine *component = app.testCreateComponent("amplifier", 9401);
    REQUIRE(component != nullptr);
    const int a = component->graphNodeId();
    drawFrame(widget);
    selectNodes(widget, {a});
    widget.runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Rotate90);
    for (const GraphNode &node : app.testGraphEngine().nodes())
        if (node.node_id == a)
            REQUIRE(node.rotation_quarters == 1);

    IComponentEngine *copy = app.testDuplicateComponent(a);
    REQUIRE(copy != nullptr);
    const int copy_id = copy->graphNodeId();
    bool carried = false;
    for (const GraphNode &node : app.testGraphEngine().nodes())
        if (node.node_id == copy_id)
            carried = node.rotation_quarters == 1;
    REQUIRE(carried);

    REQUIRE(app.testEditorCommands().undo()); // undo removes the duplicate
    REQUIRE(app.testComponents().find(copy_id) == nullptr);
    for (const GraphNode &node : app.testGraphEngine().nodes())
        if (node.node_id == a)
            REQUIRE(node.rotation_quarters == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "a duplicate of a rotated node carries its footprint rotation",
                 "[editor_commands][app][rotation]") {
    RfSimulatorApp app;
    IComponentEngine *component = app.testCreateComponent("amplifier", 9402);
    REQUIRE(component != nullptr);
    const int a = component->graphNodeId();
    drawFrame(app.testGraphWidget()); // register the source node before duplication
    REQUIRE(app.testEditorCommands().rotateNodes({a}).empty());
    REQUIRE(app.testEditorCommands().rotateNodes({a}).empty());

    IComponentEngine *copy = app.testDuplicateComponent(a);
    REQUIRE(copy != nullptr);
    const int copy_id = copy->graphNodeId();
    int footprint = -1;
    for (const GraphNode &node : app.testGraphEngine().nodes())
        if (node.node_id == copy_id)
            footprint = node.footprint_rotation_quarters;
    REQUIRE(footprint == 2);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "the rotate glyph stays inside the body while the body fill stays 96x64",
                 "[editor_commands][app][rotation]") {
    RfSimulatorApp app;
    NodeGraphWidget &widget = app.testGraphWidget();
    IComponentEngine *component = app.testCreateComponent("generator", 9501);
    REQUIRE(component != nullptr);
    widget.setNodeEditorSpacePosition(component->graphNodeId(), ImVec2(60.0f, 40.0f));
    drawFrame(widget);
    selectNodes(widget, {component->graphNodeId()});
    widget.runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Rotate90);
    drawFrame(widget); // the rotated state must draw without asserting
    REQUIRE(app.testEditorCommands().undoLabel() == "Rotate selection 90°");
}

TEST_CASE("copyComponents and pasteComponents remap ids and restore links, groups, and metadata",
          "[editor_commands][clipboard]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    IComponentEngine *generator = f.commands.createComponent(descriptor("generator").create);
    IComponentEngine *amplifier = f.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    const int gen_node = generator->graphNodeId();
    const int amp_node = amplifier->graphNodeId();
    store.positions[gen_node] = LayoutPoint{100.0f, 50.0f};
    store.positions[amp_node] = LayoutPoint{260.0f, 140.0f};
    REQUIRE(f.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    REQUIRE(f.commands.setComponentParams(amp_node, {{"gain_dB", 12.5}}).ok());
    REQUIRE(f.actions.setNodePartNumber(amp_node, "ZX60"));
    REQUIRE(f.actions.setNodeRotation(gen_node, 1));
    REQUIRE(f.actions.setNodeFootprintRotation(gen_node, 2));
    const int group = f.commands.createGroup("Chain", {gen_node, amp_node});
    REQUIRE(group >= 0);
    REQUIRE(f.commands.setGroupCollapsed(group, false));

    const std::string payload = f.commands.copyComponents({amp_node, gen_node});
    REQUIRE_FALSE(payload.empty());
    REQUIRE(componentClipboardIsValid(payload));
    REQUIRE_FALSE(componentClipboardIsValid("{}"));
    REQUIRE_FALSE(componentClipboardIsValid("not json"));
    REQUIRE(f.commands.copyComponents({}).empty());
    REQUIRE(f.commands.copyComponents({999999}).empty());

    const std::uint64_t revision_before = f.commands.revision();
    const std::size_t records_before = f.commands.undoCount();
    const int old_component_count = static_cast<int>(f.runtime.components().size());
    const ComponentPasteResult pasted =
        f.commands.pasteComponents(payload, LayoutPoint{1000.0f, 500.0f});
    REQUIRE(pasted.ok());
    REQUIRE(pasted.node_ids.size() == 2);
    REQUIRE(pasted.group_ids.size() == 1);
    REQUIRE(f.runtime.components().size() == static_cast<std::size_t>(old_component_count + 2));
    REQUIRE(f.commands.revision() == revision_before + 1);
    REQUIRE(f.commands.undoCount() == records_before + 1);
    REQUIRE(f.commands.undoLabel() == "Paste 2 components");

    const int new_gen_node = pasted.node_ids[0];
    const int new_amp_node = pasted.node_ids[1];
    REQUIRE(new_gen_node != gen_node);
    REQUIRE(new_amp_node != amp_node);
    IComponentEngine *new_gen = f.runtime.components().find(new_gen_node);
    IComponentEngine *new_amp = f.runtime.components().find(new_amp_node);
    REQUIRE(new_gen != nullptr);
    REQUIRE(new_amp != nullptr);
    REQUIRE(new_gen->type_name() == "generator");
    REQUIRE(new_amp->type_name() == "amplifier");
    REQUIRE(new_gen->id() != generator->id());
    REQUIRE(new_amp->id() != amplifier->id());
    REQUIRE(new_gen->outputPinId() != generator->outputPinId());
    REQUIRE(new_amp->inputPinId() != amplifier->inputPinId());
    REQUIRE(new_amp->node().inputs[0] == &new_gen->node().outputs[0]);
    REQUIRE(new_amp->serialize()["gain_dB"].get<double>() == 12.5);

    const auto node_by_id = [&](int node_id) -> const GraphNode * {
        for (const GraphNode &node : f.runtime.graph().nodes()) {
            if (node.node_id == node_id)
                return &node;
        }
        return nullptr;
    };
    REQUIRE(node_by_id(new_amp_node) != nullptr);
    REQUIRE(node_by_id(new_amp_node)->part_number == "ZX60");
    REQUIRE(node_by_id(new_gen_node)->rotation_quarters == 1);
    REQUIRE(node_by_id(new_gen_node)->footprint_rotation_quarters == 2);
    REQUIRE(node_by_id(new_amp_node)->guid != node_by_id(amp_node)->guid);
    // Source top-left is (100, 50): gen offset (0, 0), amp offset (160, 90).
    REQUIRE(store.at(new_gen_node, 1000.0f, 500.0f));
    REQUIRE(store.at(new_amp_node, 1160.0f, 590.0f));

    REQUIRE(pasted.group_ids[0] != group);
    const Group *new_group = f.runtime.graph().groupById(pasted.group_ids[0]);
    REQUIRE(new_group != nullptr);
    REQUIRE(new_group->name == "Chain");
    REQUIRE_FALSE(new_group->collapsed);
    REQUIRE(new_group->member_node_ids == std::vector<int>({new_gen_node, new_amp_node}));

    REQUIRE(f.commands.undo());
    REQUIRE(f.runtime.components().size() == static_cast<std::size_t>(old_component_count));
    REQUIRE(f.runtime.components().find(new_gen_node) == nullptr);
    REQUIRE(f.runtime.graph().groupById(pasted.group_ids[0]) == nullptr);

    REQUIRE(f.commands.redo());
    REQUIRE(f.runtime.components().size() == static_cast<std::size_t>(old_component_count + 2));
    IComponentEngine *redo_gen = f.runtime.components().find(new_gen_node);
    IComponentEngine *redo_amp = f.runtime.components().find(new_amp_node);
    REQUIRE(redo_gen != nullptr);
    REQUIRE(redo_amp != nullptr);
    REQUIRE(redo_amp->node().inputs[0] == &redo_gen->node().outputs[0]);
    REQUIRE(f.runtime.graph().groupById(pasted.group_ids[0]) != nullptr);
}

TEST_CASE("copyComponents keeps only wholly selected groups and internal links",
          "[editor_commands][clipboard]") {
    CommandFixture source;
    PositionStore store;
    store.attach(source.commands);
    IComponentEngine *generator = source.commands.createComponent(descriptor("generator").create);
    IComponentEngine *amplifier = source.commands.createComponent(descriptor("amplifier").create);
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    const int gen_node = generator->graphNodeId();
    const int amp_node = amplifier->graphNodeId();
    store.positions[gen_node] = LayoutPoint{100.0f, 50.0f};
    store.positions[amp_node] = LayoutPoint{260.0f, 140.0f};
    REQUIRE(source.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    REQUIRE(source.commands.createGroup("Chain", {gen_node, amp_node}) >= 0);

    // Selecting only the amplifier copies no link and no partial group.
    const std::string partial = source.commands.copyComponents({amp_node});
    REQUIRE(componentClipboardIsValid(partial));
    CommandFixture target;
    PositionStore target_store;
    target_store.attach(target.commands);
    const ComponentPasteResult partial_paste =
        target.commands.pasteComponents(partial, LayoutPoint{40.0f, 60.0f});
    REQUIRE(partial_paste.ok());
    REQUIRE(partial_paste.node_ids.size() == 1);
    REQUIRE(partial_paste.group_ids.empty());
    REQUIRE(target.runtime.graph().links().empty());
    REQUIRE(target.runtime.graph().groups().empty());
    REQUIRE(target.runtime.components().find(partial_paste.node_ids[0]) != nullptr);
    REQUIRE(target_store.at(partial_paste.node_ids[0], 40.0f, 60.0f));

    // The full selection pastes into a fresh project runtime.
    const std::string full = source.commands.copyComponents({gen_node, amp_node});
    CommandFixture other;
    PositionStore other_store;
    other_store.attach(other.commands);
    const ComponentPasteResult pasted =
        other.commands.pasteComponents(full, LayoutPoint{300.0f, 200.0f});
    REQUIRE(pasted.ok());
    REQUIRE(pasted.node_ids.size() == 2);
    REQUIRE(pasted.group_ids.size() == 1);
    REQUIRE(other.runtime.components().size() == 2);
    const IComponentEngine *new_gen = other.runtime.components().find(pasted.node_ids[0]);
    const IComponentEngine *new_amp = other.runtime.components().find(pasted.node_ids[1]);
    REQUIRE(new_gen != nullptr);
    REQUIRE(new_amp != nullptr);
    REQUIRE(new_amp->node().inputs[0] == &new_gen->node().outputs[0]);
    REQUIRE(other_store.at(pasted.node_ids[0], 300.0f, 200.0f));
    REQUIRE(other_store.at(pasted.node_ids[1], 460.0f, 290.0f));
    REQUIRE(other.runtime.graph().groupById(pasted.group_ids[0]) != nullptr);
}

TEST_CASE("pasteComponents refuses malformed payloads and rolls back a failed insertion",
          "[editor_commands][clipboard]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const CircuitRuntime::IdCounters counters = f.runtime.idCounters();
    const auto unchanged = [&]() {
        REQUIRE(f.runtime.components().size() == 0);
        REQUIRE(f.runtime.graph().nodes().empty());
        REQUIRE(f.runtime.graph().links().empty());
        REQUIRE(f.runtime.graph().groups().empty());
        REQUIRE(f.runtime.idCounters() == counters);
        REQUIRE(f.commands.revision() == 0);
        REQUIRE(f.commands.undoCount() == 0);
        REQUIRE(store.positions.empty());
    };

    const ComponentPasteResult malformed = f.commands.pasteComponents("not json", {});
    REQUIRE_FALSE(malformed.ok());
    REQUIRE_FALSE(malformed.error.empty());
    unchanged();

    nlohmann::json unknown = nlohmann::json{
        {"format", "rf-simulator-components"},
        {"version", 1},
        {"components",
         nlohmann::json::array({nlohmann::json{{"type", "no_such_type"},
                                               {"params", nlohmann::json::object()},
                                               {"pos", nlohmann::json{{"x", 0.0}, {"y", 0.0}}}}})},
        {"links", nlohmann::json::array()}};
    const ComponentPasteResult unknown_result = f.commands.pasteComponents(unknown.dump(), {});
    REQUIRE_FALSE(unknown_result.ok());
    REQUIRE(unknown_result.error.find("unknown component type") != std::string::npos);
    unchanged();

    // The first component is created, then the second's deserialize throws on an inverted BPF band.
    nlohmann::json bad_params = nlohmann::json{
        {"format", "rf-simulator-components"},
        {"version", 1},
        {"components", nlohmann::json::array(
                           {nlohmann::json{{"type", "generator"},
                                           {"params", nlohmann::json::object()},
                                           {"pos", nlohmann::json{{"x", 0.0}, {"y", 0.0}}}},
                            nlohmann::json{{"type", "filter"},
                                           {"params", nlohmann::json{{"filter_type", 2},
                                                                     {"fc_low_Hz", 200e6},
                                                                     {"fc_high_Hz", 100e6}}},
                                           {"pos", nlohmann::json{{"x", 100.0}, {"y", 0.0}}}}})},
        {"links", nlohmann::json::array()}};
    const ComponentPasteResult bad_result = f.commands.pasteComponents(bad_params.dump(), {});
    REQUIRE_FALSE(bad_result.ok());
    REQUIRE(bad_result.error.find("Cannot paste") != std::string::npos);
    unchanged();

    // Links are validated against the new ports and connection rules; a failure rolls everything
    // back.
    nlohmann::json bad_link = nlohmann::json{
        {"format", "rf-simulator-components"},
        {"version", 1},
        {"components", nlohmann::json::array(
                           {nlohmann::json{{"type", "generator"},
                                           {"params", nlohmann::json::object()},
                                           {"pos", nlohmann::json{{"x", 0.0}, {"y", 0.0}}}},
                            nlohmann::json{{"type", "amplifier"},
                                           {"params", nlohmann::json::object()},
                                           {"pos", nlohmann::json{{"x", 100.0}, {"y", 0.0}}}}})},
        {"links", nlohmann::json::array(
                      {nlohmann::json{{"from", 0}, {"from_port", 5}, {"to", 1}, {"to_port", 0}}})}};
    const ComponentPasteResult bad_link_result = f.commands.pasteComponents(bad_link.dump(), {});
    REQUIRE_FALSE(bad_link_result.ok());
    REQUIRE(bad_link_result.error.find("missing port") != std::string::npos);
    unchanged();

    nlohmann::json occupied_input = nlohmann::json{
        {"format", "rf-simulator-components"},
        {"version", 1},
        {"components", nlohmann::json::array(
                           {nlohmann::json{{"type", "generator"},
                                           {"params", nlohmann::json::object()},
                                           {"pos", nlohmann::json{{"x", 0.0}, {"y", 0.0}}}},
                            nlohmann::json{{"type", "amplifier"},
                                           {"params", nlohmann::json::object()},
                                           {"pos", nlohmann::json{{"x", 100.0}, {"y", 0.0}}}}})},
        {"links", nlohmann::json::array(
                      {nlohmann::json{{"from", 0}, {"from_port", 0}, {"to", 1}, {"to_port", 0}},
                       nlohmann::json{{"from", 0}, {"from_port", 0}, {"to", 1}, {"to_port", 0}}})}};
    const ComponentPasteResult occupied_result =
        f.commands.pasteComponents(occupied_input.dump(), {});
    REQUIRE_FALSE(occupied_result.ok());
    REQUIRE(occupied_result.error.find("same input") != std::string::npos);
    unchanged();
}

TEST_CASE("autoLayout moves collapsed-subcircuit members and is one undo record",
          "[editor_commands][layout][auto_layout]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const int a = f.commands.createComponent(descriptor("generator").create)->graphNodeId();
    const int b = f.commands.createComponent(descriptor("amplifier").create)->graphNodeId();
    store.positions[a] = LayoutPoint{10.0f, 20.0f};
    store.positions[b] = LayoutPoint{20.0f, 30.0f};
    const int group = f.commands.createGroup("Front end", {a, b});
    REQUIRE(group >= 0);
    REQUIRE(f.commands.setGroupCollapsed(group, true));
    const std::uint64_t before = f.commands.revision();
    const std::size_t records = f.commands.undoCount();

    REQUIRE(f.commands.autoLayout({{a, {50.0f, 20.0f}}, {b, {250.0f, 20.0f}}}).empty());
    REQUIRE(store.at(a, 50.0f, 20.0f));
    REQUIRE(store.at(b, 250.0f, 20.0f));
    REQUIRE(f.commands.revision() == before + 1);
    REQUIRE(f.commands.undoCount() == records + 1);
    REQUIRE(f.commands.undoLabel() == "Auto Layout");

    REQUIRE(f.commands.undo());
    REQUIRE(store.at(a, 10.0f, 20.0f));
    REQUIRE(store.at(b, 20.0f, 30.0f));
    REQUIRE(f.commands.undoLabel() == "Create group Front end");

    const std::uint64_t revision = f.commands.revision();
    REQUIRE_FALSE(f.commands.autoLayout({{999, {0.0f, 0.0f}}}).empty());
    REQUIRE_FALSE(f.commands.autoLayout({{a, {0.0f, 0.0f}}, {a, {1.0f, 1.0f}}}).empty());
    REQUIRE(f.commands.revision() == revision);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Node editor auto layout layers a chain and undo restores positions",
                 "[editor_commands][app][layout][auto_layout]") {
    RfSimulatorApp app;
    app.newProject();
    NodeGraphWidget &widget = app.testGraphWidget();
    IComponentEngine *generator = app.testCreateComponent("generator", 9601);
    IComponentEngine *amplifier = app.testCreateComponent("amplifier", 9602);
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    const int g = generator->graphNodeId();
    const int a = amplifier->graphNodeId();
    widget.setNodeEditorSpacePosition(g, ImVec2(500.0f, 300.0f));
    widget.setNodeEditorSpacePosition(a, ImVec2(50.0f, 400.0f));
    REQUIRE(app.testConnectLink(generator->outputPinId(), amplifier->inputPinId()).has_value());
    drawFrame(widget);

    REQUIRE(widget.canvasEditCommandAvailable(NodeGraphWidget::CanvasEditCommand::AutoLayout));
    widget.runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::AutoLayout);
    REQUIRE(widget.layoutMessage().empty());
    const ImVec2 gen_pos = widget.editorPositionForSave(g);
    const ImVec2 amp_pos = widget.editorPositionForSave(a);
    // Origin is the old top-left (50, 300); the amplifier moves one column to the right.
    REQUIRE(gen_pos.x == 50.0f);
    REQUIRE(gen_pos.y == 300.0f);
    REQUIRE(amp_pos.x > gen_pos.x);
    REQUIRE(amp_pos.y == gen_pos.y);
    REQUIRE(app.testEditorCommands().undoLabel() == "Auto Layout");

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(widget.editorPositionForSave(g).x == 500.0f);
    REQUIRE(widget.editorPositionForSave(g).y == 300.0f);
    REQUIRE(widget.editorPositionForSave(a).x == 50.0f);
    REQUIRE(widget.editorPositionForSave(a).y == 400.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Node editor copy and paste works across projects and preserves groups",
                 "[editor_commands][app][clipboard]") {
    RfSimulatorApp app;
    app.newProject();
    NodeGraphWidget &widget = app.testGraphWidget();
    IComponentEngine *generator = app.testCreateComponent("generator", 9611);
    IComponentEngine *amplifier = app.testCreateComponent("amplifier", 9612);
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    const int g = generator->graphNodeId();
    const int a = amplifier->graphNodeId();
    widget.setNodeEditorSpacePosition(g, ImVec2(100.0f, 60.0f));
    widget.setNodeEditorSpacePosition(a, ImVec2(280.0f, 120.0f));
    REQUIRE(app.testConnectLink(generator->outputPinId(), amplifier->inputPinId()).has_value());
    REQUIRE(app.testEditorCommands().setComponentParams(a, {{"gain_dB", 9.5}}).ok());
    const int group = app.testCreateGroup("Chain", {g, a});
    REQUIRE(group != -1);
    REQUIRE(app.testSetGroupCollapsed(group, false));
    drawFrame(widget);
    selectNodes(widget, {g, a});

    REQUIRE(widget.canvasEditCommandAvailable(NodeGraphWidget::CanvasEditCommand::Copy));
    REQUIRE_FALSE(widget.canvasEditCommandAvailable(NodeGraphWidget::CanvasEditCommand::Paste));
    widget.runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Copy);
    REQUIRE(widget.canvasEditCommandAvailable(NodeGraphWidget::CanvasEditCommand::Paste));

    // A new project clears the circuit but keeps the copied payload.
    app.newProject();
    REQUIRE(app.testComponents().size() == 0);
    REQUIRE(widget.canvasEditCommandAvailable(NodeGraphWidget::CanvasEditCommand::Paste));
    drawFrame(widget);
    widget.runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Paste);
    REQUIRE(app.testComponents().size() == 2);
    REQUIRE(app.testEditorCommands().undoLabel() == "Paste 2 components");

    const IComponentEngine *new_gen = nullptr;
    const IComponentEngine *new_amp = nullptr;
    for (const IComponentEngine *component : app.testComponents().all()) {
        if (component->type_name() == "generator")
            new_gen = component;
        else if (component->type_name() == "amplifier")
            new_amp = component;
    }
    REQUIRE(new_gen != nullptr);
    REQUIRE(new_amp != nullptr);
    REQUIRE(new_amp->node().inputs[0] == &new_gen->node().outputs[0]);
    REQUIRE(new_amp->serialize()["gain_dB"].get<double>() == 9.5);

    REQUIRE(app.testGraphEngine().numGroups() == 1);
    const Group &new_group = app.testGraphEngine().groups().front();
    REQUIRE(new_group.name == "Chain");
    REQUIRE_FALSE(new_group.collapsed);
    REQUIRE(new_group.member_node_ids ==
            std::vector<int>({new_gen->graphNodeId(), new_amp->graphNodeId()}));

    const ImVec2 gen_grid = widget.gridPositionForSave(new_gen->graphNodeId());
    const ImVec2 amp_grid = widget.gridPositionForSave(new_amp->graphNodeId());
    REQUIRE(std::abs((amp_grid.x - gen_grid.x) - 180.0f) < 0.01f);
    REQUIRE(std::abs((amp_grid.y - gen_grid.y) - 60.0f) < 0.01f);

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.testComponents().size() == 0);
    REQUIRE(app.testGraphEngine().numGroups() == 0);
    REQUIRE(app.testEditorCommands().redo());
    REQUIRE(app.testComponents().size() == 2);
    REQUIRE(app.testGraphEngine().numGroups() == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Copying a collapsed subcircuit block copies its members and collapse state",
                 "[editor_commands][app][clipboard]") {
    RfSimulatorApp app;
    app.newProject();
    NodeGraphWidget &widget = app.testGraphWidget();
    const int g = app.testCreateComponent("generator", 9621)->graphNodeId();
    const int a = app.testCreateComponent("amplifier", 9622)->graphNodeId();
    widget.setNodeEditorSpacePosition(g, ImVec2(100.0f, 60.0f));
    widget.setNodeEditorSpacePosition(a, ImVec2(280.0f, 120.0f));
    const int group = app.testCreateGroup("Front end", {g, a});
    REQUIRE(group != -1);
    REQUIRE(app.testSetGroupCollapsed(group, true));
    drawFrame(widget);
    drawFrame(widget);
    selectNodes(widget, {group});

    REQUIRE(widget.canvasEditCommandAvailable(NodeGraphWidget::CanvasEditCommand::Copy));
    widget.runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Copy);
    REQUIRE(widget.canvasEditCommandAvailable(NodeGraphWidget::CanvasEditCommand::Paste));

    app.newProject();
    drawFrame(widget);
    widget.runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Paste);
    REQUIRE(app.testComponents().size() == 2);
    REQUIRE(app.testGraphEngine().numGroups() == 1);
    const Group &pasted_group = app.testGraphEngine().groups().front();
    REQUIRE(pasted_group.name == "Front end");
    REQUIRE(pasted_group.collapsed);
    REQUIRE(pasted_group.member_node_ids.size() == 2);
}

TEST_CASE("copyComponents carries measured DSA state without reopening its source file",
          "[editor_commands][clipboard]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const std::filesystem::path state_file =
        std::filesystem::temp_directory_path() /
        ("editor_clipboard_dsa_" + test_temp_paths::processTag() + ".s2p");
    {
        std::ofstream out(state_file);
        out << "# GHz S MA R 50\n1 0 0 0.5 0 0 0 0 0\n2 0 0 0.5 0 0 0 0 0\n";
    }
    auto *component = f.commands.createComponent(descriptor("digital_step_attenuator").create);
    REQUIRE(component != nullptr);
    auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(component);
    REQUIRE(dsa != nullptr);
    const auto recipe = nlohmann::json::array({{{"code", 3}, {"file", state_file.string()}}});
    REQUIRE(dsa->importMeasuredStates(recipe).empty());
    dsa->setCode(3);
    const int node = dsa->graphNodeId();

    const std::string payload = f.commands.copyComponents({node});
    REQUIRE(componentClipboardIsValid(payload));
    std::filesystem::remove(state_file);

    const ComponentPasteResult pasted = f.commands.pasteComponents(payload, LayoutPoint{});
    REQUIRE(pasted.ok());
    auto *copy = dynamic_cast<DigitalStepAttenuatorEngine *>(
        f.runtime.components().find(pasted.node_ids[0]));
    REQUIRE(copy != nullptr);
    REQUIRE(copy->sparamMode());
    REQUIRE(copy->sparamDataPtr() != nullptr);
    REQUIRE(copy->code() == 3);
    REQUIRE(copy->sparamDataPtr()->interpolate(1e9, 2) != 0.0);
}

TEST_CASE_METHOD(ImGuiFixture_test_editor_commands,
                 "Node editor auto layout moves members of a collapsed subcircuit",
                 "[editor_commands][app][layout][auto_layout]") {
    RfSimulatorApp app;
    app.newProject();
    NodeGraphWidget &widget = app.testGraphWidget();
    IComponentEngine *generator = app.testCreateComponent("generator", 9631);
    IComponentEngine *amplifier = app.testCreateComponent("amplifier", 9632);
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    const int g = generator->graphNodeId();
    const int a = amplifier->graphNodeId();
    widget.setNodeEditorSpacePosition(g, ImVec2(500.0f, 300.0f));
    widget.setNodeEditorSpacePosition(a, ImVec2(600.0f, 400.0f));
    REQUIRE(app.testConnectLink(generator->outputPinId(), amplifier->inputPinId()).has_value());
    const int group = app.testCreateGroup("Front end", {g, a});
    REQUIRE(group != -1);
    REQUIRE(app.testSetGroupCollapsed(group, true));
    drawFrame(widget);
    drawFrame(widget);

    widget.runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::AutoLayout);
    REQUIRE(widget.layoutMessage().empty());
    REQUIRE(app.testEditorCommands().undoLabel() == "Auto Layout");
    const ImVec2 gen_pos = widget.editorPositionForSave(g);
    const ImVec2 amp_pos = widget.editorPositionForSave(a);
    REQUIRE(gen_pos.x == 500.0f);
    REQUIRE(gen_pos.y == 300.0f);
    REQUIRE(amp_pos.x > gen_pos.x);
    REQUIRE(amp_pos.y == 300.0f);
    drawFrame(widget);
    REQUIRE(widget.collapsedGroupBlockRendered(group));
}

TEST_CASE("copyComponents preserves S-parameter state across source edits and deletion",
          "[editor_commands][clipboard][file_state]") {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() /
        ("editor_clipboard_files_" + test_temp_paths::processTag());
    std::filesystem::create_directories(directory);
    const std::filesystem::path s2p = directory / "device.s2p";
    const auto write = [&](double gain) {
        std::ofstream out(s2p);
        out << "# GHz S MA R 50\n1 0 0 " << gain << " 0 0 0 0 0\n2 0 0 " << gain << " 20 0 0 0 0\n";
    };
    write(0.5);

    CommandFixture source;
    PositionStore source_store;
    source_store.attach(source.commands);
    auto *amplifier = dynamic_cast<AmplifierEngine *>(
        source.commands.createComponent(descriptor("amplifier").create));
    REQUIRE(amplifier != nullptr);
    amplifier->setSParamFilepath(s2p.string());
    REQUIRE(amplifier->sparamMode());
    REQUIRE(std::abs(amplifier->sparamData().interpolate(1e9, 2) - 0.5) < 1e-12);
    const std::string amplifier_payload =
        source.commands.copyComponents({amplifier->graphNodeId()});
    REQUIRE(componentClipboardIsValid(amplifier_payload));

    auto *attenuator = dynamic_cast<AttenuatorEngine *>(
        source.commands.createComponent(descriptor("attenuator").create));
    REQUIRE(attenuator != nullptr);
    attenuator->setSParamFilepath(s2p.string());
    REQUIRE(attenuator->sparamMode());
    const std::string attenuator_payload =
        source.commands.copyComponents({attenuator->graphNodeId()});
    REQUIRE(componentClipboardIsValid(attenuator_payload));

    // Edit the source file after Copy: paste must keep the copied response.
    write(0.25);
    {
        CommandFixture target;
        PositionStore target_store;
        target_store.attach(target.commands);
        const ComponentPasteResult pasted =
            target.commands.pasteComponents(amplifier_payload, LayoutPoint{10.0f, 20.0f});
        REQUIRE(pasted.ok());
        const auto *copy = dynamic_cast<const AmplifierEngine *>(
            target.runtime.components().find(pasted.node_ids[0]));
        REQUIRE(copy != nullptr);
        REQUIRE(copy->sparamMode());
        REQUIRE(copy->sparamDataPtr() != nullptr);
        REQUIRE(std::abs(copy->sparamData().interpolate(1e9, 2) - 0.5) < 1e-12);

        const ComponentPasteResult pasted_attenuator =
            target.commands.pasteComponents(attenuator_payload, LayoutPoint{30.0f, 40.0f});
        REQUIRE(pasted_attenuator.ok());
        const auto *copy_attenuator = dynamic_cast<const AttenuatorEngine *>(
            target.runtime.components().find(pasted_attenuator.node_ids[0]));
        REQUIRE(copy_attenuator != nullptr);
        REQUIRE(copy_attenuator->sparamMode());
        REQUIRE(copy_attenuator->sparamDataPtr() != nullptr);
        REQUIRE(std::abs(copy_attenuator->sparamData().interpolate(1e9, 2) - 0.5) < 1e-12);
    }

    // Remove the source file: paste must still restore the copied response.
    std::filesystem::remove(s2p);
    {
        CommandFixture target;
        PositionStore target_store;
        target_store.attach(target.commands);
        const ComponentPasteResult pasted =
            target.commands.pasteComponents(amplifier_payload, LayoutPoint{});
        REQUIRE(pasted.ok());
        const auto *copy = dynamic_cast<const AmplifierEngine *>(
            target.runtime.components().find(pasted.node_ids[0]));
        REQUIRE(copy != nullptr);
        REQUIRE(copy->sparamMode());
        REQUIRE(copy->sparamDataPtr() != nullptr);
        REQUIRE(std::abs(copy->sparamData().interpolate(1e9, 2) - 0.5) < 1e-12);

        const ComponentPasteResult pasted_attenuator =
            target.commands.pasteComponents(attenuator_payload, LayoutPoint{});
        REQUIRE(pasted_attenuator.ok());
        const auto *copy_attenuator = dynamic_cast<const AttenuatorEngine *>(
            target.runtime.components().find(pasted_attenuator.node_ids[0]));
        REQUIRE(copy_attenuator != nullptr);
        REQUIRE(copy_attenuator->sparamMode());
        REQUIRE(copy_attenuator->sparamDataPtr() != nullptr);
        REQUIRE(std::abs(copy_attenuator->sparamData().interpolate(1e9, 2) - 0.5) < 1e-12);
    }
    std::filesystem::remove_all(directory);
}

TEST_CASE("copyComponents preserves AMP and AMP-F file state across source edits and deletion",
          "[editor_commands][clipboard][file_state]") {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() /
        ("editor_clipboard_amp_files_" + test_temp_paths::processTag());
    std::filesystem::create_directories(directory);
    const std::filesystem::path amp_path = directory / "legacy.amp";
    const std::filesystem::path ampf_path = directory / "table.ampf";
    const std::string network = "S RI R 50\nFREQ GHZ\n1.0 0.5 0.0 2.0 0.0 0.0 0.0 0.3 0.0\n";
    const auto writeAmp = [&](double oip3_dBm) {
        std::ofstream out(amp_path);
        out << network << "OIP3 dBm\nFREQ GHZ\n1.0 " << oip3_dBm << "\n1.3 " << oip3_dBm << "\n";
    };
    const auto writeAmpf = [&](double oip3_dBm, const char *device) {
        std::ofstream out(ampf_path);
        out << "# amp-f v1\nDEVICE " << device << "\n# COLUMNS: OIP3_dBm OIP2_dBm\nBEGIN\n1000 "
            << oip3_dBm << " NaN\n1300 " << oip3_dBm << " NaN\nEND\n";
    };
    writeAmp(10.0);
    writeAmpf(30.0, "TEST");

    CommandFixture source;
    PositionStore source_store;
    source_store.attach(source.commands);
    auto *amplifier = dynamic_cast<AmplifierEngine *>(
        source.commands.createComponent(descriptor("amplifier").create));
    REQUIRE(amplifier != nullptr);
    amplifier->setAmpFilepath(amp_path.string());
    amplifier->setAmpfFilepath(ampf_path.string());
    REQUIRE(amplifier->ampLoaded());
    REQUIRE(amplifier->ampfLoaded());
    REQUIRE(amplifier->ampData()->oip3.has_value());
    REQUIRE(amplifier->ampData()->oip3->points.front().dBm == 10.0);
    REQUIRE(amplifier->ampfData()->part_number == "TEST");
    const int oip3_column = amplifier->ampfData()->columnIndex("OIP3_dBm");
    const int oip2_column = amplifier->ampfData()->columnIndex("OIP2_dBm");
    REQUIRE(oip3_column >= 0);
    REQUIRE(oip2_column >= 0);
    REQUIRE(amplifier->activeAmpfBlock() != nullptr);
    REQUIRE(amplifier->activeAmpfBlock()->valueAt(static_cast<std::size_t>(oip3_column), 1.0e9) ==
            30.0);
    REQUIRE(std::isnan(
        amplifier->activeAmpfBlock()->valueAt(static_cast<std::size_t>(oip2_column), 1.0e9)));
    const std::string payload = source.commands.copyComponents({amplifier->graphNodeId()});
    REQUIRE(componentClipboardIsValid(payload));

    const auto check_pasted = [&](const std::string &clipboard) {
        CommandFixture target;
        PositionStore target_store;
        target_store.attach(target.commands);
        const ComponentPasteResult pasted =
            target.commands.pasteComponents(clipboard, LayoutPoint{});
        REQUIRE(pasted.ok());
        const auto *copy = dynamic_cast<const AmplifierEngine *>(
            target.runtime.components().find(pasted.node_ids[0]));
        REQUIRE(copy != nullptr);
        REQUIRE(copy->ampLoaded());
        REQUIRE(copy->ampfLoaded());
        REQUIRE(copy->ampData()->oip3.has_value());
        REQUIRE(copy->ampData()->oip3->points.front().dBm == 10.0);
        REQUIRE(copy->ampfData()->part_number == "TEST");
        REQUIRE(copy->ampfBlockSelected());
        const int column = copy->ampfData()->columnIndex("OIP3_dBm");
        const int missing_column = copy->ampfData()->columnIndex("OIP2_dBm");
        REQUIRE(column >= 0);
        REQUIRE(missing_column >= 0);
        REQUIRE(copy->activeAmpfBlock()->valueAt(static_cast<std::size_t>(column), 1.0e9) == 30.0);
        REQUIRE(std::isnan(
            copy->activeAmpfBlock()->valueAt(static_cast<std::size_t>(missing_column), 1.0e9)));
    };

    // Edit the files after Copy: paste must keep the copied tables.
    writeAmp(50.0);
    writeAmpf(70.0, "CHANGED");
    check_pasted(payload);

    // Delete the files after Copy: paste must still restore both tables.
    std::filesystem::remove(amp_path);
    std::filesystem::remove(ampf_path);
    check_pasted(payload);
    std::filesystem::remove_all(directory);
}

TEST_CASE("pasteComponents refuses an invalid file-backed state and rolls back",
          "[editor_commands][clipboard][file_state]") {
    CommandFixture f;
    PositionStore store;
    store.attach(f.commands);
    const CircuitRuntime::IdCounters counters = f.runtime.idCounters();
    nlohmann::json payload = {
        {"format", "rf-simulator-components"},
        {"version", 1},
        {"components",
         nlohmann::json::array({nlohmann::json{{"type", "generator"},
                                               {"params", nlohmann::json::object()},
                                               {"file_state", nlohmann::json{{"kind", "bad"}}},
                                               {"pos", nlohmann::json{{"x", 0.0}, {"y", 0.0}}}}})},
        {"links", nlohmann::json::array()}};
    const ComponentPasteResult result = f.commands.pasteComponents(payload.dump(), {});
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.error.find("invalid file-backed state") != std::string::npos);
    REQUIRE(f.runtime.components().size() == 0);
    REQUIRE(f.runtime.graph().nodes().empty());
    REQUIRE(f.runtime.graph().links().empty());
    REQUIRE(f.runtime.idCounters() == counters);
    REQUIRE(f.commands.revision() == 0);
    REQUIRE(f.commands.undoCount() == 0);
    REQUIRE(store.positions.empty());
}
