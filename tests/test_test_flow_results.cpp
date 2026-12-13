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

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_results,
                 "TestFlowWidget results: Monte Carlo scatter selects between two amplifiers' gain",
                 "[test_flow][widget][results][monte_carlo]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &first = *app.testComponents().byType<AmplifierEngine>().front();
    auto *second = dynamic_cast<AmplifierEngine *>(
        app.testAddComponentAtPosition("amplifier", ImVec2(700.0f, 240.0f)));
    REQUIRE(second != nullptr);
    REQUIRE(second->id() != first.id());
    REQUIRE(app.testConnectLink(generator.outputPinId(), first.inputPinId()).has_value());
    REQUIRE(app.testConnectLink(first.outputPinId(), second->inputPinId()).has_value());

    // Two distinct gain_dB conditions with disjoint ranges, measured at the
    // second amplifier's output so both gains shape the plotted power.
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "two gains"},
        {"conditions", nlohmann::json::array({nlohmann::json{{"component", first.id()},
                                                             {"path", "gain_dB"},
                                                             {"distribution", "uniform"},
                                                             {"min", 10.0},
                                                             {"max", 20.0}},
                                              nlohmann::json{{"component", second->id()},
                                                             {"path", "gain_dB"},
                                                             {"distribution", "uniform"},
                                                             {"min", 0.0},
                                                             {"max", 5.0}}})},
        {"measure", nlohmann::json::array({nlohmann::json{
                        {"component", second->id()}, {"port", 0}, {"metric", "power_dBm"}}})},
        {"monte_carlo", {{"samples", 12}, {"seed", 3}, {"sampling", "random"}}}};
    const fs::path path = writeFlow("monte_carlo", flow.dump(2));
    ScopedRemove_test_test_flow_results cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());
    const FlowResult &result = *widget.result();
    REQUIRE(result.ok);
    REQUIRE(result.monte_carlo.enabled);
    REQUIRE(result.rows.size() == 12);
    REQUIRE(result.rows.front().conditions.size() == 2);

    // Each condition's plotted x is its own sampled gain: the widget scatters
    // exactly metricScatter(result, index), so the two choices differ in data.
    const std::string metric_ref = std::to_string(second->id()) + ":0:power_dBm";
    const std::vector<ScatterPoint> first_points = metricScatter(result, 0, metric_ref);
    const std::vector<ScatterPoint> second_points = metricScatter(result, 1, metric_ref);
    REQUIRE(first_points.size() == 12);
    REQUIRE(second_points.size() == 12);
    for (const ScatterPoint &point : first_points)
        CHECK((point.x >= 10.0 && point.x <= 20.0));
    for (const ScatterPoint &point : second_points)
        CHECK((point.x >= 0.0 && point.x <= 5.0));

    const std::string first_label = std::to_string(first.id()) + ":gain_dB";
    const std::string second_label = std::to_string(second->id()) + ":gain_dB";

    // Parameter combo: the closed preview shows the first choice only.
    std::string text = frame(widget, "scatter_closed");
    CHECK(text.find("{ " + first_label + " } Parameter") != std::string::npos);
    CHECK(text.find("{ " + second_label + " } Parameter") == std::string::npos);
    // Unit: the statistics table prints the metric's unit after its values.
    CHECK(text.find("dBm") != std::string::npos);

    navigateTo(widget, "Parameter");
    // Open the combo: ImGui opens it on the Space press, held across the frames
    // that lay out the popup.
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
    frame(widget);
    frame(widget);
    REQUIRE(GImGui->OpenPopupStack.Size > 0);
    ImGuiWindow *popup = GImGui->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    // Click the second row of the open popup. Rows are one text line apart with
    // ImGui's item spacing, below the popup's window padding; the popup's own
    // position is read from the window the open-popup stack holds.
    const ImGuiStyle &style = ImGui::GetStyle();
    const float pitch = ImGui::GetTextLineHeightWithSpacing();
    const ImVec2 row_centre(popup->Pos.x + style.WindowPadding.x + 20.0f,
                            popup->Pos.y + style.WindowPadding.y + pitch +
                                0.5f * ImGui::GetTextLineHeight());
    ImGui::GetIO().AddMousePosEvent(row_centre.x, row_centre.y);
    frame(widget);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame(widget);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame(widget);
    REQUIRE(GImGui->OpenPopupStack.Size == 0);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
    frame(widget);

    // The closed Parameter combo previews the selected choice; the metric combo
    // and the result table's condition cells carry no "{ label } Parameter" text.
    text = frame(widget, "scatter_selected");
    CHECK(text.find("{ " + second_label + " } Parameter") != std::string::npos);
    CHECK(text.find("{ " + first_label + " } Parameter") == std::string::npos);
}

TEST_CASE_METHOD(
    ImGuiFixture_test_test_flow_results,
    "TestFlowWidget results: a silent -inf value renders as below min, not unavailable",
    "[test_flow][widget][results]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    // No link: the amplifier's output grid is valid but carries no power, so
    // power_dBm is a valid -infinity rather than an unreadable metric.

    const std::string ref = std::to_string(amplifier.id()) + ":0:power_dBm";
    const fs::path path = writeFlow(
        "silent_below",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"min", -100.0}}})));
    ScopedRemove_test_test_flow_results cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->ok);
    for (const FlowRow &row : widget.result()->rows) {
        REQUIRE(row.checks.size() == 1);
        CHECK(row.checks[0].valid);
        CHECK(std::isinf(row.checks[0].value));
        CHECK(row.checks[0].value < 0.0);
        CHECK_FALSE(row.checks[0].passed);
    }

    const std::string text = frame(widget, "silent_below");
    CHECK(text.find("Out of range: below min") != std::string::npos);
    CHECK(text.find("-inf") != std::string::npos);
    CHECK(text.find("min -100") != std::string::npos);
    CHECK(text.find("Unavailable") == std::string::npos);
}

TEST_CASE_METHOD(
    ImGuiFixture_test_test_flow_results,
    "TestFlowWidget results: a finite measured value and its finite limit stay distinct",
    "[test_flow][widget][results]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    // Every sweep point is a finite power far above this max: each failure
    // shows a finite measured value next to the finite limit it broke.
    const std::string ref = std::to_string(amplifier.id()) + ":0:power_dBm";
    const fs::path path = writeFlow(
        "finite_limit",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"max", -1000.0}}})));
    ScopedRemove_test_test_flow_results cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());
    for (const FlowRow &row : widget.result()->rows) {
        REQUIRE(row.checks.size() == 1);
        REQUIRE(row.checks[0].valid);
        REQUIRE(std::isfinite(row.checks[0].value));
        CHECK_FALSE(row.checks[0].passed);
    }

    const std::string text = frame(widget, "finite_limit");
    CHECK(text.find("max -1000") != std::string::npos);
    CHECK(text.find("Out of range: above max") != std::string::npos);
    CHECK(text.find("Unavailable") == std::string::npos);
    CHECK(text.find("-inf") == std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_results,
                 "TestFlowWidget results: a limit one ulp below the reading renders distinctly",
                 "[test_flow][widget][results]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
    const std::string ref = std::to_string(amplifier.id()) + ":0:power_dBm";

    // Baseline: a limit every reading passes, to learn the exact first reading.
    const fs::path baseline = writeFlow(
        "ulp_baseline",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"max", 1.0e9}}})));
    ScopedRemove_test_test_flow_results baseline_cleanup{baseline};
    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(baseline.string()));
    REQUIRE(widget.run());
    const double reading = widget.result()->rows[0].checks[0].value;
    REQUIRE(std::isfinite(reading));

    // One ulp below the reading: row 0 must fail, and both numbers must print
    // as distinct shortest round-trip strings, not as a rounded pair.
    const double limit = std::nextafter(reading, -std::numeric_limits<double>::infinity());
    REQUIRE(limit < reading);
    const fs::path path = writeFlow(
        "ulp_limit",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"max", limit}}})));
    ScopedRemove_test_test_flow_results cleanup{path};
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());
    REQUIRE_FALSE(widget.result()->rows[0].passed());

    const std::string reading_text = formatConditionValues({reading});
    const std::string limit_text = formatConditionValues({limit});
    REQUIRE(reading_text != limit_text);
    const std::string text = frame(widget, "ulp_limit");
    CHECK(text.find("max " + limit_text) != std::string::npos);
    CHECK(text.find(reading_text) != std::string::npos);
    CHECK(text.find("Out of range: above max") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_results,
                 "TestFlowWidget results: unavailable measurements are explained without checks",
                 "[test_flow][widget][results][unchecked]") {
    RfSimulatorApp app;
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.addMeasurement(amplifier.id(), 0, "peak_freq_Hz"));
    REQUIRE(widget.addMeasurement(amplifier.id(), 0, "snr_dB"));
    REQUIRE(widget.run());
    const std::string ref = std::to_string(amplifier.id()) + ":0:";
    auto text = frame(widget, "unchecked_unavailable");
    CHECK(text.find("Unavailable measurements") != std::string::npos);
    CHECK(text.find(ref + "peak_freq_Hz") != std::string::npos);
    CHECK(text.find(ref + "snr_dB") != std::string::npos);
    CHECK(countOf(text, "No check") >= 2);
    CHECK(text.find("Requires a finite tone") != std::string::npos);
    CHECK(text.find("Requires a usable tone and measurable spectrum/noise") != std::string::npos);

    REQUIRE(widget.addCheck(amplifier.id(), 0, "peak_freq_Hz", 1e9, std::nullopt));
    REQUIRE(widget.run());
    text = frame(widget, "mixed_unavailable");
    CHECK(text.find("Unavailable measurements") != std::string::npos);
    CHECK(text.find(ref + "snr_dB") != std::string::npos);
    CHECK(text.find("No check") != std::string::npos);
    CHECK(text.find("Check applies") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_results,
                 "TestFlowWidget: replacement does not carry check limits to another flow",
                 "[test_flow][widget][replacement][check]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
    const std::string ref = std::to_string(amplifier.id()) + ":0:power_dBm";
    const auto a = writeFlow(
        "replace_check_a",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"max", -25.0}}})));
    const auto b = writeFlow(
        "replace_check_b",
        flowJson(generator.id(), amplifier.id(), "power_dBm",
                 nlohmann::json::array({nlohmann::json{{"metric_ref", ref}, {"max", 10.0}}})));
    ScopedRemove_test_test_flow_results cleanup_a{a}, cleanup_b{b};
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(a.string()));
    REQUIRE(widget.beginEditingMeasurement(0));
    REQUIRE(widget.authoringCheckMaxText() == "-25");
    REQUIRE(widget.loadFlow(b.string()));
    CHECK(widget.authoringCheckMaxText().empty());
    navigateTo(widget, "Add check");
    pressKey(widget, ImGuiKey_Space);
    REQUIRE(widget.spec().checks.size() == 1);
    CHECK(widget.spec().checks[0].max == 10.0);
    REQUIRE(widget.run());
    for (const auto &row : widget.result()->rows)
        CHECK(row.passed());
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_results,
                 "TestFlowWidget results: an excluded tone is identified for banded peak to noise",
                 "[test_flow][widget][results][band]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.addMeasurement(generator.id(), 0, "peak_freq_Hz"));
    REQUIRE(widget.addMeasurement(generator.id(), 0, "peak_to_noise_dB", 1.0, 2.0));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows[0].metrics[0].valid);
    REQUIRE_FALSE(widget.result()->rows[0].metrics[1].valid);
    const auto json = widget.result()->toJson();
    const std::string ref = std::to_string(generator.id()) + ":0:peak_to_noise_dB";
    CHECK(json["rows"][0]["metrics"][ref]["unavailable_reason"] ==
          "No tone in the selected band; peak-to-noise requires an in-band tone.");
    const std::string text = frame(widget, "band_excluded");
    CHECK(text.find("No tone in the selected band") != std::string::npos);
    CHECK(text.find("No check") != std::string::npos);
}
