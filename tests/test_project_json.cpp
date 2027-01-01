#include "amplifier_engine.h"
#include "app.h"
#include "component_guid.h"
#include "ideal_filter_engine.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "project_file_test_support.h"
#include "project_serializer.h"
#include "receiver_requirements.h"
#include "rf_budget.h"
#include "signal_generator_engine.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

using nlohmann::json;

struct ImGuiFixture_test_project_json {
    ImGuiFixture_test_project_json() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_project_json() {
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "save writes the document part as toJson",
                 "[project_json]") {
    const auto path = tempPath("_save");
    RfSimulatorApp app;
    app.newProject(); // seed the "Main" record so the save splits the graph payload
    auto &generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
    generator.addTone(123.0e6, -17.0);

    const json expected = app.testProjectSerializer().toJson({path.parent_path(), true});
    app.saveProject(path.string());

    // The container reassembles to exactly the toJson() bytes: the graph
    // payload travels in a per-graph part and the file stem in the manifest,
    // but the document a consumer reads is unchanged.
    CHECK(project_file_test_support::readSavedDocument(path).dump(2) == expected.dump(2));
    const json document_part =
        project_file_test_support::readJsonFile(project_file_test_support::documentPartPath(path));
    CHECK_FALSE(document_part.contains("components")); // payload lives in the graph part
    CHECK_FALSE(document_part.contains("graph_id"));
    const json manifest = project_file_test_support::readJsonFile(path);
    CHECK(manifest.at("name") == path.stem().string());
    std::filesystem::remove(path);
    std::filesystem::remove_all(project_file_test_support::partsDirectory(path));
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "Checkpoint snapshots keep S-parameter paths verbatim", "[project_json]") {
    RfSimulatorApp app;
    app.newProject(); // The app constructor seeds a default demo circuit.
    const std::string source_path =
        (std::filesystem::path(PROJECT_SOURCE_DIR) /
         "component_data/library/amplifiers/marki/ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p")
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "fromJson can leave window state alone",
                 "[project_json]") {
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "fromJson ignores window-state shape when disabled", "[project_json]") {
    RfSimulatorApp app;
    ScopedWindowState restore_window_state(app);
    app.newProject();
    app.m_show_log = false;

    json snapshot = app.testProjectSerializer().toJson({std::nullopt, false});
    snapshot["window_state"] = 7;

    REQUIRE(app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));
    CHECK_FALSE(app.m_show_log);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "fromJson replaces the project like a load",
                 "[project_json]") {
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "fromJson reads a v1 file as one implicit Main graph record",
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "Malformed v2 graphs sections refuse the load",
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "A v2 record with a wrong-shaped state section resets and fails",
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "A v2 file with a malformed top-level window_state resets and fails",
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "switchGraph captures the live graph and restores the target",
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "switchGraph preserves the dirty state and clears undo",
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "switchGraph refuses an invalid record and keeps the live graph",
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "save writes the v2 format with graphs and active_graph",
                 "[project_json][graphs][write]") {
    const auto path = tempPath("_save_v2");
    RfSimulatorApp app;
    app.newProject();
    auto &generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
    generator.addTone(123.0e6, -17.0);
    // App-level data stays top-level, not inside any graph record.
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    config.gain = ReceiverGainLimits{10.0, 20.0};
    app.testSetSingleModeRequirements(config);
    RfBudget budget;
    budget.point_count = 5;
    RfBudgetStage stage;
    stage.name = "LNA";
    stage.type = "amplifier";
    stage.params = {{"gain_dB", 10.0}, {"nf_dB", 2.0}};
    stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
    budget.stages.push_back(stage);
    budget.outputs = {{"RX", "LNA", 0}};
    budget.modes = {{1, {}}};
    app.testRfBudget() = budget;
    // A second record so the file must carry the graphs array.
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));

    REQUIRE(app.saveProject(path.string()));

    json file = project_file_test_support::readSavedDocument(path);
    REQUIRE(file.at("version") == 2);
    REQUIRE(file.contains("graphs"));
    REQUIRE(file["graphs"].is_array());
    REQUIRE(file["graphs"].size() == 2);
    CHECK(file["graphs"][0].at("name") == "Main");
    CHECK(file["graphs"][1].at("name") == "Spare");
    REQUIRE(file["graphs"][0]["state"].is_object());
    CHECK(file["graphs"][0]["state"].at("components").size() == 1);
    CHECK(file["graphs"][0]["state"].at("components")[0].at("type") == "SignalGenerator");
    // App-level sections stay on the file root, outside every record.
    CHECK(file.contains("receiver_requirements"));
    CHECK(file.contains("rf_budget"));
    CHECK(file["graphs"][0]["state"].contains("graph_state"));
    for (const json &entry : file["graphs"]) {
        CHECK_FALSE(entry["state"].contains("receiver_requirements"));
        CHECK_FALSE(entry["state"].contains("rf_budget"));
    }
    CHECK(file.at("active_graph") == 0);

    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "v2 round trip preserves records through save and load",
                 "[project_json][graphs][write]") {
    const auto path = tempPath("_roundtrip_v2");
    RfSimulatorApp app;
    app.newProject();
    auto &generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
    generator.addTone(123.0e6, -17.0);
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(app.saveProject(path.string()));

    RfSimulatorApp app2;
    REQUIRE(app2.loadProject(path.string()));
    const GraphCollection &collection = app2.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 2);
    CHECK(collection.active == 0);
    CHECK(collection.graphs[0].name == "Main");
    CHECK(collection.graphs[1].name == "Spare");
    CHECK(app2.componentCount() == 1);
    const auto gens = app2.testComponents().byType<SignalGeneratorEngine>();
    REQUIRE(gens.size() == 1);
    REQUIRE(gens[0]->toneCount() == 1);
    CHECK(gens[0]->tones()[0].freq_Hz == 123.0e6);
    CHECK(gens[0]->tones()[0].power_dBm == -17.0);

    // Edits made in the live graph land in their record on the next save.
    REQUIRE(app2.testProjectSerializer().switchGraph(1));
    REQUIRE(app2.testCreateComponent("amplifier", 10002) != nullptr);
    REQUIRE(app2.saveProject(path.string()));

    RfSimulatorApp app3;
    REQUIRE(app3.loadProject(path.string()));
    const GraphCollection &after = app3.testProjectSerializer().graphCollection();
    REQUIRE(after.graphs.size() == 2);
    CHECK(after.active == 1);          // active_graph followed the save-time active record
    CHECK(app3.componentCount() == 1); // the Spare graph is live now
    CHECK(after.graphs[0].state.at("components").size() == 1); // Main kept the generator
    const auto amps = app3.testComponents().byType<AmplifierEngine>();
    REQUIRE(amps.size() == 1);

    // Switching back to Main restores its stored generator.
    REQUIRE(app3.testProjectSerializer().switchGraph(0));
    CHECK(app3.testComponents().byType<SignalGeneratorEngine>().size() == 1);
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "save keeps the v1 shape when one default-Main record exists",
                 "[project_json][graphs][write]") {
    const auto path = tempPath("_save_single");
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10001);
    REQUIRE(app.saveProject(path.string()));
    json file = project_file_test_support::readSavedDocument(path);
    // A single default-Main collection is the v1 shape: byte-identical to
    // previous saves, so existing consumers keep reading it.
    REQUIRE(file.at("version") == 1);
    CHECK_FALSE(file.contains("graphs"));
    CHECK(file.at("components").size() == 1);
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "a renamed single graph record saves as v2",
                 "[project_json][graphs][write]") {
    const auto path = tempPath("_save_renamed");
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10001);
    REQUIRE(app.testProjectSerializer().renameGraph(0, "RF"));
    REQUIRE(app.saveProject(path.string()));
    json file = project_file_test_support::readSavedDocument(path);
    REQUIRE(file.at("version") == 2);
    REQUIRE(file["graphs"].size() == 1);
    CHECK(file["graphs"][0].at("name") == "RF");
    CHECK(file.at("active_graph") == 0);
    CHECK(file["graphs"][0]["state"].at("components").size() == 1);

    // The name survives the reload.
    RfSimulatorApp app2;
    REQUIRE(app2.loadProject(path.string()));
    const GraphCollection &collection = app2.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 1);
    CHECK(collection.graphs[0].name == "RF");
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "loading an old v1 file yields one implicit Main graph",
                 "[project_json][graphs][write]") {
    const auto path = tempPath("_load_v1");
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << R"({
          "version": 1,
          "name": "old",
          "components": [
            {"type": "SignalGenerator",
             "params": {"tones": [{"freq_Hz": 100e6, "power_dBm": -20.0, "phase_deg": 0.0}]}}
          ],
          "links": [],
          "probe_pins": [],
          "groups": [],
          "graph_state": {}
        })";
    }
    RfSimulatorApp app;
    REQUIRE(app.loadProject(path.string()));
    const GraphCollection &collection = app.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 1);
    CHECK(collection.active == 0);
    CHECK(collection.graphs[0].name == "Main");
    CHECK(app.componentCount() == 1);
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "a multi-graph document with a future version is refused",
                 "[project_json][graphs][write]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const auto before = app.testProjectSerializer().toJson({std::nullopt, false});
    const auto epoch_before = app.testProjectEpoch();

    json root;
    root["version"] = 4;
    root["graphs"] = json::array({{{"name", "Main"}, {"state", before}}});
    root["active_graph"] = 0;
    CHECK_FALSE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "t"));
    CHECK_FALSE(app.testProjectSerializer().lastLoadReset());
    CHECK(app.testProjectEpoch() == epoch_before);
    CHECK(app.componentCount() == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "saving multi-graph projects packages external data per graph",
                 "[project_json][graphs][write]") {
    namespace fs = std::filesystem;
    const auto tag = test_temp_paths::processTag();
    const auto base = fs::temp_directory_path() / ("test_project_json_v2_data_" + tag);
    fs::remove_all(base);
    fs::create_directories(base);
    const auto external = base.parent_path() / ("v2_data_" + tag + ".s2p");
    {
        std::ofstream out(external, std::ios::binary | std::ios::trunc);
        out << "# GHz S MA R 50\n1.0 0.5 0.0 2.0 90.0 0.1 180.0 0.3 -45.0\n";
    }
    const auto path = base / "project.rfsim";

    RfSimulatorApp app;
    app.newProject();
    auto *amp = static_cast<AmplifierEngine *>(app.testCreateComponent("amplifier", 10001));
    REQUIRE(amp != nullptr);
    amp->setSParamFilepath(external.string());
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(app.saveProject(path.string()));

    json file = project_file_test_support::readSavedDocument(path);
    const std::string relative =
        file["graphs"][0]["state"]["components"][0]["params"].value("sparam_filepath", "");
    REQUIRE_FALSE(relative.empty());
    CHECK(readBytes(base / relative) == readBytes(external));
    CHECK(file["graphs"][1]["state"]["components"].empty());

    // The copy also loads back: the second app resolves it against the
    // project directory and the amplifier comes up in S-parameter mode.
    RfSimulatorApp app2;
    REQUIRE(app2.loadProject(path.string()));
    const auto amps = app2.testComponents().byType<AmplifierEngine>();
    REQUIRE(amps.size() == 1);
    CHECK(amps[0]->sparamMode());
    std::filesystem::remove_all(base);
    std::filesystem::remove(external);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "switching a loaded v2 project restores per-graph NA points and conversion",
                 "[project_json][graphs][write][switch][network_analyzer]") {
    RfSimulatorApp app;
    app.newProject();
    auto *gen1 = static_cast<SignalGeneratorEngine *>(app.testCreateComponent("generator", 10001));
    REQUIRE(gen1 != nullptr);
    app.testNetworkAnalyzerEngine().setPoints(11);
    app.testNetworkAnalyzerEngine().setPointA(gen1->outputPinId());
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    using Product = NetworkAnalyzerEngine::ConversionProduct;
    app.testNetworkAnalyzerEngine().setMeasurementMode(Mode::SingleConversion);
    app.testNetworkAnalyzerEngine().setConversionProduct(Product::Sum);
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(app.saveProject(tempPath("_na_points").string()));
    const int points_before = app.testNetworkAnalyzerEngine().points();

    RfSimulatorApp app2;
    REQUIRE(app2.loadProject(tempPath("_na_points").string()));
    REQUIRE(app2.testNetworkAnalyzerEngine().points() == 11);
    CHECK(app2.testNetworkAnalyzerEngine().measurementMode() == Mode::SingleConversion);
    CHECK(app2.testNetworkAnalyzerEngine().conversionProduct() == Product::Sum);
    REQUIRE(app2.testProjectSerializer().switchGraph(1));
    // The pin ids are graph-coupled: the empty Spare record carries no NA
    // points, so the stale Main pin must not survive into it.
    CHECK(app2.testNetworkAnalyzerEngine().pointAPin() == -1);
    CHECK(app2.testNetworkAnalyzerEngine().pointBPin() == -1);
    CHECK(app2.testNetworkAnalyzerEngine().measurementMode() == Mode::SamePlane);
    CHECK(app2.testNetworkAnalyzerEngine().conversionProduct() == Product::Difference);
    // Sweep settings are instrument-level; the record's own sweep values are
    // what a switch restores. Switching back brings Main's point back.
    REQUIRE(app2.testProjectSerializer().switchGraph(0));
    CHECK(app2.testNetworkAnalyzerEngine().points() == 11);
    CHECK(app2.testNetworkAnalyzerEngine().pointAPin() != -1);
    CHECK(app2.testNetworkAnalyzerEngine().measurementMode() == Mode::SingleConversion);
    CHECK(app2.testNetworkAnalyzerEngine().conversionProduct() == Product::Sum);
    CHECK(app2.testNetworkAnalyzerEngine().startFrequency() ==
          app.testNetworkAnalyzerEngine().startFrequency());
    std::filesystem::remove(tempPath("_na_points"));
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "a malformed component inside one v2 record does not abort the load",
                 "[project_json][graphs][write]") {
    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 10101);
    const json live = app.testProjectSerializer().toJson({std::nullopt, false});

    // The Spare record holds one malformed component beside a valid one: the
    // existing skip logic drops the bad entry and keeps the good sibling.
    json bad_state = live;
    bad_state["components"] = json::array(
        {json{{"type", "SignalGenerator"},
              {"params",
               {{"tones", json::array({json{
                              {"freq_Hz", 100e6}, {"power_dBm", -20.0}, {"phase_deg", 0.0}}})}}}},
         5});
    json root;
    root["version"] = 2;
    root["graphs"] =
        json::array({{{"name", "Main"}, {"state", live}}, {{"name", "Bad"}, {"state", bad_state}}});
    root["active_graph"] = 1;
    REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "t"));
    CHECK(app.componentCount() == 1); // the malformed record skipped its bad entry

    const GraphCollection &collection = app.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 2);
    CHECK(collection.active == 1);
    // The kept sibling still restored; the collection records the file state.
    CHECK(collection.graphs[1].state.at("components").size() == 2);

    // Switching away and back keeps the surviving component reachable.
    REQUIRE(app.testProjectSerializer().switchGraph(0));
    CHECK(app.componentCount() == 1);
    REQUIRE(app.testProjectSerializer().switchGraph(1));
    CHECK(app.componentCount() == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "Graph collection management ops and refusal rules",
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

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "component GUIDs round-trip through save and load",
                 "[project_json][guid]") {
    const auto path = tempPath("_guid_roundtrip");
    RfSimulatorApp app;
    app.newProject();
    IComponentEngine *first = app.testCreateComponent("generator", 11001);
    IComponentEngine *second = app.testCreateComponent("amplifier", 11002);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    REQUIRE(app.saveProject(path.string()));
    json file = project_file_test_support::readSavedDocument(path);
    REQUIRE(file.at("components").size() == 2);
    // Every saved record carries a stable GUID.
    std::set<std::string> saved_guids;
    for (const json &component : file.at("components")) {
        REQUIRE(component.contains("guid"));
        REQUIRE(component.at("guid").is_string());
        const std::string guid = component.at("guid").get<std::string>();
        CHECK_FALSE(guid.empty());
        CHECK(simulator::component_guid::isStable(guid));
        CHECK(saved_guids.insert(guid).second);
    }

    // The reloaded circuit restores the same GUIDs on its graph nodes.
    RfSimulatorApp app2;
    REQUIRE(app2.loadProject(path.string()));
    const json reloaded = app2.testProjectSerializer().toJson({std::nullopt, false});
    REQUIRE(reloaded.at("components").size() == 2);
    std::set<std::string> reloaded_guids;
    for (const json &component : reloaded.at("components")) {
        REQUIRE(component.contains("guid"));
        reloaded_guids.insert(component.at("guid").get<std::string>());
    }
    CHECK(reloaded_guids == saved_guids);
    CHECK_FALSE(app2.testProjectSerializer().guidsMigrated());
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "loading an old GUID-less file migrates and persists GUIDs",
                 "[project_json][guid]") {
    const auto path = tempPath("_guid_migrate");
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << R"({
          "version": 1,
          "name": "old",
          "components": [
            {"type": "SignalGenerator",
             "params": {"tones": [{"freq_Hz": 100e6, "power_dBm": -20.0, "phase_deg": 0.0}]},
             "guid": 42},
            {"type": "Amplifier", "params": {"gain_db": 12.0}}
          ],
          "links": [],
          "probe_pins": [],
          "groups": [],
          "graph_state": {}
        })";
    }
    RfSimulatorApp app;
    REQUIRE(app.loadProject(path.string()));
    CHECK(app.testProjectSerializer().guidsMigrated());
    // Every live node carries a usable identity after the load.
    for (const GraphNode &node : app.testGraphEngine().nodes())
        CHECK_FALSE(node.guid.empty());

    // The migration persists: the next save writes stable GUIDs.
    const auto save_path = tempPath("_guid_migrate_save");
    REQUIRE(app.saveProject(save_path.string()));
    json file = project_file_test_support::readSavedDocument(save_path);
    std::set<std::string> guids;
    for (const json &component : file.at("components")) {
        REQUIRE(component.contains("guid"));
        REQUIRE(component.at("guid").is_string());
        CHECK(simulator::component_guid::isStable(component.at("guid").get<std::string>()));
        CHECK(guids.insert(component.at("guid").get<std::string>()).second);
    }
    std::filesystem::remove(path);
    std::filesystem::remove(save_path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "a single-graph document with a future version is refused",
                 "[project_json][guid]") {
    RfSimulatorApp app;
    app.newProject();
    json root;
    root["version"] = 4;
    root["components"] = json::array();
    root["links"] = json::array();
    root["probe_pins"] = json::array();
    root["groups"] = json::array();
    root["graph_state"] = json::object();
    CHECK_FALSE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "t"));
    CHECK_FALSE(app.testProjectSerializer().lastLoadReset());
    CHECK(app.componentCount() == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "a migrated file stays stable across further load and save cycles",
                 "[project_json][guid]") {
    const auto path = tempPath("_guid_migrate");
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << R"({
          "version": 1,
          "name": "old",
          "components": [
            {"type": "SignalGenerator",
             "params": {"tones": [{"freq_Hz": 100e6, "power_dBm": -20.0, "phase_deg": 0.0}]}},
            {"type": "Amplifier", "params": {"gain_db": 12.0}}
          ],
          "links": [],
          "probe_pins": [],
          "groups": [],
          "graph_state": {}
        })";
    }
    RfSimulatorApp first;
    REQUIRE(first.loadProject(path.string()));
    CHECK(first.testProjectSerializer().guidsMigrated());
    const auto migrated_path = tempPath("_guid_migrated");
    REQUIRE(first.saveProject(migrated_path.string()));

    // The migrated file loads clean: every record carries a stable GUID and
    // the load is no longer a migration.
    RfSimulatorApp second;
    REQUIRE(second.loadProject(migrated_path.string()));
    CHECK_FALSE(second.testProjectSerializer().guidsMigrated());
    json migrated = project_file_test_support::readSavedDocument(migrated_path);
    std::set<std::string> expected;
    for (const json &component : migrated.at("components"))
        expected.insert(component.at("guid").get<std::string>());
    CHECK(expected.size() == 2);

    // A further save preserves the same identities.
    const auto again_path = tempPath("_guid_again");
    REQUIRE(second.saveProject(again_path.string()));
    json again = project_file_test_support::readSavedDocument(again_path);
    std::set<std::string> preserved;
    for (const json &component : again.at("components"))
        preserved.insert(component.at("guid").get<std::string>());
    CHECK(preserved == expected);
    std::filesystem::remove(path);
    std::filesystem::remove(migrated_path);
    std::filesystem::remove(again_path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "glyph rotation round-trips through the rot key",
                 "[project_json][rotation]") {
    RfSimulatorApp app;
    app.newProject();
    IComponentEngine *component = app.testCreateComponent("amplifier", 10001);
    REQUIRE(component != nullptr);
    app.testEditorCommands().beginEditGroup("rotate");
    REQUIRE(app.testEditorCommands().rotateNodes({component->graphNodeId()}).empty());
    REQUIRE(app.testEditorCommands().rotateNodes({component->graphNodeId()}).empty());
    app.testEditorCommands().endEditGroup();

    const json saved = app.testProjectSerializer().toJson({std::nullopt, false});
    REQUIRE(saved.at("components").at(0).contains("rot"));
    CHECK(saved.at("components").at(0).at("rot") == 2);

    app.newProject();
    REQUIRE(app.testProjectSerializer().fromJson(saved, {std::nullopt, false}, "test"));
    for (const GraphNode &node : app.testGraphEngine().nodes())
        CHECK(node.rotation_quarters == 2);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "an absent or malformed rot key loads as zero",
                 "[project_json][rotation]") {
    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("amplifier", 10001) != nullptr);
    json saved = app.testProjectSerializer().toJson({std::nullopt, false});
    saved.at("components").at(0)["rot"] = "bad"; // malformed: not an integer

    app.newProject();
    REQUIRE(app.testProjectSerializer().fromJson(saved, {std::nullopt, false}, "test"));
    for (const GraphNode &node : app.testGraphEngine().nodes())
        CHECK(node.rotation_quarters == 0);

    // Absent key: legacy files load unchanged.
    json legacy = app.testProjectSerializer().toJson({std::nullopt, false});
    legacy.at("components").at(0).erase("rot");
    app.newProject();
    REQUIRE(app.testProjectSerializer().fromJson(legacy, {std::nullopt, false}, "test"));
    for (const GraphNode &node : app.testGraphEngine().nodes())
        CHECK(node.rotation_quarters == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "footprint rotation round-trips through the footprint_rot key",
                 "[project_json][rotation]") {
    RfSimulatorApp app;
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        app.newProject();
        IComponentEngine *component = app.testCreateComponent("splitter", 10002);
        REQUIRE(component != nullptr);
        const int node_id = component->graphNodeId();
        for (int i = 0; i < q; ++i)
            REQUIRE(app.testEditorCommands().rotateNodes({node_id}).empty());

        const json saved = app.testProjectSerializer().toJson({std::nullopt, false});
        const auto &entry = saved.at("components").at(0);
        CHECK(entry.value("rot", 0) == q);
        CHECK(entry.value("footprint_rot", 0) == q);
        app.newProject();
        REQUIRE(app.testProjectSerializer().fromJson(saved, {std::nullopt, false}, "test"));
        REQUIRE(app.testGraphEngine().nodes().size() == 1);
        const GraphNode &node = app.testGraphEngine().nodes().front();
        CHECK(node.rotation_quarters == q);
        CHECK(node.footprint_rotation_quarters == q);
        CHECK(node.output_pin_ids.size() == 2);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "a glyph-only legacy file loads with zero footprint rotation",
                 "[project_json][rotation]") {
    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("amplifier", 10003) != nullptr);
    json legacy = app.testProjectSerializer().toJson({std::nullopt, false});
    legacy.at("components").at(0).erase("footprint_rot");
    legacy.at("components").at(0)["rot"] = 1;
    // Footprint is written only when non-zero, so a zero footprint has no key at all.
    CHECK_FALSE(legacy.at("components").at(0).contains("footprint_rot"));

    app.newProject();
    REQUIRE(app.testProjectSerializer().fromJson(legacy, {std::nullopt, false}, "test"));
    for (const GraphNode &node : app.testGraphEngine().nodes()) {
        CHECK(node.rotation_quarters == 1);
        CHECK(node.footprint_rotation_quarters == 0);
    }

    // A malformed footprint_rot reads zero and leaves the glyph angle alone.
    json malformed = legacy;
    malformed.at("components").at(0)["footprint_rot"] = "bad";
    app.newProject();
    REQUIRE(app.testProjectSerializer().fromJson(malformed, {std::nullopt, false}, "test"));
    for (const GraphNode &node : app.testGraphEngine().nodes()) {
        CHECK(node.rotation_quarters == 1);
        CHECK(node.footprint_rotation_quarters == 0);
    }
}

// --- Graph ids (TRS-99 follow-up 5) ----------------------------------------

TEST_CASE_METHOD(ImGuiFixture_test_project_json,
                 "graph ids are stable across a v2 document round trip", "[project_json]") {
    RfSimulatorApp app;
    app.newProject(); // seeds the default "Main" record (a fresh app's collection is empty)
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    const json first = app.testProjectSerializer().toJson({std::nullopt, false});
    REQUIRE(first.contains("graphs"));
    const auto id_ok = [](const std::string &id) {
        return id.size() == 10 && id[0] == 'g' && id[1] == '-' &&
               id.find_first_not_of("0123456789abcdef", 2) == std::string::npos;
    };
    std::vector<std::string> ids;
    for (const auto &entry : first["graphs"]) {
        REQUIRE(entry.contains("id"));
        CHECK(id_ok(entry["id"].get<std::string>()));
        ids.push_back(entry["id"].get<std::string>());
    }
    REQUIRE(ids.size() == 2);
    CHECK(ids[0] != ids[1]);
    REQUIRE(app.testProjectSerializer().fromJson(first, {std::nullopt, false}, "roundtrip"));
    const auto &records = app.testProjectSerializer().graphCollection().graphs;
    REQUIRE(records.size() == 2);
    CHECK(records[0].id == ids[0]);
    CHECK(records[1].id == ids[1]);
    const json second = app.testProjectSerializer().toJson({std::nullopt, false});
    CHECK(second["graphs"][0]["id"] == ids[0]);
    CHECK(second["graphs"][1]["id"] == ids[1]);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "a v1 document round trip keeps its graph_id",
                 "[project_json]") {
    RfSimulatorApp app;
    app.newProject(); // seeds the default "Main" record → v1 shape
    const json first = app.testProjectSerializer().toJson({std::nullopt, false});
    CHECK_FALSE(first.contains("graphs"));
    REQUIRE(first.contains("graph_id"));
    const std::string id = first["graph_id"].get<std::string>();
    CHECK((id.size() == 10 && id.rfind("g-", 0) == 0));
    REQUIRE(app.testProjectSerializer().fromJson(first, {std::nullopt, false}, "roundtrip"));
    CHECK(app.testProjectSerializer().graphCollection().graphs[0].id == id);
    const json second = app.testProjectSerializer().toJson({std::nullopt, false});
    CHECK(second["graph_id"] == json(id));
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "roots without ids mint unique graph ids",
                 "[project_json]") {
    RfSimulatorApp app;
    // Legacy/hand-built fixture: name + state only, no id.
    const json legacy = {{"version", 2},
                         {"graphs", json::array({{{"name", "Main"}, {"state", json::object()}},
                                                 {{"name", "Spare"}, {"state", json::object()}}})},
                         {"active_graph", 1}};
    REQUIRE(app.testProjectSerializer().fromJson(legacy, {std::nullopt, false}, "legacy"));
    const auto &records = app.testProjectSerializer().graphCollection().graphs;
    REQUIRE(records.size() == 2);
    CHECK_FALSE(records[0].id.empty());
    CHECK_FALSE(records[1].id.empty());
    CHECK(records[0].id != records[1].id);
    // A v1 root without graph_id mints too.
    RfSimulatorApp fresh;
    REQUIRE(fresh.testProjectSerializer().fromJson(json{{"version", 1}}, {std::nullopt, false},
                                                   "legacy_v1"));
    CHECK_FALSE(fresh.testProjectSerializer().graphCollection().graphs[0].id.empty());
}

TEST_CASE_METHOD(ImGuiFixture_test_project_json, "duplicating a graph mints a distinct id",
                 "[project_json]") {
    RfSimulatorApp app;
    app.newProject(); // seeds the default "Main" record (a fresh app's collection is empty)
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(app.testProjectSerializer().duplicateGraph(1, "Copy"));
    const auto &records = app.testProjectSerializer().graphCollection().graphs;
    REQUIRE(records.size() == 3);
    CHECK(records[2].id != records[1].id);
    CHECK(records[2].id != records[0].id);
    CHECK_FALSE(records[2].id.empty());
}
