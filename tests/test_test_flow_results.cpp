// Headless regression coverage for the Test Flow results view. Rendered text is
// captured with ImGui::LogToFile into a per-process temp file (test_temp_paths),
// and widgets are driven through keyboard navigation, as the existing fixture
// patterns do.
//
// Lives in the test_flow_app group with test_test_flow_widget.cpp; see tests/AGENTS.md.
#include "amplifier_engine.h"
#include "app.h"
#include "flow_author.h"
#include "flow_result.h"
#include "flow_statistics.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imnodes.h"
#include "implot.h"
#include "signal_generator_engine.h"
#include "test_flow_widget.h"
#include "test_temp_paths.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <vector>

struct ImGuiFixture_test_test_flow_results {
    ImGuiFixture_test_test_flow_results() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1920, 2400);
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_test_flow_results() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

namespace {

namespace fs = std::filesystem;

const char *const kFilterLabel = "Show failed rows only";

// A flow that sweeps the generator's power and judges one metric of the
// measured component against `checks`.
std::string flowJson(int generator_id, int measured_id, const std::string &metric,
                     const nlohmann::json &checks) {
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "results view"},
        {"conditions", nlohmann::json::array({nlohmann::json{
                           {"component", generator_id},
                           {"path", "tones[0].power_dBm"},
                           {"values", nlohmann::json::array({-30.0, -20.0, -10.0})}}})},
        {"measure", nlohmann::json::array({nlohmann::json{
                        {"component", measured_id}, {"port", 0}, {"metric", metric}}})},
        {"checks", checks}};
    return flow.dump(2);
}

struct ScopedRemove_test_test_flow_results {
    fs::path path;
    ~ScopedRemove_test_test_flow_results() {
        std::error_code error;
        fs::remove(path, error);
    }
};

// Writes `text` to a per-process temp file and returns the path.
fs::path writeFlow(const std::string &tag, const std::string &text) {
    const fs::path path = test_temp_paths::kProcessTempRoot.root() / ("results_" + tag + ".json");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << text;
    return path;
}

ImGuiWindow *testFlowWindow() { return ImGui::FindWindowByName("Test Flow"); }

// One frame of the panel. When `log_name` is set the frame's rendered text is
// returned; `focus` gives the panel keyboard focus for navigation.
std::string frame(TestFlowWidget &widget, const std::string &log_name = {}, bool focus = false) {
    const std::function<void()> noop = [] {};
    const fs::path log_path = test_temp_paths::kProcessTempRoot.root() / (log_name + ".log");
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(1200.0f, 1400.0f), ImGuiCond_Always);
    if (focus)
        ImGui::SetNextWindowFocus();
    if (!log_name.empty())
        ImGui::LogToFile(-1, log_path.string().c_str());
    widget.draw("Test Flow", nullptr, noop, noop);
    if (log_name.empty()) {
        ImGui::Render();
        return {};
    }
    ImGui::LogFinish();
    ImGui::Render();
    std::ifstream in(log_path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    in.close();
    std::error_code error;
    fs::remove(log_path, error);
    return text.str();
}

// Counts non-overlapping occurrences of `needle` in `haystack`.
size_t countOf(const std::string &haystack, const std::string &needle) {
    size_t count = 0;
    for (size_t at = haystack.find(needle); at != std::string::npos;
         at = haystack.find(needle, at + needle.size()))
        ++count;
    return count;
}

// Tabs keyboard focus onto the widget labelled `label` (its ID is the panel
// window's ID scoped by the label). Returns once focus lands there.
void navigateTo(TestFlowWidget &widget, const char *label) {
    frame(widget, {}, true);
    const ImGuiWindow *window = testFlowWindow();
    REQUIRE(window != nullptr);
    const ImGuiID target = ImHashStr(label, 0, window->ID);
    for (int step = 0; step < 400 && GImGui->NavId != target; ++step) {
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, true);
        frame(widget);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, false);
        frame(widget);
    }
    REQUIRE(GImGui->NavId == target);
}

// Presses and releases one key across two frames.
void pressKey(TestFlowWidget &widget, ImGuiKey key) {
    ImGui::GetIO().AddKeyEvent(key, true);
    frame(widget);
    ImGui::GetIO().AddKeyEvent(key, false);
    frame(widget);
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_results,
                 "TestFlowWidget results: out-of-range failures render with values and limits",
                 "[test_flow][widget][results]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    // Every sweep point reads above this max, so every row fails out of range.
    const std::string ref = std::to_string(amplifier.id()) + ":0:power_dBm";
    const fs::path path = writeFlow(
        "out_of_range",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"max", -1000.0}}})));
    ScopedRemove_test_test_flow_results cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());
    const std::string json_before = widget.result()->toJson().dump();

    const std::string text = frame(widget, "out_of_range");
    CHECK(text.find("Rows: 0 passed / 3 failed") != std::string::npos);
    CHECK(text.find("Checks: 0 passed / 3 failed") != std::string::npos);
    CHECK(text.find("Out of range: above max") != std::string::npos);
    CHECK(text.find("Failed checks") != std::string::npos);
    CHECK(text.find("max ") != std::string::npos);
    CHECK(text.find("Unavailable") == std::string::npos);

    // Drawing reads the result only; the captured JSON is byte-identical.
    REQUIRE(widget.result().has_value());
    CHECK(widget.result()->toJson().dump() == json_before);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_results,
                 "TestFlowWidget results: an invalid peak frequency renders as unavailable",
                 "[test_flow][widget][results]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    // No link: the amplifier's output spectrum has no tones, so peak_freq_Hz is
    // not computable and the check has no valid reading to judge.

    const std::string ref = std::to_string(amplifier.id()) + ":0:peak_freq_Hz";
    const fs::path path = writeFlow(
        "unavailable",
        flowJson(generator.id(), amplifier.id(), "peak_freq_Hz",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"min", 1.0e9}}})));
    ScopedRemove_test_test_flow_results cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->ok);
    for (const FlowRow &row : widget.result()->rows) {
        REQUIRE(row.checks.size() == 1);
        CHECK_FALSE(row.checks[0].valid);
        CHECK_FALSE(row.checks[0].passed);
    }

    const std::string text = frame(widget, "unavailable");
    CHECK(text.find("Unavailable: no valid reading") != std::string::npos);
    CHECK(text.find("Out of range") == std::string::npos);
    CHECK(text.find("N/A") != std::string::npos);
    CHECK(text.find("min ") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_results,
                 "TestFlowWidget results: the failed-only filter lists only failing rows",
                 "[test_flow][widget][results]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
    const std::string ref = std::to_string(amplifier.id()) + ":0:power_dBm";

    // First run without a binding limit to learn the three measured levels, then
    // judge them against a max between the lowest and highest.
    const fs::path probe = writeFlow(
        "probe",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"max", 1.0e9}}})));
    ScopedRemove_test_test_flow_results probe_cleanup{probe};
    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(probe.string()));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 3);
    double lowest = std::numeric_limits<double>::infinity();
    double highest = -std::numeric_limits<double>::infinity();
    for (const FlowRow &row : widget.result()->rows) {
        REQUIRE(row.metrics[0].valid);
        lowest = std::min(lowest, row.metrics[0].value);
        highest = std::max(highest, row.metrics[0].value);
    }
    REQUIRE(highest > lowest);
    const double threshold = 0.5 * (lowest + highest);

    const fs::path path = writeFlow(
        "filter",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"max", threshold}}})));
    ScopedRemove_test_test_flow_results cleanup{path};
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());

    size_t failed_rows = 0;
    for (const FlowRow &row : widget.result()->rows) {
        if (!row.passed())
            ++failed_rows;
    }
    REQUIRE(failed_rows > 0);
    REQUIRE(failed_rows < 3);
    const size_t passed_rows = 3 - failed_rows;

    // The header reads "Pass/Fail" once; each passing row shown adds a "Pass" cell.
    const std::string unfiltered = frame(widget, "filter_off");
    CHECK(countOf(unfiltered, "Pass") == 1 + passed_rows);
    CHECK(countOf(unfiltered, "Fail (") == failed_rows);

    navigateTo(widget, kFilterLabel);
    pressKey(widget, ImGuiKey_Space);

    const std::string filtered = frame(widget, "filter_on");
    CHECK(countOf(filtered, "Pass") == 1);
    CHECK(countOf(filtered, "Fail (") == failed_rows);
    CHECK(filtered.find("Rows: " + std::to_string(passed_rows) + " passed / " +
                        std::to_string(failed_rows) + " failed") != std::string::npos);
}
