// Headless-frame coverage for the Receiver Requirements view's "Budget prediction" table and
// "Measured result" table. The budget table has eight fixed-width columns (Output through OOB).
// In a dock too narrow for them it keeps its column widths and scrolls horizontally, so the SNR
// and OOB verdicts stay reachable: it scrolls at 443 px and fits at 540 px and 744 px. The widget
// records the table's horizontal scroll range (budgetPredictionScrollMaxX()) and the widest
// measured word's overhang (measuredResultWordOverhang()), because a headless frame has no other
// way to read the geometry. Each width is drawn for eight frames, the steady state.
//
// A scrolling ImGui table that lies wholly below the window's visible area is culled by
// BeginTable(), so these windows are tall enough to show the table.
#include "imgui.h"
#include "imgui_internal.h"
#include "implot.h"
#include "receiver_performance_measurement.h"
#include "receiver_requirements.h"
#include "receiver_requirements_widget.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_view_ui.h"

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace {

struct ImPlotContextGuard_test_receiver_requirements_widget {
    ImPlotContextGuard_test_receiver_requirements_widget() { ImPlot::CreateContext(); }
    ~ImPlotContextGuard_test_receiver_requirements_widget() { ImPlot::DestroyContext(); }
    ImPlotContextGuard_test_receiver_requirements_widget(
        const ImPlotContextGuard_test_receiver_requirements_widget &) = delete;
    ImPlotContextGuard_test_receiver_requirements_widget &
    operator=(const ImPlotContextGuard_test_receiver_requirements_widget &) = delete;
};

struct ImGuiFixture_test_receiver_requirements_widget {
    ImGuiFixture_test_receiver_requirements_widget() {
        ImGui::CreateContext();
        // A bare context has a (-1,-1) DisplaySize sentinel, and with no renderer backend
        // the font atlas must be built explicitly (NewFrame asserts TexIsBuilt).
        // Tall enough to show the test windows: ImGui clips a window to the display, and
        // a table below the display edge is culled before it can report a scroll range.
        ImGui::GetIO().DisplaySize = ImVec2(1280, 2400);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_receiver_requirements_widget() { ImGui::DestroyContext(); }
};

// One headless frame drawing the Receiver Requirements view in a pinned `size` window.
void drawReceiverFrame(ReceiverRequirementsWidget &widget, ReceiverRequirementsSet &set,
                       const RfBudgetEvaluation &budget, ImVec2 size,
                       const ReceiverRequirementsEvaluation &result = {},
                       const RfBudget *records = nullptr) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    widget.draw("Receiver Requirements", nullptr, set, result, budget, records);
    ImGui::Render();
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver reports retained invalid data without modes",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    set.invalid_reason = "malformed project data";
    ReceiverRequirementsWidget widget;
    ImGui::NewFrame();
    ImGui::Begin("Capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowSize(ImVec2(900.0f, 2000.0f), ImGuiCond_Always);
    widget.draw("Receiver Requirements", nullptr, set, {});
    const std::string rendered = GImGui->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::End();
    ImGui::Render();
    CHECK(rendered.find("malformed project data") != std::string::npos);
}
TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver OOB previews distinguish nearby frequencies",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1e9;
    config.band_stop_Hz = 2e9;
    config.gain = ReceiverGainLimits{0.0, 10.0};
    config.oob_suppression = {{ReceiverOOBSuppressionAnchor::BandStart, -0.1, 30.0},
                              {ReceiverOOBSuppressionAnchor::BandStart, -0.2, 30.0}};
    ReceiverRequirementsSet set;
    set.modes.push_back({"Test", config, 1});
    ReceiverRequirementsWidget widget;
    ImGui::NewFrame();
    ImGui::Begin("Capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowSize(ImVec2(900.0f, 2000.0f), ImGuiCond_Always);
    widget.draw("Receiver Requirements", nullptr, set, {});
    const std::string rendered = GImGui->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::End();
    ImGui::Render();
    // Parse every "@ <value> MHz" preview and compare within 1e-9 MHz (1e-3 Hz), so the
    // check does not depend on the binary tail of the printed digits.
    const auto previewNear = [&rendered](double expected_MHz) {
        for (std::size_t pos = rendered.find("@ "); pos != std::string::npos;
             pos = rendered.find("@ ", pos + 2)) {
            const double value = std::strtod(rendered.c_str() + pos + 2, nullptr);
            if (std::fabs(value - expected_MHz) < 1e-9)
                return true;
        }
        return false;
    };
    CHECK(previewNear(999.9999999));
    CHECK(previewNear(999.9999998));
}

TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver budget prediction scrolls horizontally when the dock is narrow",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    set.modes.push_back({"HF receive", config, 1});
    set.next_mode_id = 2;

    RfBudgetCascade cascade;
    cascade.output = "OUT1";
    cascade.frequencies_Hz = {30.0e6, 50.0e6, 70.0e6};
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "HF receive";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    RfBudgetEvaluation budget;
    budget.modes.push_back(mode);

    ReceiverRequirementsWidget widget;
    // A 900 px dock (stacked layout) holds all eight columns: no horizontal range.
    const ImVec2 wide(900.0f, 2000.0f);
    drawReceiverFrame(widget, set, budget, wide);
    drawReceiverFrame(widget, set, budget, wide);
    REQUIRE(widget.budgetPredictionScrollMaxX() == 0.0f);

    // A 420 px dock cannot hold the nine columns: the table scrolls.
    const ImVec2 narrow(420.0f, 2000.0f);
    drawReceiverFrame(widget, set, budget, narrow);
    drawReceiverFrame(widget, set, budget, narrow);
    REQUIRE(widget.budgetPredictionScrollMaxX() > 0.0f);
}

TEST_CASE("Receiver and RF Budget share one dB range format and budgeted mode label",
          "[receiver_requirements][widget]") {
    // Ranges: at least two decimals, "to" between the ends, the unit last; "-" when nothing is set.
    CHECK(rf_view_ui::limitRange(19.5, 20.5, "dB") == "19.50 to 20.50 dB");
    CHECK(rf_view_ui::limitRange(std::nullopt, 5.0, "dB") == "max 5.00 dB");
    CHECK(rf_view_ui::limitRange(10.0, std::nullopt, "dBm") == "min 10.00 dBm");
    CHECK(rf_view_ui::limitRange(std::nullopt, std::nullopt, "dB") == "-");

    // A limit keeps the digits it was typed with, to three decimals; a computed value rounds
    // there and its trailing zeros go, so 3.0103 reads 3.01 and not 3.010300.
    CHECK(rf_view_ui::limitRange(std::nullopt, 5.004, "dB") == "max 5.004 dB");
    CHECK(rf_view_ui::limitRange(0.125, 0.5, "dB") == "0.125 to 0.50 dB");
    CHECK(rf_view_ui::limitRange(std::nullopt, 3.0102999566398116, "dB") == "max 3.01 dB");
    // Floating-point noise next to a typed value does not print extra digits.
    CHECK(rf_view_ui::limitRange(19.499999999999996, std::nullopt, "dB") == "min 19.50 dB");

    ReceiverMetricEvaluation metric;
    CHECK(rf_view_ui::observedString(metric, "dB") == "-");
    metric.observed_min = -40.0;
    metric.observed_max = 0.0;
    CHECK(rf_view_ui::observedString(metric, "dB") == "-40.00 to 0.00 dB");
    metric.observed_max = -40.0;
    CHECK(rf_view_ui::observedString(metric, "dB") == "-40.00 dB");

    // Two range ends closer than 0.001 print the same at three decimals; they show to six, so the
    // range still reads as a range rather than "x to x".
    metric.observed_min = 20.0001;
    metric.observed_max = 20.0004;
    CHECK(rf_view_ui::observedString(metric, "dB") == "20.0001 to 20.0004 dB");
    metric.observed_min = 20.001;
    metric.observed_max = 20.004;
    CHECK(rf_view_ui::observedString(metric, "dB") == "20.001 to 20.004 dB");

    // The Mode combos tag a mode only when it has a budget record.
    CHECK(rf_view_ui::modeLabel("HF receive", true) == "HF receive (budgeted)");
    CHECK(rf_view_ui::modeLabel("HF receive", false) == "HF receive");
}

TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver Mode combo tags the modes that have a budget record",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    set.modes.push_back({"HF receive", config, 1});
    set.modes.push_back({"LF receive", config, 2});
    set.next_mode_id = 3;

    // The tag comes from the budget records passed to draw(), not from the mode names.
    RfBudget records;
    ensureRfBudgetModeRecord(records, 1);
    const RfBudgetEvaluation budget;
    ReceiverRequirementsWidget widget;
    drawReceiverFrame(widget, set, budget, ImVec2(900.0f, 2000.0f), {}, &records);
    REQUIRE(widget.modeLabels() == std::vector<std::string>{"HF receive (budgeted)", "LF receive"});
    REQUIRE(widget.modePreview() == "HF receive (budgeted)");

    // Without records, no mode is tagged.
    drawReceiverFrame(widget, set, budget, ImVec2(900.0f, 2000.0f));
    REQUIRE(widget.modeLabels() == std::vector<std::string>{"HF receive", "LF receive"});
    REQUIRE(widget.modePreview() == "HF receive");
}

TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver measured result wraps its Limit and Observed cells when narrow",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    config.gain = ReceiverGainLimits{19.5, 20.5};
    set.modes.push_back({"HF receive", config, 1});
    set.next_mode_id = 2;

    // An observed range the Limit and Observed columns must wrap ("19.50 to 20.50 dB").
    ReceiverRequirementsEvaluation result;
    result.gain.status = ReceiverRequirementStatus::Pass;
    result.gain.observed_min = 19.5;
    result.gain.observed_max = 20.5;

    const RfBudgetEvaluation budget;
    ReceiverRequirementsWidget widget;
    // At 900 px the Limit and Observed columns hold the text on one line.
    drawReceiverFrame(widget, set, budget, ImVec2(900.0f, 2000.0f), result);
    drawReceiverFrame(widget, set, budget, ImVec2(900.0f, 2000.0f), result);
    const float one_line_height = widget.measuredResultHeight();
    REQUIRE(one_line_height > 0.0f);

    // At 420 px the two columns are about 80 px each: the text wraps, so the table grows.
    drawReceiverFrame(widget, set, budget, ImVec2(420.0f, 2000.0f), result);
    drawReceiverFrame(widget, set, budget, ImVec2(420.0f, 2000.0f), result);
    REQUIRE(widget.measuredResultHeight() > one_line_height);
}

TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver measured result words fit their cells at 443 px",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    config.gain = ReceiverGainLimits{-40.0, 0.0};
    set.modes.push_back({"HF receive", config, 1});
    set.next_mode_id = 2;

    // "-40.00 to 0.00 dB" is the widest observed range the Gain row can draw.
    ReceiverRequirementsEvaluation result;
    result.gain.status = ReceiverRequirementStatus::Pass;
    result.gain.observed_min = -40.0;
    result.gain.observed_max = 0.0;

    const RfBudgetEvaluation budget;
    ReceiverRequirementsWidget widget;
    drawReceiverFrame(widget, set, budget, ImVec2(443.0f, 2000.0f), result);
    drawReceiverFrame(widget, set, budget, ImVec2(443.0f, 2000.0f), result);
    REQUIRE(widget.measuredResultWordOverhang() == 0.0f);

    // Sanity check on the measure itself: at 300 px the cells are too narrow for a word,
    // and the overhang must show it.
    drawReceiverFrame(widget, set, budget, ImVec2(300.0f, 2000.0f), result);
    drawReceiverFrame(widget, set, budget, ImVec2(300.0f, 2000.0f), result);
    REQUIRE(widget.measuredResultWordOverhang() > 0.0f);
}

TEST_CASE_METHOD(
    ImGuiFixture_test_receiver_requirements_widget,
    "Receiver budget prediction scrolls at 443 and 540 px, fits at 744 px, and measured words fit",
    "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    config.gain = ReceiverGainLimits{-40.0, 0.0};
    set.modes.push_back({"HF receive", config, 1});
    set.next_mode_id = 2;

    // Budget prediction: one output whose verdicts mix the statuses a real chain shows (Overall,
    // Gain and OOB fail, IIP3 is incomplete, NF, output power and SNR pass), so the pill widths
    // match a real verdict.
    RfBudgetCascade cascade;
    cascade.output = "OUT1";
    cascade.frequencies_Hz = {30.0e6, 50.0e6, 70.0e6};
    ReceiverRequirementsEvaluation &verdict = cascade.verdict;
    verdict.overall = ReceiverRequirementStatus::Fail;
    verdict.gain.status = ReceiverRequirementStatus::Fail;
    verdict.noise_figure.status = ReceiverRequirementStatus::Pass;
    verdict.output_power.status = ReceiverRequirementStatus::Pass;
    verdict.iip3.status = ReceiverRequirementStatus::Incomplete;
    verdict.snr.status = ReceiverRequirementStatus::Pass;
    verdict.oob_suppression.status = ReceiverRequirementStatus::Fail;
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "HF receive";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    RfBudgetEvaluation budget;
    budget.modes.push_back(mode);

    // Measured result: the widest Gain range the row draws, "-40.00 to 0.00 dB".
    ReceiverRequirementsEvaluation result;
    result.gain.status = ReceiverRequirementStatus::Pass;
    result.gain.observed_min = -40.0;
    result.gain.observed_max = 0.0;

    ReceiverRequirementsWidget widget;
    // Eight frames, the steady state: nested auto-resize children settle over several frames.
    const auto drawSteadyState = [&](float width) {
        for (int frame = 0; frame < 8; ++frame)
            drawReceiverFrame(widget, set, budget, ImVec2(width, 2000.0f), result);
    };

    // Below 744 px the budget table overflows and scrolls, so its P1dB, SNR, and OOB columns
    // stay reachable; without ScrollX the narrow cases fail. At 744 px the table fits, and that
    // case proves the fit. The measured words must fit at every width.
    SECTION("443 px dock") {
        drawSteadyState(443.0f);
        REQUIRE(widget.budgetPredictionScrollMaxX() > 0.0f);
        REQUIRE(widget.measuredResultWordOverhang() == 0.0f);
    }
    SECTION("540 px dock") {
        drawSteadyState(540.0f);
        REQUIRE(widget.budgetPredictionScrollMaxX() > 0.0f);
        REQUIRE(widget.measuredResultWordOverhang() == 0.0f);
    }
    SECTION("744 px dock") {
        drawSteadyState(744.0f);
        REQUIRE(widget.budgetPredictionScrollMaxX() == 0.0f);
        REQUIRE(widget.measuredResultWordOverhang() == 0.0f);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver measured result shows SNR and out-of-band rows and coverage",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    config.gain = ReceiverGainLimits{0.0, 10.0};
    config.snr = ReceiverSNRLimit{10.0, 1.0e6};
    config.measurement_conditions.input_level_dBm = -30.0;
    config.oob_suppression = {{ReceiverOOBSuppressionAnchor::BandStart, -5.0e6, 30.0}};
    set.modes.push_back({"HF receive", config, 1});

    ReceiverRequirementsEvaluation result;
    result.gain.status = ReceiverRequirementStatus::Pass;
    result.gain.observed_min = 5.0;
    result.gain.observed_max = 5.0;
    result.snr_measured = true;
    result.snr.status = ReceiverRequirementStatus::Pass;
    result.snr.observed_min = 20.0;
    result.snr.observed_max = 20.0;
    result.oob_suppression.status = ReceiverRequirementStatus::Pass;
    result.oob_suppression.observed_min = 30.0;
    result.oob_suppression.observed_max = 30.0;
    result.overall = ReceiverRequirementStatus::Pass;

    ReceiverRequirementsWidget widget;
    ImGui::NewFrame();
    ImGui::Begin("Capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowSize(ImVec2(900.0f, 2000.0f), ImGuiCond_Always);
    widget.draw("Receiver Requirements", nullptr, set, result, {});
    const std::string rendered = GImGui->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::End();
    ImGui::Render();
    CHECK(rendered.find("SNR") != std::string::npos);
    CHECK(rendered.find("Out-of-band") != std::string::npos);
    CHECK(rendered.find("Measured Overall covers: Gain, SNR, OOB suppression") !=
          std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver measured result renders the input P1dB row and gain curve",
                 "[receiver_requirements][widget][p1db]") {
    ImPlotContextGuard_test_receiver_requirements_widget plot_context;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    config.input_p1db_min_dBm = 5.0;
    config.measurement_conditions.p1db = ReceiverP1dBTestSettings{-20.0, 15.0, 1.0};
    ReceiverRequirementsSet set;
    set.modes.push_back({"P1dB", config, 1});
    set.next_mode_id = 2;

    ReceiverRequirementsState state{config, {}};
    const std::vector<double> frequencies{1.0e9, 1.5e9, 2.0e9};
    const auto result = evaluateReceiverRequirements(state, 0.9e9, 2.1e9, frequencies, {}, {}, {},
                                                     {}, true, {}, {6.0, 5.5, 8.0});
    REQUIRE(result.p1db.status == ReceiverRequirementStatus::Pass);

    ReceiverPerformanceMeasurements performance;
    performance.frequencies_Hz = frequencies;
    performance.input_p1db_dBm = {6.0, 5.5, 8.0};
    performance.output_p1db_dBm = {20.0, 19.5, 22.0};
    performance.p1db_input_levels_dBm = {-20.0, -10.0, 0.0, 10.0};
    performance.p1db_gain_dB = {
        {14.0, 13.9, 13.2, 10.5}, {14.0, 13.8, 12.8, 9.5}, {14.0, 13.9, 13.5, 12.0}};

    ReceiverRequirementsWidget widget;
    ImGui::NewFrame();
    ImGui::Begin("Capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowSize(ImVec2(900.0f, 2000.0f), ImGuiCond_Always);
    widget.draw("Receiver Requirements", nullptr, set, result, {}, nullptr, nullptr, &performance);
    const std::string rendered = GImGui->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::End();
    ImGui::Render();
    CHECK(rendered.find("Enable P1dB") != std::string::npos);
    CHECK(rendered.find("Input P1dB min (dBm)") != std::string::npos);
    CHECK(rendered.find("Input P1dB") != std::string::npos);
    CHECK(rendered.find("Gain vs input power") != std::string::npos);
    CHECK(rendered.find("Worst in-band point at 1500 MHz") != std::string::npos);
    CHECK(rendered.find("Measured Overall covers: P1dB") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_receiver_requirements_widget,
                 "Receiver budget prediction shows analytic phase-noise figures",
                 "[receiver_requirements][widget][phase_noise]") {
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    config.snr = ReceiverSNRLimit{10.0, 1.0e6};
    ReceiverRequirementsSet set;
    set.modes.push_back({"Phase noise", config, 1});
    set.next_mode_id = 2;

    RfBudgetSeries snr;
    snr.values = {37.0, 37.0};
    snr.reasons = {0, 0};
    RfBudgetSeries floor;
    floor.values = {-46.0, -46.0};
    floor.reasons = {0, 0};
    RfBudgetStageResult mixer;
    mixer.stage = "MIX";
    mixer.is_mixer = true;
    mixer.has_phase_noise_profile = true;
    mixer.phase_noise_snr_dB = snr;
    mixer.reciprocal_mixing_floor_dBm = floor;
    RfBudgetCascade cascade;
    cascade.output = "IF";
    cascade.frequencies_Hz = {1.0e9, 1.5e9, 2.0e9};
    cascade.stages.push_back(mixer);
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "Phase noise";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    RfBudgetEvaluation budget;
    budget.modes.push_back(mode);

    ReceiverRequirementsWidget widget;
    ImGui::NewFrame();
    ImGui::Begin("Capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowSize(ImVec2(900.0f, 2000.0f), ImGuiCond_Always);
    widget.draw("Receiver Requirements", nullptr, set, {}, budget, nullptr);
    const std::string rendered = GImGui->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::End();
    ImGui::Render();
    CHECK(rendered.find("Phase-noise prediction") != std::string::npos);
    CHECK(rendered.find("IF: phase-noise-limited SNR 37.00 dB, reciprocal mixing floor -46.00 "
                        "dBm") != std::string::npos);
}
