#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "project_file_test_support.h"
#include "rf_budget.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using nlohmann::json;

namespace {
struct ImGuiFixture_test_rf_budget_project {
    ImGuiFixture_test_rf_budget_project() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_rf_budget_project() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

std::string tempPath(const std::string &suffix) {
    return (std::filesystem::temp_directory_path() /
            ("test_rf_budget_project_" + test_temp_paths::processTag() + suffix + ".rfsim"))
        .string();
}

json loadJson(const std::string &path) {
    // Saved projects are v3 containers; the helper yields the document root
    // either way (legacy single files read as-is).
    return project_file_test_support::readSavedDocument(path);
}

void saveJson(const std::string &path, const json &value) {
    std::ofstream output(path);
    output << value.dump(2);
    // This fixture replaces the file with flat JSON; a sidecar left by an
    // earlier saveProject() of the path belongs to the container it just
    // destroyed, and the container gate (correctly) refuses to adopt it —
    // drop it so later load/save rounds exercise a real save again.
    std::error_code ec;
    std::filesystem::remove_all(project_file_test_support::partsDirectory(path), ec);
}

json validBudget() {
    return {
        {"format", 1},
        {"point_count", 201},
        {"stages",
         json::array({{{"name", "LNA"},
                       {"type", "amplifier"},
                       {"source", "idealized"},
                       {"params", {{"gain_dB", 20.0}}},
                       {"inputs", json::array({json{{"from", "input"}}})}},
                      {{"name", "ATT"},
                       {"type", "attenuator"},
                       {"source", "idealized"},
                       {"params", {{"atten_dB", 6.0}}},
                       {"inputs",
                        json::array({json{{"from", "stage"}, {"stage", "LNA"}, {"port", 0}}})}}})},
        {"outputs", json::array({{{"name", "RX"}, {"stage", "ATT"}, {"port", 0}}})},
        {"modes", json::array({{{"mode_id", 1}, {"overrides", {{"ATT", {{"atten_dB", 10.0}}}}}}})}};
}

json savedProjectWithBudget(const std::string &path, const json &budget) {
    {
        RfSimulatorApp app;
        app.saveProject(path);
    }
    json project = loadJson(path);
    project["rf_budget"] = budget;
    saveJson(path, project);
    return project;
}

RfBudget modelBudget() {
    RfBudget budget;
    RfBudgetStage lna;
    lna.name = "LNA";
    lna.type = "amplifier";
    lna.source = RfBudgetStageSource::Idealized;
    lna.params = {{"gain_dB", 20.0}, {"nf_dB", 2.0}};
    lna.inputs = {RfBudgetFeed{std::nullopt, 0}};
    RfBudgetStage att;
    att.name = "ATT";
    att.type = "attenuator";
    att.source = RfBudgetStageSource::Idealized;
    att.params = {{"atten_dB", 6.0}};
    att.inputs = {RfBudgetFeed{"LNA", 0}};
    budget.point_count = 41;
    budget.stages = {lna, att};
    budget.outputs = {{"RX", "ATT", 0}};
    budget.modes = {{1, {{"ATT", {{"atten_dB", 12.0}}}}}};
    return budget;
}
} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_project,
                 "RF budget round-trips through a project file", "[rf_budget][project]") {
    const auto path = tempPath("_round_trip");
    const RfBudget original = modelBudget();
    {
        RfSimulatorApp app;
        app.testRfBudget() = original;
        app.saveProject(path);
    }
    const json saved = loadJson(path);
    REQUIRE(saved.contains("rf_budget"));
    CHECK(saved["rf_budget"]["format"] == kRfBudgetFormat);
    CHECK(saved["rf_budget"]["point_count"] == 41);
    {
        RfSimulatorApp app;
        app.loadProject(path);
        CHECK(app.m_current_project_path == path);
        CHECK(app.testRfBudget() == original);
    }
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_project,
                 "A library mixer keeps its image settings through a project file",
                 "[rf_budget][project][mixer]") {
    const auto path = tempPath("_library_mixer");
    RfBudget original;
    RfBudgetStage mixer;
    mixer.name = "MIX";
    mixer.type = "mixer";
    mixer.source = RfBudgetStageSource::Library;
    mixer.part_number = "ZAD-1-1+";
    mixer.params = {{"image_rejection_dB", 25.0}, {"sideband", 0}, {"iip3_dBm", 12.0}};
    mixer.inputs = {RfBudgetFeed{std::nullopt, 0}};
    original.point_count = 41;
    original.stages = {mixer};
    original.outputs = {{"IF", "MIX", 0}};
    original.modes = {{1, {}}};
    REQUIRE_FALSE(validateRfBudget(original).has_value());

    {
        RfSimulatorApp app;
        app.testRfBudget() = original;
        app.saveProject(path);
    }
    const json saved = loadJson(path);
    REQUIRE(saved["rf_budget"]["stages"][0].contains("params"));
    CHECK(saved["rf_budget"]["stages"][0]["params"]["image_rejection_dB"] == 25.0);
    CHECK(saved["rf_budget"]["stages"][0]["params"]["sideband"] == 0);
    CHECK(saved["rf_budget"]["stages"][0]["params"]["iip3_dBm"] == 12.0);
    {
        RfSimulatorApp app;
        app.loadProject(path);
        CHECK(app.testRfBudget() == original);
        CHECK(app.testRfBudget().stages[0].source == RfBudgetStageSource::Library);
        CHECK(app.testRfBudget().stages[0].params["image_rejection_dB"] == 25.0);
    }
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_project,
                 "An incomplete budget survives a project round trip", "[rf_budget][project]") {
    const auto path = tempPath("_partial");
    RfBudget partial;
    std::string error;
    REQUIRE(addRfBudgetStage(partial, "amplifier", error));
    REQUIRE(addRfBudgetStage(partial, "attenuator", error));
    // No output yet: the model refuses it, but the table must survive a save and load.
    REQUIRE(validateRfBudget(partial).has_value());
    {
        RfSimulatorApp app;
        app.testRfBudget() = partial;
        app.saveProject(path);
    }
    const json saved = loadJson(path);
    REQUIRE(saved.contains("rf_budget"));
    CHECK_FALSE(saved["rf_budget"].contains("invalid_configuration"));
    {
        RfSimulatorApp app;
        app.loadProject(path);
        CHECK(app.testRfBudget().invalid_reason.empty());
        CHECK(app.testRfBudget() == partial);
        // Saving again keeps the table instead of collapsing it to the invalid marker.
        app.saveProject(path);
        CHECK_FALSE(loadJson(path)["rf_budget"].contains("invalid_configuration"));
    }
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_project,
                 "A budget record keeps its mode id out of the next requirements id",
                 "[rf_budget][project]") {
    const auto path = tempPath("_id_floor");
    {
        // The budget names mode 1, but no requirements section is saved.
        RfSimulatorApp app;
        app.testRfBudget() = modelBudget();
        app.saveProject(path);
    }
    RfSimulatorApp app;
    app.loadProject(path);
    CHECK(app.testReceiverRequirements().modes.empty());
    CHECK(app.testReceiverRequirements().next_mode_id == 2);
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_project,
                 "Malformed RF budget keeps the rest of the project", "[rf_budget][project]") {
    const auto path = tempPath("_malformed");
    auto project = savedProjectWithBudget(path, {{"format", 1}, {"stages", "x"}});
    project["receiver_requirements"] = {{"band_start_hz", 1.0e9},
                                        {"band_stop_hz", 2.0e9},
                                        {"gain_min_db", 10.0},
                                        {"gain_max_db", 20.0},
                                        {"nf_max_db", 5.0}};
    saveJson(path, project);

    RfSimulatorApp app;
    app.loadProject(path);
    CHECK(app.m_current_project_path == path);
    CHECK(app.componentCount() == 2);
    CHECK(app.testRfBudget().invalid_reason == "RF budget stages must be a list.");
    CHECK(app.testRfBudget().stages.empty());
    const auto requirements = app.testReceiverRequirementsState();
    REQUIRE(requirements.config.has_value());
    CHECK(requirements.invalid_reason.empty());

    REQUIRE(app.saveProject(path)); // a real round trip, not a silent no-op
    const json saved = loadJson(path);
    REQUIRE(saved.contains("rf_budget"));
    REQUIRE(saved["rf_budget"].is_object());
    CHECK(saved["rf_budget"]["invalid_configuration"] == true);
    CHECK(saved["rf_budget"]["diagnostic"] == "RF budget stages must be a list.");
    CHECK(saved.contains("receiver_requirements"));
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_project,
                 "Overflowing RF budget number is invalid, not a parse failure",
                 "[rf_budget][project]") {
    const auto path = tempPath("_overflow");
    savedProjectWithBudget(path, validBudget());
    std::string contents;
    {
        std::ifstream input(path);
        contents.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    const auto field = contents.find("\"point_count\": ");
    REQUIRE(field != std::string::npos);
    const auto value_start = contents.find(':', field) + 1;
    const auto value_end = contents.find(',', value_start);
    REQUIRE(value_end != std::string::npos);
    contents.replace(value_start, value_end - value_start, " 1e400");
    {
        std::ofstream output(path, std::ios::trunc);
        output << contents;
    }

    RfSimulatorApp app;
    app.loadProject(path);
    CHECK(app.m_current_project_path == path);
    CHECK(app.componentCount() == 2);
    CHECK(app.testRfBudget().invalid_reason == "Point count must be an integer.");
    REQUIRE(app.saveProject(path)); // a real round trip, not a silent no-op
    const json saved = loadJson(path);
    REQUIRE(saved.contains("rf_budget"));
    CHECK(saved["rf_budget"]["invalid_configuration"] == true);
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_project, "New project clears the RF budget",
                 "[rf_budget][project]") {
    const auto path = tempPath("_new");
    savedProjectWithBudget(path, validBudget());
    RfSimulatorApp app;
    app.loadProject(path);
    CHECK_FALSE(app.testRfBudget().empty());
    app.newProject();
    CHECK(app.testRfBudget().empty());
    app.saveProject(path);
    CHECK_FALSE(loadJson(path).contains("rf_budget"));
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_project,
                 "A project without a budget saves no rf_budget key", "[rf_budget][project]") {
    const auto path = tempPath("_absent");
    RfSimulatorApp app;
    CHECK(app.testRfBudget().empty());
    app.saveProject(path);
    const json saved = loadJson(path);
    CHECK_FALSE(saved.contains("rf_budget"));
    std::filesystem::remove(path);
}
