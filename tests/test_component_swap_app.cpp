// Issue #200: app-level side effects of an in-place library part swap. The UI-free command is
// covered by test_component_swap.cpp. These cases cover what RfSimulatorApp::swapLibraryPart()
// adds: the Network Analyzer Point A/B and the Power Meter source follow the successor's output,
// and a PFB keeps the PFB Channels visibility the user set in this session.
#include "app.h"
#include "app_agent_host.h"
#include "component_library.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "inspector_panel.h"
#include "test_temp_paths.h"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

struct SwapAppImGuiFixture {
    SwapAppImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~SwapAppImGuiFixture() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// Definitions are built in code, so these cases need no library files on disk.
ComponentDefinition makeDefinition(const std::string &type, const std::string &part_number,
                                   const nlohmann::json &parameters) {
    ComponentDefinition definition{};
    definition.type = type;
    definition.part_number = part_number;
    definition.parameters = parameters;
    return definition;
}

// The successor keeps the predecessor's component id under a new graph node, so it is found by id.
const IComponentEngine *findByComponentId(const RfSimulatorApp &app, int component_id) {
    for (const IComponentEngine *component : app.testComponents().all()) {
        if (component && component->id() == component_id)
            return component;
    }
    return nullptr;
}

namespace fs = std::filesystem;

void writeAttenuator(const fs::path &root, const char *file, const char *part, double loss) {
    fs::create_directories(root);
    std::ofstream(root / file) << nlohmann::json{
        {"type", "attenuator"}, {"part_number", part}, {"parameters", {{"attenuation_dB", loss}}}};
}

} // namespace

TEST_CASE_METHOD(SwapAppImGuiFixture, "Project authoring publishes the right scope without refresh",
                 "[app][library_identity]") {
    const auto folder = fs::temp_directory_path() / "library-authoring-scope";
    fs::create_directories(folder);
    const auto root = folder / "rf-sim-libraries";
    RfSimulatorApp app;
    REQUIRE(app.saveProject((folder / "project.rfsim").string()));
    app.testOpenNewComponentForm("attenuator", root.string());
    auto &form = app.testComponentFormModel();
    form.setPartNumber("TRS188-PROJECT");
    form.setParameter("attenuation_dB", 7.0);
    REQUIRE(app.testSaveComponentForm());

    const auto find = [&] {
        return app.testComponentLibrary().highestRankedMatches("attenuator", "trs188-project");
    };
    auto rows = find();
    REQUIRE(rows.size() == 1);
    CHECK(rows.front()->source == DefinitionSource::Project);
    const auto path = rows.front()->source_path;
    auto *placed = app.testAddLibraryPart("TRS188-PROJECT");
    REQUIRE(placed);
    app.testOpenEditComponentForm(*rows.front());
    app.testComponentFormModel().setParameter("attenuation_dB", 19.0);
    REQUIRE(app.testSaveComponentForm());
    rows = find();
    REQUIRE(rows.size() == 1);
    CHECK(rows.front()->source == DefinitionSource::Project);
    CHECK(rows.front()->source_path == path);
    CHECK(rows.front()->parameters.at("attenuation_dB") == 19.0);
    CHECK(placed->serialize().at("atten_dB") == 7.0);
}

TEST_CASE_METHOD(SwapAppImGuiFixture,
                 "Project catalog tracks the bound project, not the active graph",
                 "[app][library_identity]") {
    const auto parent = fs::temp_directory_path() / "bound-library-roots";
    const auto a = parent / "a";
    const auto b = parent / "b";
    const auto a_file = (a / "project.rfsim").string();
    const auto b_file = (b / "project.rfsim").string();
    const auto a_library = a / "rf-sim-libraries";
    const auto b_library = b / "rf-sim-libraries";
    writeAttenuator(a_library, "a.json", "TRS188-BOUND-A", 7.0);
    writeAttenuator(b_library, "b.json", "TRS188-BOUND-B", 12.0);

    RfSimulatorApp app;
    app.newProject();
    const auto has = [&](const char *part) {
        return !app.testComponentLibrary().highestRankedMatches("attenuator", part).empty();
    };
    REQUIRE(app.addGraph("Second"));
    REQUIRE(app.saveProject(a_file));
    CHECK(has("TRS188-BOUND-A"));
    CHECK_FALSE(has("TRS188-BOUND-B"));
    REQUIRE(app.testAddLibraryPart("TRS188-BOUND-A"));
    REQUIRE(app.switchGraph(1));
    app.refreshExtensions();
    CHECK(has("TRS188-BOUND-A"));
    const auto root_after_switch = app.testAgentHost().componentLibraryRoot("project");
    REQUIRE(root_after_switch);
    CHECK(fs::path(*root_after_switch) == a_library);
    REQUIRE_FALSE(app.saveProject((parent / "missing" / "project.rfsim").string()));
    CHECK(has("TRS188-BOUND-A"));
    REQUIRE(app.saveProject(b_file));
    CHECK_FALSE(has("TRS188-BOUND-A"));
    CHECK(has("TRS188-BOUND-B"));
    CHECK(fs::exists(a_library / "a.json"));
    CHECK_FALSE(fs::exists(b_library / "a.json"));
    REQUIRE(app.loadProject(b_file));
    REQUIRE(app.switchGraph(0));
    REQUIRE(app.testComponents().all().size() == 1);
    CHECK(app.testComponents().all().front()->serialize().at("atten_dB") == 7.0);
    REQUIRE(app.loadProject(a_file));
    CHECK(has("TRS188-BOUND-A"));
    CHECK_FALSE(has("TRS188-BOUND-B"));

    struct RestoreCwd {
        fs::path path;
        ~RestoreCwd() { fs::current_path(path); }
    } cwd{fs::current_path()};
    const auto untitled = parent / "untitled";
    writeAttenuator(untitled / "rf-sim-libraries", "cwd.json", "TRS188-BOUND-CWD", 17.0);
    fs::current_path(untitled);
    app.newProject();
    CHECK_FALSE(has("TRS188-BOUND-A"));
    CHECK(has("TRS188-BOUND-CWD"));
}

TEST_CASE_METHOD(SwapAppImGuiFixture, "Add and Replace agree on effective definitions and ties",
                 "[app][library_identity]") {
    const auto folder = fs::temp_directory_path() / "library-placement-identity";
    const auto root = folder / "rf-sim-libraries";
    writeAttenuator(root, "a.json", "TRS188-PART", 9.0);
    RfSimulatorApp app;
    app.newProject();
    const auto project = (folder / "project.rfsim").string();
    REQUIRE(app.saveProject(project));
    REQUIRE(app.loadProject(project));
    auto &library = const_cast<ComponentLibrary &>(app.testComponentLibrary());
    const auto definitions = library.highestRankedMatches("attenuator", "trs188-part");
    REQUIRE(definitions.size() == 1);
    auto lower = *definitions.front();
    lower.source = DefinitionSource::Global;
    lower.source_path = (folder / "global.json").string();
    lower.part_number = "trs188-part";
    lower.parameters["attenuation_dB"] = 3.0;
    library.upsert(lower);

    auto *added = app.testAddLibraryPart("trs188-part");
    REQUIRE(added);
    CHECK(added->serialize().at("atten_dB") == 9.0);
    auto *gen = app.testCreateComponent("generator", 10001);
    auto *old = app.testCreateComponent("attenuator", 10002);
    REQUIRE(gen);
    REQUIRE(old);
    const int node = old->graphNodeId();
    const int input = old->inputPinId();
    const int output = old->outputPinId();
    REQUIRE(app.testConnectLink(gen->outputPinId(), input));
    REQUIRE(app.testAddProbePin(output));

    const auto &swap = app.testInspectorPanel().onSwapLibraryPart;
    const auto [successor, feedback] = swap(node, lower);
    const auto *replaced = findByComponentId(app, 10002);
    REQUIRE(replaced);
    CHECK(successor == replaced->graphNodeId());
    CHECK(feedback.find("Replaced with TRS188-PART") != std::string::npos);
    CHECK(feedback.find("Definition: Project") != std::string::npos);
    CHECK(feedback.find((root / "a.json").string()) != std::string::npos);
    CHECK(replaced->serialize().at("atten_dB") == 9.0);
    REQUIRE(app.testGraphEngine().links().size() == 1);
    CHECK(app.testGraphEngine().links().front().end_pin_id == replaced->inputPinId());
    CHECK(app.testGraphEngine().probePins() == std::vector<int>{replaced->outputPinId()});
    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.testComponents().find(node));
    CHECK(app.testGraphEngine().links().front().end_pin_id == input);
    CHECK(app.testGraphEngine().probePins() == std::vector<int>{output});

    auto tie = lower;
    tie.source = DefinitionSource::Project;
    tie.source_path = (root / "b.json").string();
    library.upsert(tie);
    const auto revision = app.projectRevision();
    CHECK(app.testAddLibraryPart("TRS188-PART") == nullptr);
    const auto [unchanged, error] = swap(node, lower);
    CHECK(unchanged == node);
    CHECK(error.find("ambiguous") != std::string::npos);
    CHECK(error.find("a.json") != std::string::npos);
    CHECK(error.find("b.json") != std::string::npos);
    CHECK(error.find("refresh") != std::string::npos);
    CHECK(app.projectRevision() == revision);
}

TEST_CASE_METHOD(SwapAppImGuiFixture, "a swap keeps the PFB Channels view a PFB's user hid",
                 "[app][issue200]") {
    RfSimulatorApp app;
    app.newProject();
    IComponentEngine *pfb = app.testCreateComponent("pfb", 10003);
    REQUIRE(pfb != nullptr);
    const int old_node = pfb->graphNodeId();
    REQUIRE(app.testPfbViewCount() == 1);
    app.testPfbViews().gridVisibility()[0] = false;

    const std::string refusal = app.testSwapLibraryPart(
        old_node, makeDefinition("pfb", "PFB-SWAP-B", nlohmann::json::object()));

    INFO("refusal: " << refusal);
    REQUIRE(refusal.empty());
    const IComponentEngine *successor = findByComponentId(app, 10003);
    REQUIRE(successor != nullptr);
    REQUIRE(successor->graphNodeId() != old_node);
    REQUIRE(app.testPfbViewCount() == 1);
    CHECK_FALSE(app.testPfbViews().gridVisibility()[0]);
}

TEST_CASE_METHOD(SwapAppImGuiFixture,
                 "a swap moves the Network Analyzer points and Power Meter source to the successor",
                 "[app][issue200]") {
    RfSimulatorApp app;
    app.newProject();
    IComponentEngine *generator = app.testCreateComponent("generator", 10001);
    IComponentEngine *amp = app.testCreateComponent("amplifier", 10002);
    REQUIRE(generator != nullptr);
    REQUIRE(amp != nullptr);
    REQUIRE(app.testConnectLink(generator->outputPinId(), amp->inputPinId()).has_value());
    const int generator_out = generator->outputPinId();
    const int old_out = amp->outputPinId();
    const int old_node = amp->graphNodeId();
    auto &na = app.testNetworkAnalyzerEngine();
    na.setPointA(generator_out);
    na.setPointB(old_out);
    app.testPowerMeterWidget().setSourcePin(old_out);

    const std::string refusal = app.testSwapLibraryPart(
        old_node, makeDefinition("amplifier", "AMP-SWAP-B",
                                 nlohmann::json{{"gain_dB", 20.0}, {"nf_dB", 2.0}}));

    INFO("refusal: " << refusal);
    REQUIRE(refusal.empty());
    const IComponentEngine *successor = findByComponentId(app, 10002);
    REQUIRE(successor != nullptr);
    const int new_out = successor->outputPinId();
    REQUIRE(new_out != old_out);
    // Point A stays on the upstream generator, which the swap does not touch; Point B and the
    // Power Meter source move to the successor's output, the only port that replaced the old one.
    CHECK(na.pointAPin() == generator_out);
    CHECK(na.pointBPin() == new_out);
    CHECK(app.testPowerMeterWidget().sourcePin() == new_out);
}
