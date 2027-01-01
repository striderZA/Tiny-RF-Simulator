// Frequency Planner project section, undo state, and design-report integration.
#include "app.h"
#include "frequency_plan_project.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "logging_core.h"
#include "project_file_test_support.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>

using nlohmann::json;

namespace {

struct ImGuiFixture_test_frequency_plan_project {
    ImGuiFixture_test_frequency_plan_project() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_frequency_plan_project() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

struct TempDir_test_frequency_plan_project {
    std::filesystem::path dir;
    explicit TempDir_test_frequency_plan_project(const char *stem) {
        dir = test_temp_paths::kProcessTempRoot.root() / (std::string("planner_") + stem);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
    }
    ~TempDir_test_frequency_plan_project() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::filesystem::path operator()(const std::string &name) const { return dir / name; }
};

json readJson(const std::filesystem::path &path) {
    std::ifstream in(path);
    json value;
    in >> value;
    return value;
}

void writeJson(const std::filesystem::path &path, const json &value) {
    std::ofstream out(path);
    out << value.dump(2);
}

std::string readText(const std::filesystem::path &path) {
    return project_file_test_support::readFileText(path);
}

bool hasWarnLog(const std::string &needle) {
    for (const LogEntry &entry : LoggerCore::instance().entries())
        if (entry.level == Level::Warn && entry.message.find(needle) != std::string::npos)
            return true;
    return false;
}

bool hasErrorLog(const std::string &needle) {
    for (const LogEntry &entry : LoggerCore::instance().entries())
        if (entry.level == Level::Error && entry.message.find(needle) != std::string::npos)
            return true;
    return false;
}

FrequencyPlanWidget::Inputs nonDefaultInputs() {
    FrequencyPlanWidget::Inputs inputs;
    inputs.rf_start_Hz = 1500e6;
    inputs.rf_stop_Hz = 1800e6;
    inputs.lo_Hz = 2200e6;
    inputs.side = frequency_plan::ConversionSide::HighSide;
    inputs.if_center_Hz = 400e6;
    inputs.if_bandwidth_Hz = 20e6;
    inputs.max_order = 7;
    inputs.two_conversions = true;
    inputs.lo2_Hz = 300e6;
    inputs.side2 = frequency_plan::ConversionSide::LowSide;
    inputs.if2_center_Hz = 100e6;
    inputs.if2_bandwidth_Hz = 20e6;
    inputs.search_lo_start_Hz = 1800e6;
    inputs.search_lo_stop_Hz = 2400e6;
    inputs.search_lo_step_Hz = 50e6;
    inputs.search_if_center_start_Hz = 395e6;
    inputs.search_if_center_stop_Hz = 405e6;
    inputs.search_if_center_step_Hz = 5e6;
    inputs.search_max_evaluations = 250;
    inputs.phase_noise.mask.points = {{100.0, -80.0}, {1.0e4, -120.0}};
    inputs.phase_noise.blockers = {{1.0e6, -30.0}, {2.0e5, -40.0}};
    inputs.phase_noise.integration_low_Hz = 100.0;
    inputs.phase_noise.integration_high_Hz = 1.0e5;
    inputs.phase_noise.spot_offset_Hz = 1.0e4;
    return inputs;
}

void checkInputsEqual(const FrequencyPlanWidget::Inputs &actual,
                      const FrequencyPlanWidget::Inputs &expected) {
    CHECK(actual.rf_start_Hz == expected.rf_start_Hz);
    CHECK(actual.rf_stop_Hz == expected.rf_stop_Hz);
    CHECK(actual.lo_Hz == expected.lo_Hz);
    CHECK(actual.side == expected.side);
    CHECK(actual.if_center_Hz == expected.if_center_Hz);
    CHECK(actual.if_bandwidth_Hz == expected.if_bandwidth_Hz);
    CHECK(actual.max_order == expected.max_order);
    CHECK(actual.two_conversions == expected.two_conversions);
    CHECK(actual.lo2_Hz == expected.lo2_Hz);
    CHECK(actual.side2 == expected.side2);
    CHECK(actual.if2_center_Hz == expected.if2_center_Hz);
    CHECK(actual.if2_bandwidth_Hz == expected.if2_bandwidth_Hz);
    CHECK(actual.search_lo_start_Hz == expected.search_lo_start_Hz);
    CHECK(actual.search_lo_stop_Hz == expected.search_lo_stop_Hz);
    CHECK(actual.search_lo_step_Hz == expected.search_lo_step_Hz);
    CHECK(actual.search_if_center_start_Hz == expected.search_if_center_start_Hz);
    CHECK(actual.search_if_center_stop_Hz == expected.search_if_center_stop_Hz);
    CHECK(actual.search_if_center_step_Hz == expected.search_if_center_step_Hz);
    CHECK(actual.search_max_evaluations == expected.search_max_evaluations);
    REQUIRE(actual.phase_noise.mask.points.size() == expected.phase_noise.mask.points.size());
    for (std::size_t i = 0; i < actual.phase_noise.mask.points.size(); ++i) {
        CHECK(actual.phase_noise.mask.points[i].offset_Hz ==
              expected.phase_noise.mask.points[i].offset_Hz);
        CHECK(actual.phase_noise.mask.points[i].level_dBcPerHz ==
              expected.phase_noise.mask.points[i].level_dBcPerHz);
    }
    REQUIRE(actual.phase_noise.blockers.size() == expected.phase_noise.blockers.size());
    for (std::size_t i = 0; i < actual.phase_noise.blockers.size(); ++i) {
        CHECK(actual.phase_noise.blockers[i].offset_Hz ==
              expected.phase_noise.blockers[i].offset_Hz);
        CHECK(actual.phase_noise.blockers[i].level_dBm ==
              expected.phase_noise.blockers[i].level_dBm);
    }
    CHECK(actual.phase_noise.integration_low_Hz == expected.phase_noise.integration_low_Hz);
    CHECK(actual.phase_noise.integration_high_Hz == expected.phase_noise.integration_high_Hz);
    CHECK(actual.phase_noise.spot_offset_Hz == expected.phase_noise.spot_offset_Hz);
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_frequency_plan_project,
                 "Frequency planner inputs round-trip through their own project section",
                 "[frequency_plan][project]") {
    TempDir_test_frequency_plan_project tree("round_trip");
    const auto path = tree("planner.rfsim");
    const auto parts = project_file_test_support::partsDirectory(path);

    FrequencyPlanWidget::Inputs expected;
    {
        RfSimulatorApp app;
        // Default inputs write no section and keep the ideal container at version 5.
        REQUIRE(app.saveProject(path.string()));
        auto manifest = readJson(path);
        CHECK(manifest["version"].get<int>() == 5);
        CHECK_FALSE(manifest.contains("frequency_plan"));
        CHECK_FALSE(std::filesystem::exists(parts / "frequency_plan.json"));
        CHECK_FALSE(project_file_test_support::readSavedDocument(path).contains("frequency_plan"));

        expected = nonDefaultInputs();
        app.testFrequencyPlanWidget().inputs() = expected;
        app.testMakeDirty();
        REQUIRE(app.saveProject(path.string()));
    }

    const auto manifest_with_plan = readJson(path);
    CHECK(manifest_with_plan["version"].get<int>() == 7);
    REQUIRE(manifest_with_plan.contains("frequency_plan"));
    REQUIRE(std::filesystem::is_regular_file(parts / "frequency_plan.json"));
    const auto envelope = readJson(parts / "frequency_plan.json");
    CHECK(envelope["format"] == "rf-simulator-frequency-plan");
    CHECK(envelope["version"] == 1);
    CHECK(envelope["id"] == "frequency_plan");
    CHECK(envelope["payload"]["format"] == 1);
    CHECK(envelope["payload"] == frequencyPlanInputsToJson(expected));

    const auto saved_document = project_file_test_support::readSavedDocument(path);
    CHECK(saved_document["frequency_plan"] == frequencyPlanInputsToJson(expected));

    {
        RfSimulatorApp loaded;
        REQUIRE(loaded.loadProject(path.string()));
        checkInputsEqual(loaded.testFrequencyPlanWidget().inputs(), expected);
        CHECK(frequencyPlanInputsAreDefault(FrequencyPlanWidget::Inputs{}));
        CHECK_FALSE(frequencyPlanInputsAreDefault(expected));
        CHECK(loaded.testProjectSerializer().toJson({tree.dir, true})["frequency_plan"] ==
              saved_document["frequency_plan"]);

        // Clearing back to defaults drops the section part and returns the container to v5.
        loaded.testFrequencyPlanWidget().inputs() = FrequencyPlanWidget::Inputs{};
        loaded.testMakeDirty();
        REQUIRE(loaded.saveProject(path.string()));
    }
    const auto cleared_manifest = readJson(path);
    CHECK(cleared_manifest["version"].get<int>() == 5);
    CHECK_FALSE(cleared_manifest.contains("frequency_plan"));
    CHECK_FALSE(std::filesystem::exists(parts / "frequency_plan.json"));
    CHECK_FALSE(project_file_test_support::readSavedDocument(path).contains("frequency_plan"));
    RfSimulatorApp cleared;
    REQUIRE(cleared.loadProject(path.string()));
    checkInputsEqual(cleared.testFrequencyPlanWidget().inputs(), FrequencyPlanWidget::Inputs{});
}

TEST_CASE_METHOD(ImGuiFixture_test_frequency_plan_project,
                 "a container older than version 7 refuses the frequency plan section",
                 "[frequency_plan][project][container]") {
    TempDir_test_frequency_plan_project tree("version_gate");
    const auto path = tree("planner.rfsim");
    {
        RfSimulatorApp app;
        app.testFrequencyPlanWidget().inputs() = nonDefaultInputs();
        app.testMakeDirty();
        REQUIRE(app.saveProject(path.string()));
    }
    auto manifest = readJson(path);
    REQUIRE(manifest["version"].get<int>() == 7);
    manifest["version"] = 6;
    writeJson(path, manifest);

    LoggerCore::instance().clear();
    RfSimulatorApp app;
    CHECK_FALSE(app.loadProject(path.string()));
    CHECK(hasErrorLog("frequency_plan section requires container version 7"));
}

TEST_CASE_METHOD(ImGuiFixture_test_frequency_plan_project,
                 "malformed frequency plan sections fall back to defaults with a warning",
                 "[frequency_plan][project]") {
    RfSimulatorApp app;
    const json base = app.testProjectSerializer().toJson({std::nullopt, false});

    SECTION("a malformed field keeps its default and preserves valid fields") {
        json root = base;
        root["frequency_plan"] = {{"format", 1},
                                  {"lo_Hz", "not a number"},
                                  {"if_center_Hz", 300e6},
                                  {"max_evaluations_missing", 3}};
        LoggerCore::instance().clear();
        REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "malformed"));
        CHECK(app.testFrequencyPlanWidget().inputs().lo_Hz == Catch::Approx(2.0e9));
        CHECK(app.testFrequencyPlanWidget().inputs().if_center_Hz == Catch::Approx(300e6));
        CHECK(hasWarnLog("frequency_plan.lo_Hz"));
    }
    SECTION("an unsupported format falls back to all defaults") {
        json root = base;
        root["frequency_plan"] = {{"format", 2}, {"lo_Hz", 1.5e9}, {"max_order", 9}};
        LoggerCore::instance().clear();
        REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "format"));
        checkInputsEqual(app.testFrequencyPlanWidget().inputs(), FrequencyPlanWidget::Inputs{});
        CHECK(hasWarnLog("Unsupported frequency plan section format"));
    }
    SECTION("a malformed mask keeps the default mask") {
        json root = base;
        root["frequency_plan"] = {
            {"format", 1}, {"phase_noise", {{"mask", json::array({json{{"offset_Hz", "bad"}}})}}}};
        LoggerCore::instance().clear();
        REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "mask"));
        const auto &mask = app.testFrequencyPlanWidget().inputs().phase_noise.mask;
        const auto &default_mask = FrequencyPlanWidget::Inputs{}.phase_noise.mask;
        REQUIRE(mask.points.size() == default_mask.points.size());
        for (std::size_t i = 0; i < mask.points.size(); ++i) {
            CHECK(mask.points[i].offset_Hz == default_mask.points[i].offset_Hz);
            CHECK(mask.points[i].level_dBcPerHz == default_mask.points[i].level_dBcPerHz);
        }
        CHECK(hasWarnLog("frequency_plan.phase_noise.mask"));
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_frequency_plan_project,
                 "Frequency planner edits are undoable app state",
                 "[frequency_plan][project][undo]") {
    RfSimulatorApp app;
    app.testEditorCommands().clearHistory();
    const double original_lo = app.testFrequencyPlanWidget().inputs().lo_Hz;
    app.testFrequencyPlanWidget().inputs().lo_Hz = 1.75e9;
    app.testFrequencyPlanWidget().inputs().phase_noise.blockers = {{1.0e5, -20.0}};
    app.testNoteWidgetEdit("Edit frequency plan");
    app.testFlushWidgetEdit();

    REQUIRE(app.testEditorCommands().undoLabel() == "Edit frequency plan");
    REQUIRE(app.testEditorCommands().undo());
    CHECK(app.testFrequencyPlanWidget().inputs().lo_Hz == original_lo);
    CHECK(app.testFrequencyPlanWidget().inputs().phase_noise.blockers.empty());
    REQUIRE(app.testEditorCommands().redo());
    CHECK(app.testFrequencyPlanWidget().inputs().lo_Hz == Catch::Approx(1.75e9));
    REQUIRE(app.testFrequencyPlanWidget().inputs().phase_noise.blockers.size() == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_frequency_plan_project,
                 "the design report renders frequency-plan and phase-noise evidence",
                 "[frequency_plan][project][design_report]") {
    TempDir_test_frequency_plan_project tree("report");
    const auto project = tree("planner.rfsim");
    const auto report = tree("report.html");
    const auto csv = tree("report.csv");
    const auto dependencies = tree("report.dependencies.json");

    RfSimulatorApp app;
    app.testFrequencyPlanWidget().inputs() = nonDefaultInputs();
    app.testMakeDirty();
    REQUIRE(app.saveProject(project.string()));
    std::string error;
    REQUIRE(app.exportDesignReport(report.string(), error));

    const std::string html = readText(report);
    CHECK(html.find("<section id=\"frequency-plan\">") != std::string::npos);
    CHECK(html.find("<section id=\"phase-noise\">") != std::string::npos);
    CHECK(html.find("Wanted RF") != std::string::npos);
    CHECK(html.find("Two-conversion chain") != std::string::npos);
    CHECK(html.find("<figcaption>Spurious responses</figcaption>") != std::string::npos);
    CHECK(html.find("<figcaption>Phase-noise mask</figcaption>") != std::string::npos);
    CHECK(html.find("<polyline") != std::string::npos);
    CHECK(html.find("Phase-noise-limited SNR") != std::string::npos);
    CHECK(html.find("Reciprocal mixing") != std::string::npos);
    CHECK(html.find("no blockers") == std::string::npos);

    const std::string csv_text = readText(csv);
    CHECK(csv_text.find("# Frequency plan\n") != std::string::npos);
    CHECK(csv_text.find("Kind,Order,LO x,RF x,RF frequency,IF frequency,IF offset,RF in band") !=
          std::string::npos);
    CHECK(csv_text.find("# Frequency plan chain\n") != std::string::npos);
    CHECK(csv_text.find("# Phase noise and reciprocal mixing\n") != std::string::npos);
    CHECK(csv_text.find("Phase-noise-limited SNR,") != std::string::npos);
    CHECK(csv_text.find("Reciprocal mixing,no blockers,") == std::string::npos);
    CHECK(csv_text.find("L(f) offset (Hz),L(f) (dBc/Hz)") != std::string::npos);
    CHECK(csv_text.find("Blocker offset (Hz),Blocker level (dBm),L(f) (dBc/Hz),Noise (dBm)") !=
          std::string::npos);

    const json manifest = readJson(dependencies);
    bool found_plan_part = false;
    for (const auto &entry : manifest.at("files")) {
        if (entry.value("role", "") != "project part")
            continue;
        const std::string file = entry.value("path", "");
        if (file.find("frequency_plan.json") != std::string::npos) {
            found_plan_part = true;
            CHECK(entry.value("status", "") == "hashed");
        }
    }
    CHECK(found_plan_part);
}
