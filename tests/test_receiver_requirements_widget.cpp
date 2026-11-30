// Headless-frame coverage for the Receiver Requirements view's "Budget prediction"
// table. The table has eight fixed-width columns (Output through OOB), about 690 px
// wide. In a dock too narrow for them the table keeps its column widths and scrolls
// horizontally, so the SNR and OOB verdicts stay reachable; in a dock that holds them
// it has no horizontal range. The widget records the table's horizontal scroll range
// (budgetPredictionScrollMaxX()), because a headless frame has no other way to read
// the table's geometry.
//
// A scrolling ImGui table that lies wholly below the window's visible area is culled
// by BeginTable(), so these windows are tall enough to show the table.
#include "imgui.h"
#include "receiver_requirements.h"
#include "receiver_requirements_widget.h"
#include "rf_budget_cascade.h"

#include <catch2/catch_test_macros.hpp>

namespace {

struct ImGuiFixture {
    ImGuiFixture() {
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
    ~ImGuiFixture() { ImGui::DestroyContext(); }
};

// One headless frame drawing the Receiver Requirements view in a pinned `size` window.
void drawReceiverFrame(ReceiverRequirementsWidget &widget, ReceiverRequirementsSet &set,
                       const RfBudgetEvaluation &budget, ImVec2 size,
                       const ReceiverRequirementsEvaluation &result = {}) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    widget.draw("Receiver Requirements", nullptr, set, result, budget);
    ImGui::Render();
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture,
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

    // A 420 px dock cannot hold the eight columns: the table scrolls.
    const ImVec2 narrow(420.0f, 2000.0f);
    drawReceiverFrame(widget, set, budget, narrow);
    drawReceiverFrame(widget, set, budget, narrow);
    REQUIRE(widget.budgetPredictionScrollMaxX() > 0.0f);
}

TEST_CASE_METHOD(ImGuiFixture,
                 "Receiver measured result wraps its Limit and Observed cells when narrow",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    config.gain = ReceiverGainLimits{19.5, 20.5};
    set.modes.push_back({"HF receive", config, 1});
    set.next_mode_id = 2;

    // An observed range that needs about 133 px ("19.500 to 20.500 dB").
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

TEST_CASE_METHOD(ImGuiFixture, "Receiver measured result words fit their cells at 443 px",
                 "[receiver_requirements][widget]") {
    ReceiverRequirementsSet set;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    config.gain = ReceiverGainLimits{-40.0, 0.0};
    set.modes.push_back({"HF receive", config, 1});
    set.next_mode_id = 2;

    // "-40.000 to 0.000 dB" is the widest observed range the Gain row can draw.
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
