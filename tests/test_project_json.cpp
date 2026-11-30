#include "amplifier_engine.h"
#include "app.h"
#include "ideal_filter_engine.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "project_serializer.h"
#include "signal_generator_engine.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

using nlohmann::json;

struct ImGuiFixture {
    ImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

namespace {
std::filesystem::path tempPath(const std::string &suffix) {
    return std::filesystem::temp_directory_path() /
           ("test_project_json_" + test_temp_paths::processTag() + suffix + ".rfsim");
}

std::string readBytes(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// The app saves these panels to the shared app.ini when it is destroyed. Capture them
// on construction and restore them when the scope ends, so a case that changes them
// leaves app.ini as it found it. Declare it after the app: destructors run in reverse
// order, so the restore runs before the app saves, including when a REQUIRE throws.
class ScopedWindowState {
  public:
    explicit ScopedWindowState(RfSimulatorApp &app)
        : m_app(app), m_log(app.m_show_log), m_spectrum(app.m_show_spectrum),
          m_properties(app.m_show_properties), m_node_editor(app.m_show_node_editor) {}
    ~ScopedWindowState() {
        m_app.m_show_log = m_log;
        m_app.m_show_spectrum = m_spectrum;
        m_app.m_show_properties = m_properties;
        m_app.m_show_node_editor = m_node_editor;
    }
    ScopedWindowState(const ScopedWindowState &) = delete;
    ScopedWindowState &operator=(const ScopedWindowState &) = delete;

  private:
    RfSimulatorApp &m_app;
    bool m_log;
    bool m_spectrum;
    bool m_properties;
    bool m_node_editor;
};
} // namespace

TEST_CASE_METHOD(ImGuiFixture, "save writes toJson plus the project name", "[project_json]") {
    const auto path = tempPath("_save");
    RfSimulatorApp app;
    auto &generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
    generator.addTone(123.0e6, -17.0);

    json expected = app.testProjectSerializer().toJson({path.parent_path(), true});
    expected["name"] = path.stem().string();
    app.saveProject(path.string());

    CHECK(readBytes(path) == expected.dump(2));
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture, "Checkpoint snapshots keep S-parameter paths verbatim",
                 "[project_json]") {
    RfSimulatorApp app;
    app.newProject(); // The app constructor seeds a default demo circuit.
    const std::string source_path =
        (std::filesystem::path(PROJECT_SOURCE_DIR) /
         "component_data/amplifiers/adm-3844psm/ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p")
            .string();
    auto &amplifier = static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 10001));
    amplifier.setSParamFilepath(source_path);
    REQUIRE(amplifier.sparamMode());

    const json snapshot = app.testProjectSerializer().toJson({std::nullopt, false});
    REQUIRE(snapshot.at("components").size() == 1);
    CHECK(snapshot.at("components").at(0).at("params").at("sparam_filepath") == source_path);

    app.newProject();
    REQUIRE(app.componentCount() == 0);
    REQUIRE(app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));

    const auto restored = app.testComponents().byType<AmplifierEngine>();
    REQUIRE(restored.size() == 1);
    CHECK(restored[0]->sparamMode());
    CHECK(restored[0]->sparamFilepath() == source_path);
}

TEST_CASE_METHOD(ImGuiFixture, "fromJson can leave window state alone", "[project_json]") {
    RfSimulatorApp app;
    ScopedWindowState restore_window_state(app);
    app.m_show_log = true;
    app.m_show_spectrum = false;
    app.m_show_properties = false;
    app.m_show_node_editor = true;

    json snapshot = app.testProjectSerializer().toJson({std::nullopt, false});
    snapshot["window_state"] = {
        {"log", false}, {"spectrum_analyzer", true}, {"properties", true}, {"node_editor", false}};

    REQUIRE(app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));
    CHECK(app.m_show_log);
    CHECK_FALSE(app.m_show_spectrum);
    CHECK_FALSE(app.m_show_properties);
    CHECK(app.m_show_node_editor);
}

TEST_CASE_METHOD(ImGuiFixture, "fromJson ignores window-state shape when disabled",
                 "[project_json]") {
    RfSimulatorApp app;
    ScopedWindowState restore_window_state(app);
    app.newProject();
    app.m_show_log = false;

    json snapshot = app.testProjectSerializer().toJson({std::nullopt, false});
    snapshot["window_state"] = 7;

    REQUIRE(app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));
    CHECK_FALSE(app.m_show_log);
}

TEST_CASE_METHOD(ImGuiFixture, "fromJson replaces the project like a load", "[project_json]") {
    RfSimulatorApp app;
    app.newProject(); // The app constructor seeds a default demo circuit.
    auto &old_generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
    old_generator.addTone(80.0e6, -20.0);

    json snapshot = app.testProjectSerializer().toJson({std::nullopt, false});
    snapshot["components"].at(0)["params"]["tones"] =
        json::array({json{{"freq_Hz", 250.0e6}, {"power_dBm", -9.0}, {"phase_deg", 37.0}}});

    app.newProject();
    auto &old_amplifier =
        static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 10002));
    (void)old_amplifier;
    const auto before = app.testProjectSerializer().toJson({std::nullopt, false});
    REQUIRE(before.at("components").size() == 1);
    CHECK(before.at("components").at(0).at("type") != snapshot.at("components").at(0).at("type"));
    const auto epoch_before = app.testProjectEpoch();
    REQUIRE(app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));
    CHECK(app.testProjectEpoch() == epoch_before + 1);

    const auto restored = app.testComponents().byType<SignalGeneratorEngine>();
    REQUIRE(restored.size() == 1);
    CHECK(restored[0]->tones().size() == 1);
    CHECK(restored[0]->tones()[0].freq_Hz == 250.0e6);
    CHECK(restored[0]->tones()[0].power_dBm == -9.0);
    CHECK(app.testComponents().byType<AmplifierEngine>().empty());
    CHECK(app.componentCount() == 1);
}

TEST_CASE_METHOD(ImGuiFixture,
                 "Project load refuses an inverted ideal filter band and keeps the open project",
                 "[project_json]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const auto before = app.testProjectSerializer().toJson({std::nullopt, false});
    const auto epoch_before = app.testProjectEpoch();

    // A file holding a valid generator and an inverted BPF. Skipping the filter would
    // drop it and its links from the next save, so the whole file must be refused.
    json snapshot = before;
    snapshot["components"].push_back(
        {{"type", "IdealFilter"},
         {"params", {{"filter_type", "BPF"}, {"fc_low_Hz", 200e6}, {"fc_high_Hz", 100e6}}}});
    CHECK_FALSE(
        app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));

    CHECK_FALSE(app.testProjectSerializer().lastLoadReset());
    CHECK(app.testProjectEpoch() == epoch_before);
    CHECK(app.componentCount() == 1);
    CHECK(app.testProjectSerializer().toJson({std::nullopt, false}).at("components") ==
          before.at("components"));
    CHECK(app.testComponents().byType<IdealFilterEngine>().empty());
}

TEST_CASE_METHOD(ImGuiFixture,
                 "Project load refuses an inverted filter record under its registry key",
                 "[project_json]") {
    // The registry accepts "filter" as well as "IdealFilter" for the same descriptor. Both
    // spellings must hit the refusal, or the record is skipped and its links are lost.
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const auto before = app.testProjectSerializer().toJson({std::nullopt, false});

    json snapshot = before;
    snapshot["components"].push_back(
        {{"type", "filter"},
         {"params", {{"filter_type", "BPF"}, {"fc_low_Hz", 200e6}, {"fc_high_Hz", 100e6}}}});
    CHECK_FALSE(
        app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));
    CHECK(app.componentCount() == 1);
    CHECK(app.testProjectSerializer().toJson({std::nullopt, false}).at("components") ==
          before.at("components"));
}

TEST_CASE_METHOD(ImGuiFixture, "fromJson reads a v1 file as one implicit Main graph record",
                 "[project_json][graphs]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    json snapshot = app.testProjectSerializer().toJson({std::nullopt, false});

    REQUIRE(app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));
    const GraphCollection &collection = app.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 1);
    CHECK(collection.active == 0);
    CHECK(collection.graphs[0].name == "Main");
    CHECK(collection.graphs[0].state.at("components") == snapshot.at("components"));
    CHECK(collection.graphs[0].state.at("links") == snapshot.at("links"));
    // The record carries only the graph-scoped payload; app-level sections
    // (version, window_state, receiver_requirements, rf_budget) stay on the
    // root (graph_record.h contract).
    for (const char *key : {"version", "window_state", "receiver_requirements", "rf_budget"})
        CHECK_FALSE(collection.graphs[0].state.contains(key));
    CHECK(collection.graphs[0].state.contains("graph_state"));
}

TEST_CASE_METHOD(ImGuiFixture,
                 "fromJson detects v2 by the graphs key and restores the active record",
                 "[project_json][graphs]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const json live = app.testProjectSerializer().toJson({std::nullopt, false});

    json root;
    root["version"] = 2;
    root["graphs"] = json::array({{{"name", "Main"}, {"state", live}},
                                  {{"name", "Spare"},
                                   {"state",
                                    {{"components", json::array()},
                                     {"links", json::array()},
                                     {"probe_pins", json::array()},
                                     {"groups", json::array()},
                                     {"network_analyzer", json::object()},
                                     {"graph_state", json::object()}}}}});
    root["active_graph"] = 1;

    const auto epoch_before = app.testProjectEpoch();
    REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "checkpoint"));
    CHECK(app.testProjectEpoch() == epoch_before + 1);
    CHECK(app.componentCount() == 0); // the active record is the empty Spare graph

    const GraphCollection &collection = app.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 2);
    CHECK(collection.active == 1);
    CHECK(collection.graphs[0].name == "Main");
    CHECK(collection.graphs[1].name == "Spare");
    CHECK(collection.graphs[0].state.at("components") == live.at("components"));
    CHECK(collection.graphs[0].state.at("graph_state") == live.at("graph_state"));
}

TEST_CASE_METHOD(ImGuiFixture, "Malformed v2 graphs sections refuse the load",
                 "[project_json][graphs]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const auto before = app.testProjectSerializer().toJson({std::nullopt, false});
    const auto epoch_before = app.testProjectEpoch();

    const auto fails = [&](json root) {
        REQUIRE_FALSE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "t"));
    };
    fails(json{{"version", 2}, {"graphs", 5}});
    fails(json{{"version", 2}, {"graphs", json::array({json{{"state", before}}})}});
    fails(json{{"version", 2}, {"graphs", json::array({json{{"name", "A"}, {"state", 7}}})}});
    fails(json{{"version", 2},
               {"graphs", json::array({json{{"name", "A"}, {"state", before}}})},
               {"active_graph", 3}});
    fails(json{{"version", 2},
               {"graphs", json::array({json{{"name", "A"}, {"state", before}}})},
               {"active_graph", "x"}});

    // An empty graphs array has no record to index: it must refuse the load
    // before the unchecked const array index, not fall back to record 0.
    fails(json{{"version", 2}, {"graphs", json::array()}});
    fails(json{{"version", 2}, {"graphs", json::array()}, {"active_graph", 0}});

    CHECK_FALSE(app.testProjectSerializer().lastLoadReset());
    CHECK(app.testProjectEpoch() == epoch_before);
    CHECK(app.componentCount() == 1);
}

TEST_CASE_METHOD(ImGuiFixture, "A v2 record with a wrong-shaped state section resets and fails",
                 "[project_json][graphs]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);

    json root;
    root["version"] = 2;
    root["graphs"] =
        json::array({json{{"name", "A"}, {"state", {{"components", 5}}}},
                     json{{"name", "B"},
                          {"state", app.testProjectSerializer().toJson({std::nullopt, false})}}});
    root["active_graph"] = 0;

    REQUIRE_FALSE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "t"));
    CHECK(app.testProjectSerializer().lastLoadReset());
    CHECK(app.componentCount() == 0);
}

TEST_CASE_METHOD(ImGuiFixture, "A v2 file with a malformed top-level window_state resets and fails",
                 "[project_json][graphs]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const auto before = app.testProjectSerializer().toJson({std::nullopt, false});

    // window_state is app-level file state: its shape gate sits on the file
    // root for both shapes, so a wrong section resets to the empty state and
    // fails (issue #113 — the stale save target must not survive a reset).
    // ScopedWindowState keeps the flag mutation off app.ini.
    ScopedWindowState restore_window_state(app);
    CHECK_FALSE(app.testProjectSerializer().fromJson(
        json{{"version", 2},
             {"graphs", json::array({json{{"name", "A"}, {"state", before}}})},
             {"window_state", 5}},
        {std::nullopt, true}, "checkpoint"));
    CHECK(app.testProjectSerializer().lastLoadReset());
    CHECK(app.componentCount() == 0);
}

TEST_CASE_METHOD(ImGuiFixture, "switchGraph captures the live graph and restores the target",
                 "[project_json][graphs][switch]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const json live = app.testProjectSerializer().toJson({std::nullopt, false});

    json root;
    root["version"] = 2;
    root["graphs"] = json::array({{{"name", "Main"}, {"state", live}},
                                  {{"name", "Spare"},
                                   {"state",
                                    {{"components", json::array()},
                                     {"links", json::array()},
                                     {"probe_pins", json::array()},
                                     {"groups", json::array()},
                                     {"network_analyzer", json::object()},
                                     {"graph_state", json::object()}}}}});
    root["active_graph"] = 0;
    REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "checkpoint"));
    REQUIRE(app.componentCount() == 1);

    // The user edits the live graph; the switch must land those edits in the
    // record they belong to, then bring the target back live.
    const auto revision_before = app.projectRevision();
    const auto epoch_before = app.testProjectEpoch();
    REQUIRE(app.testProjectSerializer().switchGraph(1));
    CHECK(app.testProjectEpoch() == epoch_before + 1);
    CHECK(app.projectRevision() == revision_before); // a switch is not an edit

    const GraphCollection &collection = app.testProjectSerializer().graphCollection();
    REQUIRE(collection.active == 1);
    CHECK(collection.graphs[1].name == "Spare");
    CHECK(collection.graphs[0].state.at("components") == live.at("components"));
    CHECK(app.componentCount() == 0); // the Spare record was empty

    // Switching back restores the captured generator.
    REQUIRE(app.testProjectSerializer().switchGraph(0));
    CHECK(app.testProjectEpoch() == epoch_before + 2);
    CHECK(collection.active == 0);
    CHECK(app.componentCount() == 1);
    const auto gens = app.testComponents().byType<SignalGeneratorEngine>();
    REQUIRE(gens.size() == 1);
    // The switch rebuilds the runtime like a load: ids restart per record.
    CHECK(gens[0]->graphNodeId() == 1);
}

TEST_CASE_METHOD(ImGuiFixture, "switchGraph preserves the dirty state and clears undo",
                 "[project_json][graphs][switch]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const json live = app.testProjectSerializer().toJson({std::nullopt, false});
    json root;
    root["version"] = 2;
    root["graphs"] = json::array({{{"name", "Main"}, {"state", live}},
                                  {{"name", "Spare"},
                                   {"state",
                                    {{"components", json::array()},
                                     {"links", json::array()},
                                     {"probe_pins", json::array()},
                                     {"groups", json::array()},
                                     {"network_analyzer", json::object()},
                                     {"graph_state", json::object()}}}}});
    root["active_graph"] = 0;
    REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "checkpoint"));
    REQUIRE(app.componentCount() == 1);

    // A clean project stays clean: a pure switch is not an edit and never
    // claims a clean point for unsaved work it only holds in memory. The
    // fixture setup above dirtied the project (testCreateComponent is a real
    // editor edit), so the case restores the clean point first.
    app.testEditorCommands().markClean();
    REQUIRE_FALSE(app.isDirty());
    REQUIRE(app.switchGraph(1));
    CHECK_FALSE(app.isDirty());

    // A dirty project stays dirty, so unsaved edits in the previous graph are
    // never silently discarded by a later save or close.
    app.testMakeDirty();
    REQUIRE(app.switchGraph(0));
    CHECK(app.isDirty());

    // Undo does not cross graphs: the history starts over on the new graph,
    // like New and a project load.
    CHECK_FALSE(app.testEditorCommands().canUndo());
}

TEST_CASE_METHOD(ImGuiFixture, "switchGraph refuses an invalid record and keeps the live graph",
                 "[project_json][graphs][switch]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const json live = app.testProjectSerializer().toJson({std::nullopt, false});
    json root;
    root["version"] = 2;
    // Record 1 holds an inverted BPF band: validateRecordForSwitch must refuse
    // it before any capture or reset.
    root["graphs"] = json::array(
        {{{"name", "Main"}, {"state", live}},
         {{"name", "Bad"},
          {"state",
           {{"components",
             json::array(
                 {json{{"type", "IdealFilter"},
                       {"params",
                        {{"filter_type", "BPF"}, {"fc_low_Hz", 200e6}, {"fc_high_Hz", 100e6}}}}})},
            {"links", json::array()},
            {"probe_pins", json::array()},
            {"groups", json::array()},
            {"network_analyzer", json::object()},
            {"graph_state", json::object()}}}}});
    root["active_graph"] = 0;
    REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "checkpoint"));
    REQUIRE(app.componentCount() == 1);
    const auto epoch_before = app.testProjectEpoch();
    const auto revision_before = app.projectRevision();

    CHECK_FALSE(app.testProjectSerializer().switchGraph(1));
    CHECK(app.testProjectEpoch() == epoch_before);
    CHECK(app.projectRevision() == revision_before);
    CHECK(app.componentCount() == 1);
    // The refusal left the collection untouched: still active 0, and the bad
    // record was not overwritten by the capture.
    const GraphCollection &collection = app.testProjectSerializer().graphCollection();
    CHECK(collection.active == 0);
    CHECK(collection.graphs[1].state.at("components").size() == 1);

    // Out-of-range targets are refused too.
    CHECK_FALSE(app.testProjectSerializer().switchGraph(2));
    CHECK_FALSE(app.testProjectSerializer().switchGraph(-1));
    CHECK(app.componentCount() == 1);

    // The active record is refused: a no-op switch is a refusal, so a caller
    // can never mistake it for a performed switch, and the app-level wrapper
    // must not run its clearHistory/clearCheckpoints ceremony for it.
    CHECK_FALSE(app.testProjectSerializer().switchGraph(0));
    CHECK(collection.active == 0);
    CHECK(app.componentCount() == 1);
}

TEST_CASE_METHOD(ImGuiFixture, "Graph collection management ops and refusal rules",
                 "[project_json][graphs][manage]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const GraphCollection &collection = app.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 1);
    REQUIRE(collection.active == 0);

    // Add appends an empty record and leaves the live circuit untouched.
    CHECK(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(collection.graphs.size() == 2);
    CHECK(collection.graphs[1].name == "Spare");
    CHECK(collection.graphs[1].state.is_object());
    CHECK(collection.active == 0);
    CHECK(app.componentCount() == 1);

    // Refusals: duplicate and blank names leave the collection untouched.
    CHECK_FALSE(app.testProjectSerializer().addGraph("Spare"));
    CHECK_FALSE(app.testProjectSerializer().addGraph(""));
    CHECK(collection.graphs.size() == 2);

    // Duplicate copies another record under a new name; the copy is not live.
    CHECK(app.testProjectSerializer().duplicateGraph(1, "Spare Copy"));
    REQUIRE(collection.graphs.size() == 3);
    CHECK(collection.graphs[2].name == "Spare Copy");
    CHECK(collection.graphs[2].state == collection.graphs[1].state);
    CHECK(collection.active == 0);
    CHECK(app.componentCount() == 1);
    CHECK_FALSE(app.testProjectSerializer().duplicateGraph(9, "Nine"));
    CHECK(collection.graphs.size() == 3);

    // Duplicating the active record captures the live circuit into the copy,
    // including edits made since the last switch.
    app.testCreateComponent("amplifier", 10102);
    CHECK(app.testProjectSerializer().duplicateGraph(0, "Main Copy"));
    REQUIRE(collection.graphs.size() == 4);
    CHECK(collection.graphs[3].name == "Main Copy");
    CHECK(collection.graphs[3].state.is_object());
    CHECK(collection.graphs[3].state.at("components").size() == 2);
    CHECK(collection.active == 0);
    CHECK(app.componentCount() == 2);

    // Rename changes the record's name only; duplicate and blank are refused.
    CHECK(app.testProjectSerializer().renameGraph(2, "Third Renamed"));
    CHECK(collection.graphs[2].name == "Third Renamed");
    CHECK(app.componentCount() == 2);
    CHECK_FALSE(app.testProjectSerializer().renameGraph(9, "Nine"));
    CHECK_FALSE(app.testProjectSerializer().renameGraph(2, "Main"));
    CHECK_FALSE(app.testProjectSerializer().renameGraph(2, ""));
    CHECK(collection.graphs[2].name == "Third Renamed");

    // Removing an inactive record drops it; indices shift and the active
    // index follows its record.
    CHECK(app.testProjectSerializer().removeGraph(2));
    REQUIRE(collection.graphs.size() == 3);
    CHECK(collection.graphs[0].name == "Main");
    CHECK(collection.graphs[1].name == "Spare");
    CHECK(collection.graphs[2].name == "Main Copy");
    CHECK(collection.active == 0);
    CHECK(app.componentCount() == 2);
    CHECK_FALSE(app.testProjectSerializer().removeGraph(9));

    // Removing the active record activates the next one, without capturing
    // the abandoned circuit: the removed graph's work is gone for good.
    CHECK(app.testProjectSerializer().removeGraph(0));
    REQUIRE(collection.graphs.size() == 2);
    CHECK(collection.active == 0);
    CHECK(collection.graphs[0].name == "Spare");
    CHECK(app.componentCount() == 0); // the Spare record is empty: the live graph follows
    CHECK(collection.graphs[1].name == "Main Copy");

    // Removing down to the last record: the final removal is refused.
    CHECK(app.testProjectSerializer().removeGraph(1));
    REQUIRE(collection.graphs.size() == 1);
    CHECK_FALSE(app.testProjectSerializer().removeGraph(0));
    CHECK(collection.graphs.size() == 1);
}
