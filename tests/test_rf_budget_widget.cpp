// Headless-frame coverage for the RF Budget view's signal-chain layout
// (View > RF Budget). The budget input, stage blocks in table order, and outputs
// appear in a strip that scrolls horizontally when the dock is narrow. Feeds
// name the wiring; adjacency does not. The widget records interactive item rects
// (as TestFlowWidget::lastButtonRects() does), because a headless frame has no
// label-based item lookup without the ImGui Test Engine; these tests press at
// those rects with real mouse events.
//
// Coverage map, so a reviewer does not have to reconstruct it: this file
// covers the arrangement (block order, narrow-dock scroll, culled blocks)
// and the button-driven edits (add/remove/rename, unfed warnings, the
// 32-stage cap, the cascade selector one-line/wrap layouts, the verdict strip's content edge at
// 443, 540 and 744 px, the sweep's reserved height inside the default panel with a many-stage
// budget), and the cascade output and plot metric selectors.
#include "component_library.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "implot.h"
#include "implot_internal.h"
#include "receiver_requirements.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_budget_plot_metrics.h"
#include "rf_budget_widget.h"
#include "rf_view_ui.h"
#include "test_temp_paths.h"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <sstream>
#include <string>

namespace {

using Catch::Approx;

struct ImGuiFixture_test_rf_budget_widget {
    ImGuiFixture_test_rf_budget_widget() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        // A bare context has a (-1,-1) DisplaySize sentinel, and with no
        // renderer backend the font atlas must be built explicitly (NewFrame
        // asserts TexIsBuilt).
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_rf_budget_widget() {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// Three wired stages (amplifier -> splitter -> filter): the amplifier is fed
// from the budget input, the splitter and the filter from the stage before
// them, and one output names the splitter's second port.
RfBudget wiredBudget() {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    REQUIRE(addRfBudgetStage(budget, "splitter", error));
    REQUIRE(addRfBudgetStage(budget, "filter", error));
    budget.stages[1].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 0};
    budget.stages[2].inputs[0] = RfBudgetFeed{std::string("Stage 2"), 0};
    REQUIRE(addRfBudgetOutput(budget, 1, 1, error));
    return budget;
}

// One headless frame drawing the RF Budget view in a pinned `size` window; an
// optional `after` runs between the widget's draw and the frame's render, for
// queries that are only valid while the frame is current.
void drawBudgetFrame(RfBudgetWidget &widget, RfBudget &budget, ImVec2 size,
                     const std::function<void()> &after = nullptr) {
    ReceiverRequirementsSet requirements;
    ComponentLibrary library;
    RfBudgetEvaluation evaluation;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    widget.draw("RF Budget", nullptr, budget, requirements, library, evaluation);
    if (after)
        after();
    ImGui::Render();
}

// One headless frame with a caller-built requirements set and evaluation, for
// the cascade section's selector layout.
void drawBudgetFrame(RfBudgetWidget &widget, RfBudget &budget,
                     const ReceiverRequirementsSet &requirements,
                     const RfBudgetEvaluation &evaluation, ImVec2 size) {
    ComponentLibrary library;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    widget.draw("RF Budget", nullptr, budget, requirements, library, evaluation);
    ImGui::Render();
}

ImVec2 rectCenter(const float rect[4]) {
    return ImVec2((rect[0] + rect[2]) * 0.5f, (rect[1] + rect[3]) * 0.5f);
}

bool rectIsEmpty(const float rect[4]) { return rect[2] <= rect[0] || rect[3] <= rect[1]; }

// A real click at `rect`: the pointer is parked off-window for a frame,
// pressed on the next, released on the one after.
void clickRect(RfBudgetWidget &widget, RfBudget &budget, ImVec2 size, const float rect[4]) {
    const ImVec2 centre = rectCenter(rect);
    ImGui::GetIO().AddMousePosEvent(2.0f, 2.0f);
    drawBudgetFrame(widget, budget, size);
    ImGui::GetIO().AddMousePosEvent(centre.x, centre.y);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    drawBudgetFrame(widget, budget, size);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    drawBudgetFrame(widget, budget, size);
}

// True when a popup is open after this frame's draw (the stage Remove confirmation).
bool removeStagePopupOpen(RfBudgetWidget &widget, RfBudget &budget, ImVec2 size) {
    bool open = false;
    drawBudgetFrame(widget, budget, size, [&] {
        open =
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    });
    return open;
}

struct WidgetMismatchTempDir {
    WidgetMismatchTempDir()
        : root(std::filesystem::temp_directory_path() /
               ("rf_budget_widget_mismatch_" + test_temp_paths::processTag())) {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root);
    }
    ~WidgetMismatchTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
    void write(const std::string &name, const std::string &contents) const {
        std::ofstream out(root / name, std::ios::binary);
        out << contents;
    }
    std::filesystem::path root;
};

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget, "RF Budget confirms destructive type changes",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "splitter", error));
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    budget.stages[0].params = {{"gain_dB", 3}};
    budget.stages[1].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 0};
    budget.stages[2].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 1};
    REQUIRE(addRfBudgetOutput(budget, 0, 1, error));
    REQUIRE(addRfBudgetOutput(budget, 1, 0, error));
    setRfBudgetOverride(budget, 7, "Stage 1", "gain_dB", 4);
    const RfBudget original = budget;
    ImGui::GetIO().DisplaySize = ImVec2(2000, 1000);
    RfBudgetWidget widget;
    int changes = 0;
    widget.onChange = [&] { ++changes; };
    const ImVec2 size(1800, 900);
    for (int i = 0; i < 8; ++i)
        drawBudgetFrame(widget, budget, size);
    const auto selectAmplifier = [&] {
        clickRect(widget, budget, size, widget.lastItemRects().stages[0].type_combo);
        REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
        ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        REQUIRE(popup != nullptr);
        const float x = popup->Pos.x + 30.0f;
        const float y = popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                        0.5f * ImGui::GetTextLineHeightWithSpacing();
        const float rect[] = {x - 1, y - 1, x + 1, y + 1};
        clickRect(widget, budget, size, rect);
        drawBudgetFrame(widget, budget, size);
    };
    selectAmplifier();
    CHECK(budget == original);
    CHECK(changes == 0);
    const auto losses = widget.lastItemRects().stage_type_losses;
    CHECK(std::find(losses.begin(), losses.end(), "Parameter: gain_dB") != losses.end());
    CHECK(std::find(losses.begin(), losses.end(), "Orphaned mode 7 override: gain_dB") !=
          losses.end());
    CHECK(std::find(losses.begin(), losses.end(), "Stage 3 input 0 from output 1") != losses.end());
    CHECK(std::find(losses.begin(), losses.end(), "Budget output OUT 1 from output 1") !=
          losses.end());
    clickRect(widget, budget, size, widget.lastItemRects().stage_type_cancel);
    CHECK(budget == original);
    CHECK(changes == 0);
    selectAmplifier();
    ++budget.point_count;
    clickRect(widget, budget, size, widget.lastItemRects().stage_type_confirm);
    CHECK(widget.error() == "Budget changed; choose the stage type again.");
    CHECK(changes == 0);
    drawBudgetFrame(widget, budget, size);
    selectAmplifier();
    clickRect(widget, budget, size, widget.lastItemRects().stage_type_confirm);
    CHECK(widget.error().empty());
    CHECK(changes == 1);
    CHECK(budget.stages[0].type == "amplifier");
    CHECK(budget.stages[0].params.empty());
    CHECK(budget.modes[0].overrides.empty());
    CHECK(budget.stages[1].inputs[0] == original.stages[1].inputs[0]);
    CHECK_FALSE(budget.stages[2].inputs[0]);
    REQUIRE(budget.outputs.size() == 1);
    CHECK(budget.outputs[0] == original.outputs[1]);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget, "RF Budget warning names affected modes",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "attenuator", error));
    setRfBudgetOverride(budget, 7, "Stage 1", "atten_dB", 4);
    setRfBudgetOverride(budget, 42, "Stage 1", "atten_dB", 5);
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back({"Wideband receive", std::nullopt, 7});
    requirements.modes.push_back({"Narrowband receive", std::nullopt, 11});
    requirements.selected = 1;
    requirements.next_mode_id = 12;
    RfBudgetEvaluation evaluation;
    ImGui::GetIO().DisplaySize = ImVec2(1600, 1000);
    RfBudgetWidget widget;
    const ImVec2 size(1400, 900);
    const auto frame = [&] { drawBudgetFrame(widget, budget, requirements, evaluation, size); };
    const auto click = [&](ImVec2 pos) {
        ImGui::GetIO().AddMousePosEvent(pos.x, pos.y);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    };
    for (int i = 0; i < 8; ++i)
        frame();
    click(rectCenter(widget.lastItemRects().stages[0].type_combo));
    REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
    ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    click(ImVec2(popup->Pos.x + 30.0f, popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                                           0.5f * ImGui::GetTextLineHeightWithSpacing()));
    frame();
    const auto &losses = widget.lastItemRects().stage_type_losses;
    CHECK(std::find(losses.begin(), losses.end(), "Mode 'Wideband receive' override: atten_dB") !=
          losses.end());
    CHECK(std::find(losses.begin(), losses.end(), "Orphaned mode 42 override: atten_dB") !=
          losses.end());
    CHECK(std::none_of(losses.begin(), losses.end(), [](const auto &loss) {
        return loss.find("Narrowband receive") != std::string::npos;
    }));
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget type confirmation preserves and disconnects evaluated routes",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "splitter_1to4", error));
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    budget.point_count = 2;
    budget.stages[1].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 0};
    budget.stages[2].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 1};
    REQUIRE(addRfBudgetOutput(budget, 1, 0, error));
    REQUIRE(addRfBudgetOutput(budget, 2, 0, error));
    REQUIRE(addRfBudgetOutput(budget, 0, 2, error));
    ensureRfBudgetModeRecord(budget, 1);
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    config.measurement_conditions.input_level_dBm = -30.0;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back({"Band", config, 1});
    requirements.next_mode_id = 2;
    ComponentLibrary library;
    REQUIRE_FALSE(validateRfBudget(budget));
    const auto checkRoutes = [&](bool changed) {
        const auto evaluation = evaluateRfBudget(budget, requirements, library);
        REQUIRE(evaluation.modes.size() == 1);
        const auto &mode = evaluation.modes[0];
        REQUIRE(mode.cascades.size() == (changed ? 1 : 3));
        CHECK(mode.cascades[0].output == "OUT 1");
        REQUIRE(mode.cascades[0].stages.size() == 2);
        CHECK(mode.cascades[0].stages[0].stage == "Stage 1");
        CHECK(mode.cascades[0].stages[1].stage == "Stage 2");
        if (changed) {
            REQUIRE(mode.unreached.size() == 1);
            CHECK(mode.unreached[0].output == "OUT 2");
        } else {
            CHECK(mode.unreached.empty());
            CHECK(mode.cascades[1].output == "OUT 2");
            CHECK(mode.cascades[2].output == "OUT 3");
        }
    };
    checkRoutes(false);
    ImGui::GetIO().DisplaySize = ImVec2(2000, 1000);
    RfBudgetWidget widget;
    const ImVec2 size(1800, 900);
    for (int i = 0; i < 8; ++i)
        drawBudgetFrame(widget, budget, size);
    const auto selectAmplifier = [&] {
        clickRect(widget, budget, size, widget.lastItemRects().stages[0].type_combo);
        REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
        ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        REQUIRE(popup != nullptr);
        const float x = popup->Pos.x + 30.0f;
        const float y = popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                        0.5f * ImGui::GetTextLineHeightWithSpacing();
        const float rect[] = {x - 1, y - 1, x + 1, y + 1};
        clickRect(widget, budget, size, rect);
        drawBudgetFrame(widget, budget, size);
    };
    selectAmplifier();
    clickRect(widget, budget, size, widget.lastItemRects().stage_type_cancel);
    checkRoutes(false);
    selectAmplifier();
    clickRect(widget, budget, size, widget.lastItemRects().stage_type_confirm);
    REQUIRE(budget.outputs.size() == 2);
    CHECK(budget.outputs[0].name == "OUT 1");
    CHECK(budget.outputs[1].name == "OUT 2");
    checkRoutes(true);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget type change distinguishes lost feeds from retained feeds",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "rf_switch_spdt_2to1", error));
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    budget.stages[0].inputs[1] = RfBudgetFeed{std::string("Stage 2"), 0};
    budget.stages[0].source = RfBudgetStageSource::Library;
    budget.stages[0].part_number = "SW-1";
    ImGui::GetIO().DisplaySize = ImVec2(1600, 1000);
    RfBudgetWidget widget;
    int changes = 0;
    widget.onChange = [&] { ++changes; };
    const ImVec2 size(1400, 900);
    for (int i = 0; i < 8; ++i)
        drawBudgetFrame(widget, budget, size);
    const auto selectAmplifier = [&] {
        clickRect(widget, budget, size, widget.lastItemRects().stages[0].type_combo);
        REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
        ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        REQUIRE(popup != nullptr);
        const float x = popup->Pos.x + 30.0f;
        const float y = popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                        0.5f * ImGui::GetTextLineHeightWithSpacing();
        const float rect[] = {x - 1, y - 1, x + 1, y + 1};
        clickRect(widget, budget, size, rect);
        drawBudgetFrame(widget, budget, size);
    };
    const RfBudget original = budget;
    selectAmplifier();
    const auto losses = widget.lastItemRects().stage_type_losses;
    CHECK(std::find(losses.begin(), losses.end(), "Library part: SW-1") != losses.end());
    CHECK(std::find(losses.begin(), losses.end(), "Input 1 feed: Stage 2 out 0") != losses.end());
    clickRect(widget, budget, size, widget.lastItemRects().stage_type_cancel);
    CHECK(budget == original);
    budget.stages[0].part_number.clear();
    budget.stages[0].inputs[1].reset();
    selectAmplifier();
    CHECK(budget.stages[0].type == "amplifier");
    REQUIRE(budget.stages[0].inputs.size() == 1);
    CHECK(budget.stages[0].inputs[0] == original.stages[0].inputs[0]);
    CHECK(changes == 1);
    CHECK(widget.lastItemRects().stage_type_losses.empty());
}

namespace {

// One requirement mode and one cascade output: the state the cascade selectors draw.
void fillCascadeSelectorState(ReceiverRequirementsSet &requirements,
                              RfBudgetEvaluation &evaluation) {
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    requirements.modes.push_back({"HF receive", config, 1});
    requirements.next_mode_id = 2;

    RfBudgetStageResult stage;
    stage.stage = "Preamp";
    RfBudgetCascade cascade;
    cascade.output = "OUT1";
    cascade.frequencies_Hz = {30.0e6, 50.0e6, 70.0e6};
    cascade.stages.push_back(stage);
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "HF receive";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    evaluation.modes.push_back(mode);
}

ImGuiWindow *stagePlotWindow(ImGuiWindow *parent, const char *output) {
    const ImGuiID output_id = ImHashStr(output, 0, parent->ID);
    const ImGuiID child_id = ImHashStr("stage_plot_scroll", 0, output_id);
    char name[128];
    std::snprintf(name, sizeof(name), "%s/stage_plot_scroll_%08X", parent->Name, child_id);
    return ImGui::FindWindowByName(name);
}

ImPlotPlot *stagePlot(ImGuiWindow *parent, const char *output) {
    ImGuiWindow *child = stagePlotWindow(parent, output);
    if (!child)
        return nullptr;
    return ImPlot::GetCurrentContext()->Plots.GetByKey(ImHashStr("##stage_plot", 0, child->ID));
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget mode switches retain output and nearest frequency or explain fallback",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillCascadeSelectorState(requirements, evaluation);
    auto other_output = evaluation.modes[0].cascades[0];
    other_output.output = "OUT2";
    evaluation.modes[0].cascades.push_back(other_output);
    requirements.modes.push_back({"Second", requirements.modes[0].config, 2});
    auto second = evaluation.modes[0];
    second.mode_id = 2;
    std::swap(second.cascades[0], second.cascades[1]);
    second.cascades[0].frequencies_Hz = {10.0e6, 40.0e6, 55.0e6};
    evaluation.modes.push_back(second);
    requirements.modes.push_back({"Third", requirements.modes[0].config, 3});
    auto third = second;
    third.mode_id = 3;
    third.cascades.erase(third.cascades.begin());
    third.cascades[0].frequencies_Hz = {10.0e6, 60.0e6, 100.0e6};
    evaluation.modes.push_back(third);
    requirements.modes.push_back({"Empty", requirements.modes[0].config, 4});
    auto empty = third;
    empty.mode_id = 4;
    empty.cascades.clear();
    evaluation.modes.push_back(empty);
    requirements.modes.push_back({"No points", requirements.modes[0].config, 5});
    auto no_points = third;
    no_points.mode_id = 5;
    no_points.cascades[0].frequencies_Hz.clear();
    evaluation.modes.push_back(no_points);

    ImGui::GetIO().DisplaySize = ImVec2(1600, 2400);
    RfBudgetWidget widget;
    const ImVec2 size(1200, 2200);
    const auto frame = [&] { drawBudgetFrame(widget, budget, requirements, evaluation, size); };
    const auto click = [&](ImVec2 pos) {
        ImGui::GetIO().AddMousePosEvent(pos.x, pos.y);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    };
    frame();
    ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window != nullptr);
    for (const char *output : {"OUT1", "OUT2"}) {
        const ImGuiID id = ImHashStr(output, 0, window->ID);
        window->StateStorage.SetInt(ImHashStr("At one frequency", 0, id), 1);
    }
    for (int i = 0; i < 8; ++i)
        frame();
    click(rectCenter(widget.lastItemRects().cascade_output_combo));
    REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
    ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    click(ImVec2(popup->Pos.x + 30.0f, popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                                           1.5f * ImGui::GetTextLineHeightWithSpacing()));
    click(rectCenter(widget.lastItemRects().detail_slider));
    REQUIRE(widget.lastItemRects().cascade_output == "OUT2");
    REQUIRE(widget.lastItemRects().detail_point == 1); // 50 MHz

    click(rectCenter(widget.lastItemRects().cascade_mode_combo));
    REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
    popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    click(ImVec2(popup->Pos.x + 30.0f, popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                                           1.5f * ImGui::GetTextLineHeightWithSpacing()));
    CHECK(widget.lastItemRects().cascade_output == "OUT2");
    CHECK(widget.lastItemRects().detail_point == 2); // 55 MHz, not the old index
    CHECK(widget.lastItemRects().cascade_context_notice.empty());

    requirements.selected = 2;
    frame();
    CHECK(widget.lastItemRects().cascade_output == "OUT1");
    CHECK(widget.lastItemRects().detail_point == 1); // 60 MHz
    CHECK(widget.lastItemRects().cascade_context_notice.find("output unavailable") !=
          std::string::npos);

    requirements.selected = 4;
    frame();
    CHECK(widget.lastItemRects().cascade_output == "OUT1");
    CHECK(widget.lastItemRects().cascade_context_notice.find("No valid frequency") !=
          std::string::npos);

    requirements.selected = 3;
    frame();
    CHECK(widget.lastItemRects().cascade_context_notice.find("unavailable") != std::string::npos);
    requirements.selected = 0;
    frame();
    CHECK(widget.lastItemRects().cascade_output == "OUT1");
    CHECK(widget.lastItemRects().detail_point == 0);
    CHECK(widget.lastItemRects().cascade_context_notice.find("frequency unavailable") !=
          std::string::npos);
    CHECK(widget.lastItemRects().cascade_context_notice.find("output unavailable") !=
          std::string::npos);
    click(rectCenter(widget.lastItemRects().detail_slider));
    frame();
    CHECK(widget.lastItemRects().detail_point == 1);
    CHECK(widget.lastItemRects().cascade_context_notice.find("frequency unavailable") ==
          std::string::npos);
    CHECK(widget.lastItemRects().cascade_context_notice.find("output unavailable") !=
          std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget stage plot follows metric and output selection",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillCascadeSelectorState(requirements, evaluation);
    auto &first = evaluation.modes[0].cascades[0];
    first.stages[0].stage = "Splitter";
    first.stages[0].gain_dB.values = {10.0, 11.0, 12.0};
    first.stages[0].cumulative_gain_dB.values = {10.0, 11.0, 12.0};
    RfBudgetStageResult left;
    left.stage = "Left";
    left.gain_dB.values = {20.0, 21.0, 22.0};
    left.cumulative_gain_dB.values = {30.0, 32.0, 34.0};
    first.stages.push_back(left);
    RfBudgetCascade second = first;
    second.output = "OUT2";
    second.warnings = {"Join: budget excludes noise from unselected branches."};
    second.stages[1].stage = "Right";
    second.stages[1].gain_dB.values = {50.0, 53.0, 56.0};
    second.stages[1].cumulative_gain_dB.values = {60.0, 64.0, 68.0};
    second.stages[1].cumulative_nf_dB.values = {3.0, 4.0, 5.0};
    second.stages[0].oip3_out_dBm.values = {70.0, 71.0, 72.0};
    second.stages[1].oip3_out_dBm.values = {80.0, 81.0, 82.0};
    evaluation.modes[0].cascades.push_back(second);

    ImGui::GetIO().DisplaySize = ImVec2(1600, 2400);
    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 2200.0f);
    const auto frame = [&] { drawBudgetFrame(widget, budget, requirements, evaluation, size); };
    const auto click = [&](ImVec2 pos) {
        ImGui::GetIO().AddMousePosEvent(pos.x, pos.y);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    };
    frame();
    ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window != nullptr);
    const auto openDetail = [&](const char *output) {
        const ImGuiID output_id = ImHashStr(output, 0, window->ID);
        window->StateStorage.SetInt(ImHashStr("At one frequency", 0, output_id), 1);
    };
    openDetail("OUT1");
    openDetail("OUT2");
    for (int i = 0; i < 8; ++i)
        frame();
    const auto plotFor = [&](const char *output) { return stagePlot(window, output); };
    const auto checkPlot = [&](const char *output, const char *branch, double first_value,
                               double second_value) {
        ImPlotPlot *plot = plotFor(output);
        REQUIRE(plot != nullptr);
        const auto &ticks = plot->Axes[ImAxis_X1].Ticker;
        REQUIRE(ticks.Ticks.Size == 2);
        CHECK(std::string(ticks.TextBuffer.Buf.Data + ticks.Ticks[0].TextOffset) == "Splitter");
        CHECK(std::string(ticks.TextBuffer.Buf.Data + ticks.Ticks[1].TextOffset) == branch);
        const auto &x = plot->Axes[ImAxis_X1];
        const auto &y = plot->Axes[ImAxis_Y1];
        const auto hasVertex = [&](double px, double py) {
            for (const ImDrawVert &v : stagePlotWindow(window, output)->DrawList->VtxBuffer) {
                if (std::abs(v.pos.x - x.PlotToPixels(px)) < 5.0f &&
                    std::abs(v.pos.y - y.PlotToPixels(py)) < 5.0f)
                    return true;
            }
            return false;
        };
        CHECK(hasVertex(0.0, first_value));
        CHECK(hasVertex(1.0, second_value));
    };
    checkPlot("OUT1", "Left", 10.0, 20.0);
    CHECK(widget.lastItemRects().point_metric_guidance == "Point table column: Gain (dB)");

    ImPlotPlot *plot = plotFor("OUT1");
    const float combo_y =
        plot->FrameRect.Min.y - ImGui::GetStyle().ItemSpacing.y - ImGui::GetFrameHeight() * 0.5f;
    click(ImVec2(plot->FrameRect.Min.x + 30.0f, combo_y));
    REQUIRE(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
    ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    click(ImVec2(popup->Pos.x + 30.0f, popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                                           1.5f * ImGui::GetTextLineHeightWithSpacing()));
    frame();
    checkPlot("OUT1", "Left", 10.0, 30.0);
    CHECK(widget.lastItemRects().point_metric_guidance == "Point table column: Cum gain (dB)");

    click(rectCenter(widget.lastItemRects().cascade_output_combo));
    REQUIRE(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
    popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    click(ImVec2(popup->Pos.x + 30.0f, popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                                           1.5f * ImGui::GetTextLineHeightWithSpacing()));
    frame();
    checkPlot("OUT2", "Right", 10.0, 60.0);
    CHECK(widget.lastItemRects().point_metric_guidance == "Point table column: Cum gain (dB)");
    click(rectCenter(widget.lastItemRects().detail_slider));
    REQUIRE(widget.lastItemRects().detail_point == 1);
    for (int i = 0; i < 3; ++i)
        frame();
    checkPlot("OUT2", "Right", 11.0, 64.0);
    ComponentLibrary library;
    ImGui::NewFrame();
    ImGui::Begin("Log capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    widget.draw("RF Budget", nullptr, budget, requirements, library, evaluation);
    const std::string rendered = ImGui::GetCurrentContext()->LogBuffer.c_str();
    ImGui::End();
    ImGui::LogFinish();
    ImGui::Render();
    CHECK(rendered.find("Join: budget excludes noise from unselected branches.") !=
          std::string::npos);
    const auto iip3_header = rendered.find("Cum IIP3 (dBm)");
    REQUIRE(iip3_header != std::string::npos);
    const auto header = rendered.rfind("Stage", iip3_header);
    REQUIRE(header != std::string::npos);
    const auto table_row = rendered.find("Right (0/0)", iip3_header);
    REQUIRE(table_row != std::string::npos);
    const auto column = [&](std::size_t row, int index) {
        for (int i = 0; i < index && row != std::string::npos; ++i) {
            row = rendered.find('|', row);
            if (row != std::string::npos)
                ++row;
        }
        if (row == std::string::npos)
            return std::string{};
        const auto end = rendered.find('|', row);
        if (end == std::string::npos)
            return std::string{};
        const auto first = rendered.find_first_not_of(" \t\r\n", row);
        const auto last = rendered.find_last_not_of(" \t\r\n", end - 1);
        if (first == std::string::npos || first > last)
            return std::string{};
        return rendered.substr(first, last - first + 1);
    };
    CHECK(column(header, 8) == "Cum gain (dB)");
    CHECK(column(table_row, 8) == "64.00");
    const int selected_point = widget.lastItemRects().detail_point;
    plot = plotFor("OUT2");
    REQUIRE(plot != nullptr);
    click(ImVec2(plot->FrameRect.Min.x + 30.0f, plot->FrameRect.Min.y -
                                                    ImGui::GetStyle().ItemSpacing.y -
                                                    ImGui::GetFrameHeight() * 0.5f));
    REQUIRE(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
    popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    click(ImVec2(popup->Pos.x + 30.0f, popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                                           6.5f * ImGui::GetTextLineHeightWithSpacing()));
    frame();
    CHECK(widget.lastItemRects().point_metric_guidance ==
          "No dedicated point table column for this metric.");
    CHECK(widget.lastItemRects().detail_point == selected_point);
    REQUIRE(plotFor("OUT2") != nullptr);
    checkPlot("OUT2", "Right", 71.0, 81.0);
}

TEST_CASE("RF Budget metrics without point columns remain distinct", "[rf_budget][widget]") {
    CHECK(kRfBudgetPlotMetrics[6].point_column == nullptr);  // cumulative output OIP3
    CHECK(kRfBudgetPlotMetrics[8].point_column == nullptr);  // output SNR
    CHECK(kRfBudgetPlotMetrics[13].point_column == nullptr); // DR2
    CHECK(std::string(kRfBudgetPlotMetrics[5].point_column) == "Cum IIP3 (dBm)");
    CHECK(std::string(kRfBudgetPlotMetrics[17].point_column) == "Image noise (dB)");
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget failure jump follows the selected output and sample",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillCascadeSelectorState(requirements, evaluation);
    auto &first = evaluation.modes[0].cascades[0];
    first.stages[0].stage = "Stage 1";
    first.stages[0].cumulative_gain_dB.values = {20.0, 20.0, 20.0};
    RfBudgetStageResult next;
    next.stage = "Stage 2";
    next.cumulative_gain_dB.values = {16.99, 16.99, 16.99};
    first.stages.push_back(next);
    first.failures.push_back(
        {"Gain", "dB", RfBudgetLimitSide::Minimum, 30.0, 10.0, 50.0e6, "Stage 1", 20.0});
    RfBudgetCascade second = first;
    second.output = "OUT2";
    second.failures[0].worst_frequency_Hz = 70.0e6;
    second.failures[0].stage = "Stage 2";
    evaluation.modes[0].cascades.push_back(second);

    ImGui::GetIO().DisplaySize = ImVec2(1600, 2400);
    const ImVec2 size(1200, 2200);
    RfBudgetWidget widget;
    const auto frame = [&] { drawBudgetFrame(widget, budget, requirements, evaluation, size); };
    const auto click = [&](ImVec2 pos) {
        ImGui::GetIO().AddMousePosEvent(pos.x, pos.y);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    };
    for (int i = 0; i < 8; ++i)
        frame();
    REQUIRE(widget.lastItemRects().failure_jumps.size() == 1);
    click(rectCenter(widget.lastItemRects().failure_jumps[0].data()));
    CHECK(widget.lastItemRects().detail_point == 1);
    CHECK(widget.lastItemRects().crossing_stage == "Stage 1");
    ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window != nullptr);
    window->Scroll.y = 0.0f;
    for (int i = 0; i < 3; ++i)
        frame();
    click(rectCenter(widget.lastItemRects().cascade_output_combo));
    ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    click(ImVec2(popup->Pos.x + 30.0f, popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                                           1.5f * ImGui::GetTextLineHeightWithSpacing()));
    CHECK(widget.lastItemRects().crossing_stage.empty());
    click(rectCenter(widget.lastItemRects().failure_jumps[0].data()));
    CHECK(widget.lastItemRects().detail_point == 2);
    CHECK(widget.lastItemRects().crossing_stage == "Stage 2");
    window->Scroll.y = 0.0f;
    for (int i = 0; i < 3; ++i)
        frame();
    auto &failure = evaluation.modes[0].cascades[1].failures[0];
    failure.worst_frequency_Hz = 65.0e6;
    frame();
    click(rectCenter(widget.lastItemRects().failure_jumps[0].data()));
    CHECK(widget.lastItemRects().detail_point == 2);
    CHECK(widget.lastItemRects().crossing_stage.empty());
    failure.worst_frequency_Hz = 50.0e6;
    failure.stage = "Missing stage";
    frame();
    click(rectCenter(widget.lastItemRects().failure_jumps[0].data()));
    CHECK(widget.lastItemRects().detail_point == 1);
    CHECK(widget.lastItemRects().crossing_stage.empty());
    window->Scroll.y = 0.0f;
    for (int i = 0; i < 3; ++i)
        frame();
    failure.metric = "Out-of-band suppression";
    failure.worst_frequency_Hz = 70.0e6 + 0.5;
    failure.stage = "Stage 2";
    frame();
    click(rectCenter(widget.lastItemRects().failure_jumps[0].data()));
    CHECK(widget.lastItemRects().detail_point == 2);
    CHECK(widget.lastItemRects().crossing_stage == "Stage 2");
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget failure jump traces the reported branched gain example",
                 "[rf_budget][widget]") {
    RfBudget budget;
    budget.point_count = 5;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    REQUIRE(addRfBudgetStage(budget, "splitter", error));
    REQUIRE(addRfBudgetStage(budget, "equalizer", error));
    budget.stages[0].inputs[0] = RfBudgetFeed{std::nullopt, 0};
    budget.stages[0].params = {{"gain_dB", 20.0}};
    budget.stages[1].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 0};
    budget.stages[2].inputs[0] = RfBudgetFeed{std::string("Stage 2"), 0};
    budget.stages[2].params = {
        {"ref_gain_dB", 0.0}, {"ref_freq_Hz", 5e6}, {"slope_dB_per_decade", 10.0}};
    REQUIRE(addRfBudgetOutput(budget, 2, 0, error));
    REQUIRE(addRfBudgetOutput(budget, 1, 1, error));
    ensureRfBudgetModeRecord(budget, 1);
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1e6;
    config.band_stop_Hz = 5e6;
    config.gain = ReceiverGainLimits{30.0, 60.0};
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back({"Mode", config, 1});
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 2);
    const auto &first = evaluation.modes[0].cascades[0];
    REQUIRE(first.failures.size() == 1);
    CHECK(first.failures[0].worst_frequency_Hz == 1e6);
    CHECK(first.failures[0].stage == "Stage 1");
    CHECK(std::abs(first.failures[0].worst_value - 10.0) < 0.05);
    CHECK(std::abs(first.stages[1].cumulative_gain_dB.values[0] - 16.99) < 0.05);
    CHECK(evaluation.modes[0].cascades[1].failures[0].stage == "Stage 1");
    ImGui::GetIO().DisplaySize = ImVec2(1600, 2400);
    ImVec2 size(1200, 2200);
    RfBudgetWidget widget;
    const auto frame = [&] { drawBudgetFrame(widget, budget, requirements, evaluation, size); };
    for (int i = 0; i < 8; ++i)
        frame();
    const ImVec2 pos = rectCenter(widget.lastItemRects().failure_jumps[0].data());
    ImGui::GetIO().AddMousePosEvent(pos.x, pos.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    CHECK(widget.lastItemRects().detail_point == 0);
    CHECK(widget.lastItemRects().crossing_stage == "Stage 1");
    size = ImVec2(760, 800);
    ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window != nullptr);
    const ImGuiID output_id = ImHashStr(first.output.c_str(), 0, window->ID);
    window->StateStorage.SetInt(ImHashStr("At one frequency", 0, output_id), 0);
    for (int i = 0; i < 8; ++i)
        frame();
    window->Scroll.y = std::clamp(window->Scroll.y + widget.lastItemRects().failure_jumps[0][1] -
                                      window->InnerClipRect.Min.y - 20.0f,
                                  0.0f, window->ScrollMax.y);
    for (int i = 0; i < 4; ++i)
        frame();
    const ImVec2 narrow_pos = rectCenter(widget.lastItemRects().failure_jumps[0].data());
    ImGui::GetIO().AddMousePosEvent(narrow_pos.x, narrow_pos.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    for (int i = 0; i < 4; ++i)
        frame();
    CHECK(widget.lastItemRects().detail_point == 0);
    CHECK(widget.lastItemRects().crossing_stage == "Stage 1");
    CHECK(widget.lastItemRects().detail_slider[1] >= window->InnerClipRect.Min.y);
    CHECK(widget.lastItemRects().detail_slider[3] <= window->InnerClipRect.Max.y);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget stage names fit a scrollable default-width plot",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillCascadeSelectorState(requirements, evaluation);
    auto &stages = evaluation.modes[0].cascades[0].stages;
    stages.clear();
    for (int i = 0; i < 8; ++i) {
        RfBudgetStageResult stage;
        stage.stage = "Descriptive receiver stage " + std::to_string(i + 1);
        stage.gain_dB.values = {double(i), double(i), double(i)};
        stages.push_back(stage);
    }
    ImGui::GetIO().DisplaySize = ImVec2(1280, 2400);
    RfBudgetWidget widget;
    const ImVec2 size(760.0f, 2200.0f);
    const auto frame = [&] { drawBudgetFrame(widget, budget, requirements, evaluation, size); };
    frame();
    ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window != nullptr);
    const ImGuiID output_id = ImHashStr("OUT1", 0, window->ID);
    window->StateStorage.SetInt(ImHashStr("At one frequency", 0, output_id), 1);
    for (int i = 0; i < 8; ++i)
        frame();
    ImGuiWindow *child = stagePlotWindow(window, "OUT1");
    REQUIRE(child != nullptr);
    REQUIRE(child->ScrollMax.x > 0.0f);
    ImPlotPlot *plot = stagePlot(window, "OUT1");
    REQUIRE(plot != nullptr);
    const auto &axis = plot->Axes[ImAxis_X1];
    REQUIRE(axis.Ticker.Ticks.Size == 8);
    for (int i = 0; i < 8; ++i) {
        const auto &tick = axis.Ticker.Ticks[i];
        CHECK(std::string(axis.Ticker.TextBuffer.Buf.Data + tick.TextOffset) == stages[i].stage);
        const float left = axis.PlotToPixels(i) - tick.LabelSize.x * 0.5f;
        const float right = axis.PlotToPixels(i) + tick.LabelSize.x * 0.5f;
        CHECK(left >= plot->FrameRect.Min.x);
        CHECK(right <= plot->FrameRect.Max.x);
        if (i > 0) {
            const auto &previous = axis.Ticker.Ticks[i - 1];
            CHECK(left > axis.PlotToPixels(i - 1) + previous.LabelSize.x * 0.5f);
        }
    }
    CHECK(plot->Axes[ImAxis_Y1].LabelOffset == -1);
    child->Scroll.x = child->ScrollMax.x;
    frame();
    const auto &last_tick = plot->Axes[ImAxis_X1].Ticker.Ticks[7];
    const float last_right = plot->Axes[ImAxis_X1].PlotToPixels(7) + last_tick.LabelSize.x * 0.5f;
    CHECK(last_right <= child->InnerClipRect.Max.x);
    CHECK(plot->Axes[ImAxis_X1].PlotToPixels(7) - last_tick.LabelSize.x * 0.5f >=
          child->InnerClipRect.Min.x);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget point table remains reachable with the stage plot open",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillCascadeSelectorState(requirements, evaluation);
    auto &stages = evaluation.modes[0].cascades[0].stages;
    stages[0].gain_dB.values = {10.0, 10.0, 10.0};
    stages[0].stage = "First line\nSecond line\nThird line";
    stages.push_back(stages[0]);
    stages.back().stage = "Second stage";
    ImGui::GetIO().DisplaySize = ImVec2(1600, 1600);
    RfBudgetWidget widget;
    for (float scale : {1.0f, 1.8f}) {
        ImGui::GetIO().FontGlobalScale = scale;
        for (ImVec2 size : {ImVec2(420, 600), ImVec2(540, 800), ImVec2(760, 1000)}) {
            const auto frame = [&] {
                drawBudgetFrame(widget, budget, requirements, evaluation, size);
            };
            frame();
            ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
            REQUIRE(window != nullptr);
            const ImGuiID output_id = ImHashStr("OUT1", 0, window->ID);
            window->StateStorage.SetInt(ImHashStr("At one frequency", 0, output_id), 1);
            for (int i = 0; i < 8; ++i)
                frame();
            ImGuiWindow *plot_window = stagePlotWindow(window, "OUT1");
            REQUIRE(plot_window != nullptr);
            window->Scroll.y =
                std::clamp(window->Scroll.y + plot_window->Pos.y - window->InnerClipRect.Min.y,
                           0.0f, window->ScrollMax.y);
            for (int i = 0; i < 8; ++i)
                frame();
            CHECK(plot_window->Rect().Min.y >= window->InnerClipRect.Min.y - 1.0f);
            CHECK(plot_window->Rect().Max.y <= window->InnerClipRect.Max.y + 1.0f);
            window->Scroll.y = window->ScrollMax.y;
            for (int i = 0; i < 8; ++i)
                frame();
            const ImGuiID table_id = ImHashStr("budget_cascade", 0, output_id);
            char name[128];
            std::snprintf(name, sizeof(name), "%s/budget_cascade_%08X", window->Name, table_id);
            ImGuiWindow *table = ImGui::FindWindowByName(name);
            REQUIRE(table != nullptr);
            INFO("width=" << size.x << " height=" << size.y << " font scale=" << scale);
            CHECK(table->Size.y >= 3.0f * ImGui::GetTextLineHeight());
            CHECK(table->Rect().Max.y <= window->InnerClipRect.Max.y + 1.0f);
            CHECK(table->Rect().Min.y >= window->InnerClipRect.Min.y - 1.0f);
            CHECK(table->ScrollMax.x > 0.0f);
            CHECK(table->ScrollMax.y == 0.0f);
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget cascade selectors share a line only when they fit",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();

    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillCascadeSelectorState(requirements, evaluation);

    RfBudgetWidget widget;
    // A wide dock: the output selector rides the mode selector's line.
    const ImVec2 wide(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, requirements, evaluation, wide);
    drawBudgetFrame(widget, budget, requirements, evaluation, wide);
    const RfBudgetWidget::ItemRects &wide_rects = widget.lastItemRects();
    REQUIRE_FALSE(rectIsEmpty(wide_rects.cascade_mode_combo));
    REQUIRE_FALSE(rectIsEmpty(wide_rects.cascade_output_combo));
    REQUIRE(wide_rects.cascade_output_combo[0] > wide_rects.cascade_mode_combo[0]);
    REQUIRE(std::abs(wide_rects.cascade_output_combo[1] - wide_rects.cascade_mode_combo[1]) < 0.5f);
    REQUIRE(wide_rects.cascade_output_combo[2] <=
            20.0f + wide.x - ImGui::GetStyle().WindowPadding.x);

    // A narrow dock (a 420 px window at x = 20): the output selector wraps to
    // its own row and stays inside the window instead of overflowing the line
    // and growing a window scrollbar.
    const ImVec2 narrow(420.0f, 760.0f);
    drawBudgetFrame(widget, budget, requirements, evaluation, narrow);
    drawBudgetFrame(widget, budget, requirements, evaluation, narrow);
    const RfBudgetWidget::ItemRects &narrow_rects = widget.lastItemRects();
    REQUIRE_FALSE(rectIsEmpty(narrow_rects.cascade_output_combo));
    REQUIRE(narrow_rects.cascade_output_combo[1] > narrow_rects.cascade_mode_combo[1]);
    REQUIRE(narrow_rects.cascade_output_combo[2] < 20.0f + narrow.x);
}

namespace {

// Draws two frames at `width` and checks that the selectors wrap: the output selector sits on its
// own row, and its full extent, label included, ends inside the window's content edge.
void checkSelectorsWrap(RfBudgetWidget &widget, RfBudget &budget,
                        const ReceiverRequirementsSet &requirements,
                        const RfBudgetEvaluation &evaluation, float width) {
    const ImVec2 size(width, 760.0f);
    drawBudgetFrame(widget, budget, requirements, evaluation, size);
    drawBudgetFrame(widget, budget, requirements, evaluation, size);
    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE_FALSE(rectIsEmpty(rects.cascade_output_combo));
    REQUIRE(rects.cascade_output_combo[1] > rects.cascade_mode_combo[1]);
    REQUIRE(rects.cascade_output_combo[2] <= 20.0f + width - ImGui::GetStyle().WindowPadding.x);
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget cascade output selector wraps at 480 and 540 px",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillCascadeSelectorState(requirements, evaluation);
    RfBudgetWidget widget;

    // The "Mode" and "Output" labels count toward the one-line width. The old fixed 448 px fit
    // left them out, so the output selector shared the mode selector's line at these docks.
    SECTION("480 px dock") { checkSelectorsWrap(widget, budget, requirements, evaluation, 480.0f); }
    SECTION("540 px dock") { checkSelectorsWrap(widget, budget, requirements, evaluation, 540.0f); }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget stages read left to right as a signal chain", "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE(rects.stages.size() == 3);

    // The budget input block sits left of every stage, the stages run left to
    // right in table order, and the outputs block closes the chain on the
    // right.
    REQUIRE_FALSE(rectIsEmpty(rects.input_block));
    REQUIRE_FALSE(rectIsEmpty(rects.outputs_block));
    REQUIRE(rects.input_block[0] < rects.stages[0].block[0]);
    REQUIRE(rects.stages[0].block[0] < rects.stages[1].block[0]);
    REQUIRE(rects.stages[1].block[0] < rects.stages[2].block[0]);
    REQUIRE(rects.stages[2].block[0] < rects.outputs_block[0]);

    // The strip is one row: every block occupies the same vertical band.
    for (std::size_t index = 0; index < rects.stages.size(); ++index) {
        REQUIRE_FALSE(rectIsEmpty(rects.stages[index].block));
        REQUIRE(rects.stages[index].block[1] < rects.stages[index].block[3]);
    }

    // The wired ports are not flagged as unfed; the feed combos sit inside
    // their stage blocks.
    REQUIRE_FALSE(rects.stages[0].feed_unfed[0]);
    REQUIRE_FALSE(rectIsEmpty(rects.stages[0].feed_combo[0]));
    REQUIRE_FALSE(rectIsEmpty(rects.stages[1].feed_combo[0]));
    REQUIRE(rects.stages[0].feed_preview[0] == "Budget input");
    REQUIRE(rects.stages[1].feed_preview[0] == "Stage 1 out 0");
    REQUIRE(rects.stages[2].feed_preview[0] == "Stage 2 out 0");
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget lineup does not imply adjacent stages are wired",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "splitter", error));
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    REQUIRE(addRfBudgetStage(budget, "attenuator", error));
    REQUIRE(addRfBudgetStage(budget, "rf_switch_spdt_2to1", error));
    budget.stages[1].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 0};
    budget.stages[2].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 1};
    budget.stages[3].inputs[0] = RfBudgetFeed{std::string("Stage 2"), 0};
    budget.stages[3].inputs[1] = RfBudgetFeed{std::string("Stage 3"), 0};
    REQUIRE(addRfBudgetOutput(budget, 3, 0, error));

    ImGui::GetIO().DisplaySize = ImVec2(2400, 1000);
    RfBudgetWidget widget;
    const ImVec2 size(2200.0f, 900.0f);
    for (int i = 0; i < 8; ++i)
        drawBudgetFrame(widget, budget, size);

    const auto &rects = widget.lastItemRects();
    REQUIRE(rects.stages[1].feed_preview[0] == "Stage 1 out 0");
    REQUIRE(rects.stages[2].feed_preview[0] == "Stage 1 out 1");
    REQUIRE(rects.stages[3].feed_preview[0] == "Stage 2 out 0");
    REQUIRE(rects.stages[3].feed_preview[1] == "Stage 3 out 0");

    // The two adjacent branch blocks are not connected. No drawn geometry belongs in their gap.
    ImGuiWindow *chain = nullptr;
    for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
        if (std::strstr(window->Name, "/budget_chain_") &&
            !std::strstr(window->Name, "budget_stage_") &&
            !std::strstr(window->Name, "budget_chain_input") &&
            !std::strstr(window->Name, "budget_chain_outputs"))
            chain = window;
    }
    REQUIRE(chain != nullptr);
    for (const ImDrawVert &v : chain->DrawList->VtxBuffer) {
        CHECK_FALSE((v.pos.x > rects.stages[1].block[2] + 1.0f &&
                     v.pos.x < rects.stages[2].block[0] - 1.0f &&
                     v.pos.y > rects.stages[1].block[1] + 2.0f &&
                     v.pos.y < rects.stages[1].block[3] - 2.0f));
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget chain scrolls horizontally when the dock is narrow",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    RfBudgetWidget widget;
    const ImVec2 size(420.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    // The blocks keep their compact width; the strip carries what does not fit
    // in a horizontal scrollbar.
    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE(rects.stages.size() == 3);
    REQUIRE(rects.chain_scroll_max_x > 0.0f);
    REQUIRE(rects.input_block[0] < rects.stages[0].block[0]);
    REQUIRE(rects.stages[2].block[0] < rects.outputs_block[0]);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget empty view shows the hint, not blocks", "[rf_budget][widget]") {
    RfBudget budget;
    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE(rects.stages.empty());
    REQUIRE(rectIsEmpty(rects.input_block));
    REQUIRE(rectIsEmpty(rects.outputs_block));
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget toolbar and block buttons edit the model", "[rf_budget][widget]") {
    RfBudget budget;
    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    // Add Output is disabled with no stages: pressing its rect changes nothing.
    clickRect(widget, budget, size, widget.lastItemRects().add_output);
    REQUIRE(budget.outputs.empty());

    // Add Stage appends a fed amplifier block; its feed combo is wired to the
    // budget input, so the port is not flagged as unfed.
    clickRect(widget, budget, size, widget.lastItemRects().add_stage);
    REQUIRE(budget.stages.size() == 1);
    REQUIRE(budget.stages[0].name == "Stage 1");
    REQUIRE(budget.stages[0].type == "amplifier");
    REQUIRE(budget.stages[0].inputs[0] == RfBudgetFeed{std::nullopt, 0});

    // Add Output names the first stage's port 0.
    clickRect(widget, budget, size, widget.lastItemRects().add_output);
    REQUIRE(budget.outputs.size() == 1);
    REQUIRE(budget.outputs[0].stage == "Stage 1");
    REQUIRE(budget.outputs[0].port == 0);

    // The idealized source offers the Params editor instead of a part picker.
    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE_FALSE(rectIsEmpty(rects.stages[0].params_button));
    REQUIRE(rectIsEmpty(rects.stages[0].part_combo));
    REQUIRE_FALSE(rects.stages[0].feed_unfed[0]);

    // Rename opens the rename-stage modal.
    bool rename_open = false;
    clickRect(widget, budget, size, rects.stages[0].rename_button);
    // A string IsPopupOpen() hashes against the current window, which is no
    // longer the view once its draw returns; drawModals is the only thing that
    // opens a popup here, so any-open pins the modal.
    drawBudgetFrame(widget, budget, size, [&] {
        rename_open =
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    });
    REQUIRE(rename_open);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget Remove drops the stage's feeds and outputs", "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    // Removing the middle stage (the splitter) drops its output, and the
    // filter's feed from it is reset to unfed.
    clickRect(widget, budget, size, widget.lastItemRects().stages[1].remove_button);
    // Remove asks first, as Remove mode does: the popup confirms the deletion.
    REQUIRE(removeStagePopupOpen(widget, budget, size));
    clickRect(widget, budget, size, widget.lastItemRects().stage_remove_confirm);
    REQUIRE(budget.stages.size() == 2);
    REQUIRE(budget.stages[0].name == "Stage 1");
    REQUIRE(budget.stages[1].name == "Stage 3");
    REQUIRE(budget.stages[1].inputs[0] == std::nullopt);
    REQUIRE(budget.outputs.empty());

    // The chain redraws with the remaining stages left to right, and the
    // orphaned feed shows the unfed warning.
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);
    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE(rects.stages.size() == 2);
    REQUIRE(rects.input_block[0] < rects.stages[0].block[0]);
    REQUIRE(rects.stages[0].block[0] < rects.stages[1].block[0]);
    REQUIRE(rects.stages[1].block[0] < rects.outputs_block[0]);
    REQUIRE(rects.stages[1].feed_unfed[0]);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget Remove asks before deleting a stage", "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    // Keep stage closes the popup and leaves the chain and its output as they were.
    clickRect(widget, budget, size, widget.lastItemRects().stages[1].remove_button);
    REQUIRE(removeStagePopupOpen(widget, budget, size));
    clickRect(widget, budget, size, widget.lastItemRects().stage_remove_keep);
    REQUIRE_FALSE(removeStagePopupOpen(widget, budget, size));
    REQUIRE(budget.stages.size() == 3);
    REQUIRE(budget.stages[1].name == "Stage 2");
    REQUIRE(budget.stages[2].inputs[0] == RfBudgetFeed{std::string("Stage 2"), 0});
    REQUIRE_FALSE(budget.outputs.empty());
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget unfed input shows a warning preview", "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    REQUIRE(addRfBudgetStage(budget, "rf_switch_spdt_2to1", error));
    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    // The first stage is auto-fed from the budget input; the 2:1 switch's two
    // ports are unfed, and the second one is flagged on the recorded slot.
    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE_FALSE(rects.stages[0].feed_unfed[0]);
    REQUIRE(rects.stages[1].feed_unfed[0]);
    REQUIRE(rects.stages[1].feed_unfed[1]);
    REQUIRE_FALSE(rectIsEmpty(rects.stages[1].feed_combo[1]));
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget, "RF Budget chain holds all 32 stages in order",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    while (budget.stages.size() < kMaxRfBudgetStages)
        REQUIRE(addRfBudgetStage(budget, "attenuator", error));
    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    // Every stage gets its own block, in table order, left to right, ending at
    // the outputs block. Blocks scrolled out of the visible strip are culled
    // but still record their layout slot.
    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE(rects.stages.size() == kMaxRfBudgetStages);
    REQUIRE(rects.input_block[0] < rects.stages[0].block[0]);
    for (std::size_t index = 1; index < rects.stages.size(); ++index)
        REQUIRE(rects.stages[index - 1].block[0] < rects.stages[index].block[0]);
    REQUIRE(rects.stages.back().block[0] < rects.outputs_block[0]);
    REQUIRE(rects.chain_scroll_max_x > 0.0f);

    // The cap refuses a 33rd stage with one sentence on the error line.
    clickRect(widget, budget, size, rects.add_stage);
    REQUIRE(budget.stages.size() == kMaxRfBudgetStages);
    REQUIRE_FALSE(widget.error().empty());
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget verdict strip scrolls horizontally when the dock is narrow",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    requirements.modes.push_back({"HF receive", config, 1});
    requirements.next_mode_id = 2;

    RfBudgetStageResult stage;
    stage.stage = "Preamp";
    RfBudgetCascade cascade;
    cascade.output = "OUT1";
    cascade.frequencies_Hz = {30.0e6, 50.0e6, 70.0e6};
    cascade.stages.push_back(stage);
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "HF receive";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    RfBudgetEvaluation evaluation;
    evaluation.modes.push_back(mode);

    RfBudgetWidget widget;
    // The seven verdict pills (Overall through OOB) fit a wide dock with no
    // horizontal range; a 420 px dock cannot hold them, so the strip scrolls and
    // the SNR and OOB pills stay reachable.
    const ImVec2 wide(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, requirements, evaluation, wide);
    drawBudgetFrame(widget, budget, requirements, evaluation, wide);
    REQUIRE(widget.lastItemRects().verdict_scroll_max_x == 0.0f);

    const ImVec2 narrow(420.0f, 760.0f);
    drawBudgetFrame(widget, budget, requirements, evaluation, narrow);
    drawBudgetFrame(widget, budget, requirements, evaluation, narrow);
    REQUIRE(widget.lastItemRects().verdict_scroll_max_x > 0.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget verdict draws one line per failing limit", "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    requirements.modes.push_back({"HF receive", config, 1});
    requirements.next_mode_id = 2;

    RfBudgetStageResult stage;
    stage.stage = "Preamp";
    RfBudgetCascade cascade;
    cascade.output = "OUT1";
    cascade.frequencies_Hz = {30.0e6, 50.0e6, 70.0e6};
    cascade.stages.push_back(stage);
    RfBudgetFailure gain;
    gain.metric = "Gain";
    gain.unit = "dB";
    gain.stage = "Preamp";
    RfBudgetFailure oob;
    oob.metric = "Out-of-band suppression";
    oob.unit = "dB";
    oob.stage = "Preamp";

    const auto evaluationWith = [&](std::vector<RfBudgetFailure> failures) {
        RfBudgetCascade shown = cascade;
        shown.failures = std::move(failures);
        RfBudgetModeResult mode;
        mode.mode_id = 1;
        mode.mode_name = "HF receive";
        mode.status = RfBudgetModeStatus::Budgeted;
        mode.cascades.push_back(shown);
        RfBudgetEvaluation evaluation;
        evaluation.modes.push_back(mode);
        return evaluation;
    };

    RfBudgetWidget widget;
    const ImVec2 wide(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, requirements, evaluationWith({gain, oob}), wide);
    REQUIRE(widget.lastItemRects().verdict_failure_lines == 2);

    drawBudgetFrame(widget, budget, requirements, evaluationWith({}), wide);
    REQUIRE(widget.lastItemRects().verdict_failure_lines == 0);
}

namespace {

// Four wired stages (amplifier, digital step attenuator, splitter, filter) and one output on the
// filter: a real chain of the size the default panel shows.
RfBudget fourStageBudget() {
    RfBudget budget;
    std::string error;
    for (const char *type : {"amplifier", "digital_step_attenuator", "splitter", "filter"})
        REQUIRE(addRfBudgetStage(budget, type, error));
    budget.stages[1].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 0};
    budget.stages[2].inputs[0] = RfBudgetFeed{std::string("Stage 2"), 0};
    budget.stages[3].inputs[0] = RfBudgetFeed{std::string("Stage 3"), 0};
    REQUIRE(addRfBudgetOutput(budget, 3, 0, error));
    return budget;
}

// A finite in-band series, one value per frequency, so the plots draw curves rather than text.
RfBudgetSeries finiteSeries(std::vector<double> values) {
    RfBudgetSeries series;
    series.reasons.assign(values.size(), 0);
    series.values = std::move(values);
    return series;
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget worst-case table sits above the sweep inside the default panel",
                 "[rf_budget][widget]") {
    RfBudget budget = fourStageBudget();
    ReceiverRequirementsSet requirements;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    requirements.modes.push_back({"HF receive", config, 1});
    requirements.next_mode_id = 2;

    RfBudgetCascade cascade;
    cascade.output = "OUT1";
    cascade.frequencies_Hz = {30.0e6, 50.0e6, 70.0e6};
    for (int index = 0; index < 4; ++index) {
        RfBudgetStageResult stage;
        stage.stage = "Stage " + std::to_string(index + 1);
        stage.gain_dB = finiteSeries({10.0, 10.0, 10.0});
        stage.nf_dB = finiteSeries({3.0, 3.0, 3.0});
        stage.cumulative_gain_dB =
            finiteSeries({10.0 * (index + 1), 10.0 * (index + 1), 10.0 * (index + 1)});
        stage.cumulative_nf_dB = finiteSeries({3.0, 3.1, 3.2});
        stage.level_dBm = finiteSeries({-30.0, -30.0, -30.0});
        stage.p1db_headroom_dB = finiteSeries({20.0, 20.0, 20.0});
        cascade.stages.push_back(stage);
    }
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "HF receive";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    RfBudgetEvaluation evaluation;
    evaluation.modes.push_back(mode);

    // At 760 px the plots stack even if the viewport is too short to show both at once.
    ImGui::GetIO().DisplaySize = ImVec2(1280.0f, 1000.0f);
    const ImVec2 panel(760.0f, 800.0f);
    RfBudgetWidget widget;
    // Nested children settle over several frames; read the steady state.
    for (int frame = 0; frame < 8; ++frame)
        drawBudgetFrame(widget, budget, requirements, evaluation, panel);

    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE(rects.band_summary_bottom_y > rects.band_summary_top_y);
    // The stage table comes before the sweep section ...
    REQUIRE(rects.band_summary_bottom_y <= rects.sweep_top_y);
    // ... and ends inside the panel, above its bottom padding (the window sits at y 20).
    REQUIRE(rects.band_summary_bottom_y <= 20.0f + panel.y - ImGui::GetStyle().WindowPadding.y);
    // The table keeps its content height (header and four rows) rather than filling the panel.
    REQUIRE(rects.band_summary_bottom_y - rects.band_summary_top_y < 160.0f);
    // The sweep section starts inside the panel, and its plots are drawn below the table.
    REQUIRE(rects.sweep_top_y <= 20.0f + panel.y - ImGui::GetStyle().WindowPadding.y);
    REQUIRE(rects.sweep_bottom_y > rects.sweep_top_y);
}

namespace {

// The verdict strip as a real chain fills it: Overall, Gain and OOB fail, IIP3 is incomplete,
// and NF, output power and SNR pass. The status words set the pill widths.
void fillVerdictMix(RfBudgetEvaluation &evaluation) {
    ReceiverRequirementsEvaluation &verdict = evaluation.modes[0].cascades[0].verdict;
    verdict.overall = ReceiverRequirementStatus::Fail;
    verdict.gain.status = ReceiverRequirementStatus::Fail;
    verdict.noise_figure.status = ReceiverRequirementStatus::Pass;
    verdict.output_power.status = ReceiverRequirementStatus::Pass;
    verdict.iip3.status = ReceiverRequirementStatus::Incomplete;
    verdict.snr.status = ReceiverRequirementStatus::Pass;
    verdict.oob_suppression.status = ReceiverRequirementStatus::Fail;
}

// Eight frames, the steady state: nested auto-resize children settle over several frames (the
// chain strip reads 30 px at frame 2 and 207 px at frame 8), so the geometry is read after the
// eighth frame.
void drawSteadyState(RfBudgetWidget &widget, RfBudget &budget,
                     const ReceiverRequirementsSet &requirements,
                     const RfBudgetEvaluation &evaluation, float width) {
    for (int frame = 0; frame < 8; ++frame)
        drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 760.0f));
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget verdict strip fits at 744 px and scrolls at 443 and 540 px",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillCascadeSelectorState(requirements, evaluation);
    fillVerdictMix(evaluation);
    RfBudgetWidget widget;

    // At 443 and 540 px the strip overflows and scrolls, so P1dB, SNR, and OOB stay reachable.
    // That assertion only proves overflow: with ScrollX removed the window's own range still
    // reads positive. The fit at 744 px is the content-edge proof; with ScrollX removed the
    // 744 px case fails.
    SECTION("443 px dock") {
        drawSteadyState(widget, budget, requirements, evaluation, 443.0f);
        REQUIRE(widget.lastItemRects().verdict_scroll_max_x > 0.0f);
    }
    SECTION("540 px dock") {
        drawSteadyState(widget, budget, requirements, evaluation, 540.0f);
        REQUIRE(widget.lastItemRects().verdict_scroll_max_x > 0.0f);
    }
    SECTION("744 px dock") {
        drawSteadyState(widget, budget, requirements, evaluation, 744.0f);
        REQUIRE(widget.lastItemRects().verdict_scroll_max_x == 0.0f);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget shows the entire unreached-output diagnostic in a narrow dock",
                 "[rf_budget][widget]") {
    RfBudget budget;
    ReceiverRequirementsSet requirements;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 40e6;
    config.band_stop_Hz = 60e6;
    requirements.modes.push_back({"Receive", config, 1});

    const std::string root = "project/rf-sim-libraries/" + std::string(180, 'a') + "/";
    const std::string reason = "Library part AM1084 is ambiguous: '" + root +
                               "AM1084-original.json' '" + root +
                               "am1084-duplicate.json'. "
                               "Rename the extra part and refresh the Component Library.";
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.unreached = {{"IF2", reason}};
    RfBudgetEvaluation evaluation;
    evaluation.modes.push_back(std::move(mode));
    const std::string text = "IF2: " + reason;
    const auto glyphs = text.size() - std::count(text.begin(), text.end(), ' ');

    RfBudgetWidget widget;
    drawSteadyState(widget, budget, requirements, evaluation, 744.0f);
    const auto *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window);
    const ImU32 diagnostic_color = ImGui::ColorConvertFloat4ToU32(rf_view_ui::failColor());
    const auto &vertices = window->DrawList->VtxBuffer;
    // The default font emits a quad per visible non-space glyph. A clipped line omits
    // glyphs, including the second filename and the instructions at the end.
    const auto visible_vertices =
        std::count_if(vertices.begin(), vertices.end(), [&](const ImDrawVert &vertex) {
            return vertex.col == diagnostic_color && window->InnerClipRect.Contains(vertex.pos);
        });
    CHECK(visible_vertices == 4 * glyphs);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget Mode overrides combo tags the modes that have a budget record",
                 "[rf_budget][widget]") {
    ReceiverRequirementsSet requirements;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    requirements.modes.push_back({"HF receive", config, 1});
    requirements.modes.push_back({"LF receive", config, 2});
    requirements.next_mode_id = 3;
    RfBudget budget;
    ensureRfBudgetModeRecord(budget, 1);
    RfBudgetEvaluation evaluation;
    RfBudgetWidget widget;

    // The tag comes from the budget's records, not from the mode names.
    drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(900.0f, 760.0f));
    REQUIRE(widget.overrideModeLabels() ==
            std::vector<std::string>{"HF receive (budgeted)", "LF receive"});

    eraseRfBudgetModeRecord(budget, 1);
    drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(900.0f, 760.0f));
    REQUIRE(widget.overrideModeLabels() == std::vector<std::string>{"HF receive", "LF receive"});
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget cascade names the mode's input level and SNR bandwidth",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    config.measurement_conditions.input_level_dBm = -30.0;
    config.snr = ReceiverSNRLimit{10.0, 1.0e6};
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back({"HF receive", config, 1});
    requirements.next_mode_id = 2;

    RfBudgetStageResult stage;
    stage.stage = "Preamp";
    RfBudgetCascade cascade;
    cascade.output = "OUT1";
    cascade.frequencies_Hz = {30.0e6, 50.0e6, 70.0e6};
    cascade.stages.push_back(stage);
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "HF receive";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    RfBudgetEvaluation evaluation;
    evaluation.modes.push_back(mode);

    RfBudgetWidget widget;
    drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(900.0f, 760.0f));
    REQUIRE(widget.cascadeConditions() == "Input level -30.00 dBm, SNR bandwidth 1 MHz.");

    // With no input level the line names the missing level and what it leaves unpredicted.
    requirements.modes[0].config->measurement_conditions.input_level_dBm.reset();
    drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(900.0f, 760.0f));
    REQUIRE(widget.cascadeConditions() ==
            "Input level not set, SNR bandwidth 1 MHz. Output power and SNR are not predicted.");

    // A mode with no evaluation shows no cascade, so no conditions line.
    RfBudgetEvaluation empty;
    drawBudgetFrame(widget, budget, requirements, empty, ImVec2(900.0f, 760.0f));
    REQUIRE(widget.cascadeConditions().empty());
}

namespace {

// The width a combo spends on its frame around the preview text: padding on both sides and the
// arrow button.
float comboChromeWidth() {
    return 2.0f * ImGui::GetStyle().FramePadding.x + ImGui::GetFrameHeight();
}

float rectWidth(const float rect[4]) { return rect[2] - rect[0]; }

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget source combo is sized from its labels", "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);

    // The combo is as wide as its widest label, so "Idealized" is not cut at the old fixed 74 px,
    // and the width stays put when the source changes to Library.
    float widest = 0.0f;
    const auto measure = [&] {
        widest = std::max(ImGui::CalcTextSize("Idealized").x, ImGui::CalcTextSize("Library").x);
    };
    drawBudgetFrame(widget, budget, size, measure);
    drawBudgetFrame(widget, budget, size, measure);
    const float idealized_width = rectWidth(widget.lastItemRects().stages[0].source_combo);
    REQUIRE(idealized_width >= widest + comboChromeWidth() - 0.5f);

    budget.stages[0].source = RfBudgetStageSource::Library;
    budget.stages[0].part_number = "ZX60";
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);
    const float library_width = rectWidth(widget.lastItemRects().stages[0].source_combo);
    REQUIRE(std::abs(library_width - idealized_width) < 0.5f);

    // The block keeps the combo inside its own edges.
    const RfBudgetWidget::StageRects &stage = widget.lastItemRects().stages[0];
    REQUIRE(stage.source_combo[2] <= stage.block[2]);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget feed preview elides a long stage name and keeps its port",
                 "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    std::string error;
    REQUIRE(renameRfBudgetStage(budget, 0, "LNA preselector long name", error));
    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);

    // The preview is measured inside the frame, while the font is current. The elided name must
    // fit its combo; the port suffix stays whole.
    float long_preview_width = 0.0f;
    const auto measure = [&] {
        long_preview_width =
            ImGui::CalcTextSize(widget.lastItemRects().stages[1].feed_preview[0].c_str()).x;
    };
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size, measure);
    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE(rects.stages.size() == 3);

    const std::string &elided = rects.stages[1].feed_preview[0];
    REQUIRE(elided.size() > std::string(" out 0").size() + 3);
    REQUIRE(elided.find("...") != std::string::npos);
    REQUIRE(elided.compare(elided.size() - 6, 6, " out 0") == 0);
    REQUIRE(long_preview_width <=
            rectWidth(rects.stages[1].feed_combo[0]) - comboChromeWidth() + 0.5f);

    // A name that fits, and the budget input, are drawn whole.
    REQUIRE(rects.stages[2].feed_preview[0] == "Stage 2 out 0");
    REQUIRE(rects.stages[0].feed_preview[0] == "Budget input");
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget part preview elides a long part number", "[rf_budget][widget]") {
    RfBudget budget = wiredBudget();
    budget.stages[0].source = RfBudgetStageSource::Library;
    budget.stages[0].part_number = "ZX60-33LN-S+ long part number with a long suffix 0000";
    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);

    float shown_width = 0.0f;
    const auto measure = [&] {
        shown_width = ImGui::CalcTextSize(widget.lastItemRects().stages[0].part_preview.c_str()).x;
    };
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size, measure);
    const RfBudgetWidget::StageRects &stage = widget.lastItemRects().stages[0];
    REQUIRE(stage.part_preview.find("...") != std::string::npos);
    REQUIRE(shown_width <= rectWidth(stage.part_combo) - comboChromeWidth() + 0.5f);

    // A short part number is shown whole.
    budget.stages[0].part_number = "ZX60";
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);
    REQUIRE(widget.lastItemRects().stages[0].part_preview == "ZX60");
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget, "RF Budget draws a mixer block with its plane",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "mixer", error));
    budget.stages[0].params = {
        {"lo_freq_Hz", 2.5e9}, {"conv_gain_dB", -6.0},       {"nf_dB", 10.0},
        {"iip3_dBm", 15.0},    {"image_rejection_dB", 20.0}, {"sideband", 1}};
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    budget.stages[1].inputs[0] = RfBudgetFeed{std::string("Stage 1"), 0};
    REQUIRE(addRfBudgetOutput(budget, 1, 0, error));

    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);

    const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
    REQUIRE(rects.stages.size() == 2);
    REQUIRE_FALSE(rectIsEmpty(rects.stages[0].block));
    REQUIRE_FALSE(rectIsEmpty(rects.stages[0].params_button));
    REQUIRE_FALSE(rects.stages[0].feed_unfed[0]);
    REQUIRE_FALSE(rects.stages[1].feed_unfed[0]);
    REQUIRE(rects.stages[0].block[0] < rects.stages[1].block[0]);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget, "RF Budget offers Params for a library mixer",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "mixer", error));
    budget.stages[0].source = RfBudgetStageSource::Library;
    budget.stages[0].part_number = "ZAD-1-1+";
    budget.stages[0].params = {{"image_rejection_dB", 25.0}, {"sideband", 0.0}};
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));

    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);
    const RfBudgetWidget::StageRects &stage = widget.lastItemRects().stages[0];
    REQUIRE_FALSE(rectIsEmpty(stage.part_combo));
    REQUIRE_FALSE(rectIsEmpty(stage.params_button));

    // The Params button opens the stage modal, which offers the mixer settings.
    clickRect(widget, budget, size, widget.lastItemRects().stages[0].params_button);
    bool params_open = false;
    drawBudgetFrame(widget, budget, size, [&] {
        params_open =
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    });
    REQUIRE(params_open);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget cascade draws the mixer plane and image columns",
                 "[rf_budget][widget]") {
    const auto flat = [](const std::vector<double> &values) {
        RfBudgetSeries series;
        series.values = values;
        series.reasons.assign(values.size(), 0);
        return series;
    };

    RfBudgetStageResult mixer;
    mixer.stage = "MIX";
    mixer.is_mixer = true;
    mixer.plane = 0;
    mixer.lo_freq_Hz = 2.5e9;
    mixer.image_rejection_dB = 20.0;
    mixer.sideband = 1;
    mixer.gain_dB = flat({-6.0, -6.0, -6.0});
    mixer.nf_dB = flat({10.0, 10.0, 10.0});
    mixer.input_frequency_Hz = flat({1.0e9, 1.5e9, 2.0e9});
    mixer.image_frequency_Hz = flat({4.0e9, 3.5e9, 3.0e9});
    mixer.image_noise_dB = flat({-17.0, -17.0, -17.0});
    mixer.cumulative_gain_dB = flat({-6.0, -6.0, -6.0});
    mixer.cumulative_nf_dB = flat({10.1, 10.1, 10.1});

    RfBudgetStageResult ifa;
    ifa.stage = "IFA";
    ifa.plane = 1;
    ifa.gain_dB = flat({20.0, 20.0, 20.0});
    ifa.nf_dB = flat({3.0, 3.0, 3.0});
    ifa.input_frequency_Hz = flat({1.5e9, 1.0e9, 0.5e9});
    ifa.cumulative_gain_dB = flat({14.0, 14.0, 14.0});
    ifa.cumulative_nf_dB = flat({10.3, 10.3, 10.3});

    RfBudgetCascade cascade;
    cascade.output = "IF";
    cascade.frequencies_Hz = {1.0e9, 1.5e9, 2.0e9};
    cascade.stages = {mixer, ifa};
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "RF";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    RfBudgetEvaluation evaluation;
    evaluation.modes.push_back(mode);

    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back({"RF", config, 1});
    requirements.next_mode_id = 2;

    RfBudget budget;
    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 760.0f);
    drawBudgetFrame(widget, budget, requirements, evaluation, size);
    drawBudgetFrame(widget, budget, requirements, evaluation, size);
    // The worst-case table is open by default and records its top edge.
    REQUIRE(widget.lastItemRects().band_summary_top_y > 0.0f);
    REQUIRE(widget.lastItemRects().band_summary_bottom_y >
            widget.lastItemRects().band_summary_top_y);
}

namespace {

// A budget with `stage_count` chained amplifier stages and a matching cascade evaluation, so the
// worst-case table carries `stage_count` rows.
void fillLongState(int stage_count, RfBudget &budget, ReceiverRequirementsSet &requirements,
                   RfBudgetEvaluation &evaluation) {
    std::string error;
    for (int index = 0; index < stage_count; ++index)
        REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    for (int index = 1; index < stage_count; ++index)
        budget.stages[index].inputs[0] =
            RfBudgetFeed{std::string("Stage ") + std::to_string(index), 0};
    REQUIRE(addRfBudgetOutput(budget, stage_count - 1, 0, error));

    ReceiverRequirementsConfig config;
    config.band_start_Hz = 30.0e6;
    config.band_stop_Hz = 70.0e6;
    requirements.modes.push_back({"HF receive", config, 1});
    requirements.next_mode_id = 2;

    RfBudgetCascade cascade;
    cascade.output = "OUT1";
    cascade.frequencies_Hz = {30.0e6, 50.0e6, 70.0e6};
    for (int index = 0; index < stage_count; ++index) {
        RfBudgetStageResult stage;
        stage.stage = "Stage " + std::to_string(index + 1);
        stage.gain_dB = finiteSeries({10.0, 10.0, 10.0});
        stage.nf_dB = finiteSeries({3.0, 3.0, 3.0});
        stage.cumulative_gain_dB =
            finiteSeries({10.0 * (index + 1), 10.0 * (index + 1), 10.0 * (index + 1)});
        stage.cumulative_nf_dB = finiteSeries({3.0, 3.1, 3.2});
        stage.level_dBm = finiteSeries({-30.0, -30.0, -30.0});
        stage.p1db_headroom_dB = finiteSeries({20.0, 20.0, 20.0});
        cascade.stages.push_back(stage);
    }
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "HF receive";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    evaluation.modes.push_back(mode);
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget keeps the sweep graphs inside the panel with a many-stage budget",
                 "[rf_budget][widget]") {
    RfBudget budget;
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillLongState(24, budget, requirements, evaluation);
    ImGui::GetIO().DisplaySize = ImVec2(1600.0f, 1600.0f);

    // Draws the steady state of the 24-stage budget in `panel` and checks that the sweep
    // section stays inside the panel's content edge at the default scroll position with at
    // least `min_sweep_height` of visible height. `expect_capped` also checks the worst-case
    // table's scroll: a table the reservation capped keeps its rows reachable through its own
    // vertical scroll instead of being clipped.
    const auto check = [&](const ImVec2 &panel, float min_sweep_height, bool expect_capped) {
        RfBudgetWidget widget;
        for (int frame = 0; frame < 8; ++frame)
            drawBudgetFrame(widget, budget, requirements, evaluation, panel);

        ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
        REQUIRE(window != nullptr);
        const RfBudgetWidget::ItemRects &rects = widget.lastItemRects();
        const ImGuiStyle &style = ImGui::GetStyle();

        // The narrow sweep stacks; the parent scrolls any content below the viewport.
        REQUIRE(rects.sweep_top_y > rects.band_summary_bottom_y);
        REQUIRE(rects.sweep_stacked);
        REQUIRE(rects.sweep_bottom_y - rects.sweep_top_y >= min_sweep_height);

        if (expect_capped) {
            // The stage table is capped by the reservation rather than clipped: its rows stay
            // reachable through the table's own vertical scroll instead of being cut off.
            const float row_height = ImGui::GetTextLineHeight() + 2.0f * style.CellPadding.y;
            const float band_height = rects.band_summary_bottom_y - rects.band_summary_top_y;
            REQUIRE(band_height < row_height * 25.0f); // 24 rows plus its header would be taller
            ImGuiWindow *band_table = nullptr;
            for (ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
                if (candidate->ParentWindow == window && candidate->Name != nullptr &&
                    std::strstr(candidate->Name, "budget_band_summary") != nullptr)
                    band_table = candidate;
            }
            REQUIRE(band_table != nullptr);
            REQUIRE(band_table->ScrollMax.y > 0.0f);

            // Content below the sweep (the per-frequency section) stays reachable through the
            // panel's own scrollbar.
            REQUIRE(window->ScrollMax.y > 0.0f);
        }
    };

    SECTION("default 760 x 800 panel") { check(ImVec2(760.0f, 800.0f), 260.0f, true); }
    // A panel tall enough to stack above the full table: two full-width plots, still inside.
    SECTION("tall 700 x 1400 panel") { check(ImVec2(700.0f, 1400.0f), 260.0f, false); }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget keeps narrow override actions and sweep readable",
                 "[rf_budget][widget]") {
    RfBudget budget;
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillLongState(1, budget, requirements, evaluation);
    ImGui::GetIO().DisplaySize = ImVec2(1600, 1600);
    for (float scale : {1.0f, 1.5f}) {
        ImGui::GetStyle().FontScaleMain = scale;
        for (float width : {420.0f, 540.0f, 760.0f, 1200.0f}) {
            RfBudgetWidget widget;
            for (int frame = 0; frame < 8; ++frame)
                drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
            const auto &rects = widget.lastItemRects();
            INFO("width=" << width << " font scale=" << scale);
            CHECK(rects.override_add[2] <= 20.0f + width - ImGui::GetStyle().WindowPadding.x);
            CHECK(rects.override_add[2] > rects.override_add[0]);
            if (width <= 760.0f)
                CHECK(rects.sweep_stacked);
            if (width == 1200.0f && scale == 1.0f)
                CHECK_FALSE(rects.sweep_stacked);
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget sweep titles and frequency ticks fit narrow plots",
                 "[rf_budget][widget]") {
    RfBudget budget;
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillLongState(1, budget, requirements, evaluation);
    ImGui::GetIO().DisplaySize = ImVec2(1600, 1600);
    for (float scale : {1.0f, 1.5f}) {
        ImGui::GetStyle().FontScaleMain = scale;
        for (float width : {420.0f, 540.0f, 760.0f}) {
            INFO("width=" << width << " font scale=" << scale);
            RfBudgetWidget widget;
            const ImVec2 size(width, 800);
            for (int i = 0; i < 8; ++i)
                drawBudgetFrame(widget, budget, requirements, evaluation, size);
            ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
            REQUIRE(window);
            ImGui::SetScrollY(window, window->Scroll.y + widget.lastItemRects().sweep_top_y -
                                          window->Pos.y - 40.0f);
            for (int i = 0; i < 4; ++i)
                drawBudgetFrame(widget, budget, requirements, evaluation, size);
            const ImGuiID output_id = ImHashStr("OUT1", 0, window->ID);
            for (const char *title :
                 {"Total gain over the band", "Total noise figure over the band"}) {
                INFO(title);
                ImPlotPlot *plot =
                    ImPlot::GetCurrentContext()->Plots.GetByKey(ImHashStr(title, 0, output_id));
                REQUIRE(plot);
                CHECK(ImGui::CalcTextSize(title).x <= plot->FrameRect.GetWidth());
                CHECK(std::strcmp(plot->GetAxisLabel(plot->Axes[ImAxis_X1]), "Frequency (MHz)") ==
                      0);
                const auto &ticks = plot->Axes[ImAxis_X1].Ticker;
                int labels = 0;
                float last_right = -FLT_MAX;
                for (int i = 0; i < ticks.Ticks.Size; ++i) {
                    const auto &tick = ticks.Ticks[i];
                    if (!tick.ShowLabel || tick.TextOffset < 0)
                        continue;
                    const char *label = ticks.TextBuffer.Buf.Data + tick.TextOffset;
                    CHECK(std::strstr(label, "e+") == nullptr);
                    if (tick.PixelPos >= plot->PlotRect.Min.x - 1.0f &&
                        tick.PixelPos <= plot->PlotRect.Max.x + 1.0f) {
                        const float left = tick.PixelPos - tick.LabelSize.x * 0.5f;
                        const float right = tick.PixelPos + tick.LabelSize.x * 0.5f;
                        CHECK(left >= plot->FrameRect.Min.x);
                        CHECK(right <= plot->FrameRect.Max.x);
                        CHECK(left >= last_right);
                        last_right = right;
                    }
                    CHECK(std::strstr(label, "e-") == nullptr);
                    ++labels;
                }
                CHECK(labels > 0);
            }
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget, "RF Budget GHz sweep ticks do not overlap",
                 "[rf_budget][widget]") {
    RfBudget budget;
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillLongState(1, budget, requirements, evaluation);
    ImGui::GetIO().DisplaySize = ImVec2(1600, 1600);
    for (const auto band : {std::pair{2.4e9, 2.5e9}, std::pair{999.9e6, 1000.1e6}}) {
        requirements.modes[0].config->band_start_Hz = band.first;
        requirements.modes[0].config->band_stop_Hz = band.second;
        evaluation.modes[0].cascades[0].frequencies_Hz = {
            band.first, (band.first + band.second) / 2, band.second};
        for (float scale : {1.0f, 20.0f / 13.0f}) {
            ImGui::GetStyle().FontScaleMain = scale;
            for (float width : {420.0f, 540.0f, 760.0f, 1200.0f}) {
                INFO("band=" << band.first << " to " << band.second << " width=" << width
                             << " scale=" << scale);
                ImPlot::DestroyContext();
                ImPlot::CreateContext();
                RfBudgetWidget widget;
                for (int i = 0; i < 8; ++i)
                    drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
                ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
                REQUIRE(window);
                ImGui::SetScrollY(window, window->Scroll.y + widget.lastItemRects().sweep_top_y -
                                              window->Pos.y - 40.0f);
                for (int i = 0; i < 4; ++i)
                    drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
                for (const char *title :
                     {"Total gain over the band", "Total noise figure over the band"}) {
                    INFO(title);
                    ImPlotPlot *plot = nullptr;
                    auto &plots = ImPlot::GetCurrentContext()->Plots;
                    for (int i = 0; i < plots.GetMapSize(); ++i) {
                        ImPlotPlot *candidate = plots.TryGetMapData(i);
                        if (candidate && candidate->TitleOffset >= 0 &&
                            std::strcmp(candidate->GetTitle(), title) == 0)
                            plot = candidate;
                    }
                    REQUIRE(plot);
                    float last_right = -FLT_MAX;
                    int labels = 0;
                    for (const auto &tick : plot->Axes[ImAxis_X1].Ticker.Ticks) {
                        if (!tick.ShowLabel || tick.TextOffset < 0 ||
                            tick.PixelPos < plot->PlotRect.Min.x - 1 ||
                            tick.PixelPos > plot->PlotRect.Max.x + 1)
                            continue;
                        CHECK(tick.PixelPos - tick.LabelSize.x * 0.5f >= last_right);
                        last_right = tick.PixelPos + tick.LabelSize.x * 0.5f;
                        ++labels;
                    }
                    CHECK(labels >= 2);
                }
            }
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget override stage column can be widened", "[rf_budget][widget]") {
    RfBudget budget;
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillLongState(1, budget, requirements, evaluation);
    std::string error;
    REQUIRE(renameRfBudgetStage(budget, 0, "Front-end low-noise amplifier", error));
    setRfBudgetOverride(budget, 1, "Front-end low-noise amplifier", "gain_dB", 20.0);
    ImGui::GetIO().DisplaySize = ImVec2(1600, 1600);
    RfBudgetWidget widget;
    auto frame = [&] {
        drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(1200, 800));
    };
    for (int i = 0; i < 8; ++i)
        frame();
    ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window);
    ImGuiTable *table =
        ImGui::GetCurrentContext()->Tables.GetByKey(ImHashStr("budget_overrides", 0, window->ID));
    REQUIRE(table);
    ImGui::SetScrollY(window, window->Scroll.y + table->OuterRect.Min.y - window->Pos.y - 60.0f);
    for (int i = 0; i < 4; ++i)
        frame();
    const float before = table->Columns[0].WidthGiven;
    ImGui::GetIO().AddMousePosEvent(table->Columns[0].MaxX,
                                    table->OuterRect.Min.y + ImGui::GetTextLineHeight() * 0.5f);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMousePosEvent(table->Columns[0].MaxX + 120.0f,
                                    table->OuterRect.Min.y + ImGui::GetTextLineHeight() * 0.5f);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    frame();
    CHECK(table->Columns[0].WidthGiven > before + 50.0f);
    CHECK(table->Columns[0].WorkMaxX - table->Columns[0].WorkMinX >=
          ImGui::CalcTextSize("Front-end low-noise amplifier").x);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget override value and remove fit at narrow widths",
                 "[rf_budget][widget]") {
    RfBudget budget;
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
    fillLongState(1, budget, requirements, evaluation);
    setRfBudgetOverride(budget, 1, "Stage 1", "gain_dB", 20.0);
    ImGui::GetIO().DisplaySize = ImVec2(1600, 1600);
    for (float scale : {1.0f, 1.5f}) {
        ImGui::GetStyle().FontScaleMain = scale;
        for (float width : {420.0f, 540.0f, 760.0f}) {
            INFO("width=" << width << " font scale=" << scale);
            setRfBudgetOverride(budget, 1, "Stage 1", "gain_dB", 20.0);
            RfBudgetWidget widget;
            for (int i = 0; i < 8; ++i)
                drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
            ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
            REQUIRE(window);
            ImGuiTable *table = ImGui::GetCurrentContext()->Tables.GetByKey(
                ImHashStr("budget_overrides", 0, window->ID));
            REQUIRE(table);
            ImGui::SetScrollY(window,
                              window->Scroll.y + table->OuterRect.Min.y - window->Pos.y - 60.0f);
            for (int i = 0; i < 3; ++i)
                drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
            const auto &value = table->Columns[2];
            const auto &actions = table->Columns[3];
            CHECK(value.WorkMaxX - value.WorkMinX >= ImGui::GetFrameHeight() * 3.5f);
            CHECK(actions.WorkMaxX - actions.WorkMinX >=
                  ImGui::CalcTextSize("Remove").x + 2 * ImGui::GetStyle().FramePadding.x);
            if (actions.WorkMaxX > window->InnerClipRect.Max.x) {
                REQUIRE(table->InnerWindow->ScrollMax.x > 0.0f);
                ImGui::SetScrollX(table->InnerWindow, table->InnerWindow->ScrollMax.x);
                for (int i = 0; i < 3; ++i)
                    drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
                CHECK(table->Columns[3].ClipRect.Max.x >= table->Columns[3].WorkMaxX);
            }
            const auto click = [&](ImVec2 pos) {
                ImGui::GetIO().AddMousePosEvent(pos.x, pos.y);
                drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
                ImGui::GetIO().AddMouseButtonEvent(0, true);
                drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
                ImGui::GetIO().AddMouseButtonEvent(0, false);
                drawBudgetFrame(widget, budget, requirements, evaluation, ImVec2(width, 800));
            };
            const auto &value_rect = widget.lastItemRects().override_value;
            const ImVec2 plus(value_rect[2] - ImGui::GetFrameHeight() * 0.5f,
                              (value_rect[1] + value_rect[3]) * 0.5f);
            click(plus);
            CHECK(budget.modes[0].overrides.at("Stage 1").at("gain_dB") > 20.0);
            click(rectCenter(widget.lastItemRects().override_remove));
            CHECK(budget.modes[0].overrides.empty());
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget draws an ADC stage block with its params editor",
                 "[rf_budget][widget]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "adc", error));
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));
    budget.modes.push_back(RfBudgetModeRecord{1, {}});

    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    REQUIRE(widget.lastItemRects().stages.size() == 1);
    REQUIRE_FALSE(rectIsEmpty(widget.lastItemRects().stages[0].params_button));
    // A second draw (the cascade pass) also draws without the stage reason.
    drawBudgetFrame(widget, budget, size);
    REQUIRE(widget.lastItemRects().stages.size() == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget shows per-point ADC Nyquist zone, alias collision, and fold noise",
                 "[rf_budget][widget][adc]") {
    RfBudget budget;
    budget.point_count = 5;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "adc", error));
    budget.stages[0].params = {{"sample_rate_Hz", 1.0e9},
                               {"decimation", 1.0},
                               {"nco_fs_fraction", 0.0},
                               {"nsd_dBm_per_Hz", -200.0}};
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));
    budget.outputs[0].name = "IF";
    budget.modes.push_back(RfBudgetModeRecord{1, {}});

    ReceiverRequirementsSet requirements;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 0.1e9;
    config.band_stop_Hz = 0.9e9;
    config.measurement_conditions.input_level_dBm = -30.0;
    requirements.modes.push_back({"Aliasing", config, 1});
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);

    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 1200.0f);
    drawBudgetFrame(widget, budget, requirements, evaluation, size);
    ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window != nullptr);
    const ImGuiID id = ImHashStr("IF", 0, window->ID);
    window->StateStorage.SetInt(ImHashStr("At one frequency", 0, id), 1);
    window->StateStorage.SetInt(ImHashStr("Worst case over the band", 0, id), 1);
    for (int frame = 0; frame < 8; ++frame)
        drawBudgetFrame(widget, budget, requirements, evaluation, size);

    ImGui::NewFrame();
    ImGui::Begin("Log capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    widget.draw("RF Budget", nullptr, budget, requirements, library, evaluation);
    const std::string rendered = ImGui::GetCurrentContext()->LogBuffer.c_str();
    ImGui::End();
    ImGui::LogFinish();
    ImGui::Render();
    CHECK(rendered.find("ADC zone") != std::string::npos);
    CHECK(rendered.find("Fold noise (dB)") != std::string::npos);
    CHECK(rendered.find("Stage 1: zone Z1") != std::string::npos);
    CHECK(rendered.find("alias collision") != std::string::npos);
    CHECK(rendered.find("fold noise") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget edits s21_profile points through the Params table",
                 "[rf_budget][widget][s21]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "s21_profile", error));
    budget.stages[0].params = {
        {"points", nlohmann::ordered_json::array({{{"freq_Hz", 1.0e9}, {"gain_dB", 0.0}},
                                                  {{"freq_Hz", 2.0e9}, {"gain_dB", -6.0}}})}};
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));

    RfBudgetWidget widget;
    const ImVec2 size(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);
    REQUIRE_FALSE(rectIsEmpty(widget.lastItemRects().stages[0].params_button));
    clickRect(widget, budget, size, widget.lastItemRects().stages[0].params_button);

    ReceiverRequirementsSet requirements;
    ComponentLibrary library;
    RfBudgetEvaluation evaluation;
    ImGui::NewFrame();
    ImGui::Begin("Log capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    widget.draw("RF Budget", nullptr, budget, requirements, library, evaluation);
    const std::string rendered = ImGui::GetCurrentContext()->LogBuffer.c_str();
    ImGui::End();
    ImGui::LogFinish();
    ImGui::Render();
    CHECK(rendered.find("Point Frequency (Hz)") != std::string::npos);
    CHECK(rendered.find("Point Gain (dB)") != std::string::npos);
    CHECK(rendered.find("Unknown setting 'points'") == std::string::npos);
    CHECK(rendered.find("points[].freq_Hz") == std::string::npos);

    REQUIRE_FALSE(widget.lastItemRects().param_array_add.empty());
    clickRect(widget, budget, size, widget.lastItemRects().param_array_add[0].data());
    REQUIRE(budget.stages[0].params.contains("points"));
    REQUIRE(budget.stages[0].params["points"].is_array());
    REQUIRE(budget.stages[0].params["points"].size() == 3);
    CHECK(budget.stages[0].params["points"][2].contains("freq_Hz"));
    CHECK(budget.stages[0].params["points"][2].contains("gain_dB"));
    CHECK_FALSE(budget.stages[0].params.contains("points[].freq_Hz"));
    CHECK_FALSE(budget.stages[0].params.contains("points[].gain_dB"));
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget edits phase-noise blockers and draws phase-noise columns",
                 "[rf_budget][widget][phase_noise]") {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "mixer", error));
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));
    budget.modes.push_back(RfBudgetModeRecord{1, {}});

    RfBudgetWidget widget;
    int changes = 0;
    widget.onChange = [&changes] { ++changes; };
    const ImVec2 size(900.0f, 760.0f);
    drawBudgetFrame(widget, budget, size);
    drawBudgetFrame(widget, budget, size);
    REQUIRE_FALSE(rectIsEmpty(widget.lastItemRects().add_blocker));
    const ImVec2 blocker_button = rectCenter(widget.lastItemRects().add_blocker);
    ImGui::GetIO().AddMousePosEvent(blocker_button.x, blocker_button.y);
    drawBudgetFrame(widget, budget, size);
    clickRect(widget, budget, size, widget.lastItemRects().add_blocker);
    REQUIRE(budget.blockers.size() == 1);
    CHECK(budget.blockers[0].offset_Hz == 1e6);
    CHECK(budget.blockers[0].level_dBm == -20.0);
    CHECK(changes >= 1);

    const auto flat = [](double value) {
        RfBudgetSeries series;
        series.values = {value, value, value};
        series.reasons = {0, 0, 0};
        return series;
    };
    RfBudgetStageResult mixer;
    mixer.stage = "Stage 1";
    mixer.is_mixer = true;
    mixer.has_phase_noise_profile = true;
    mixer.gain_dB = flat(-6.0);
    mixer.nf_dB = flat(10.0);
    mixer.input_frequency_Hz = flat(1.5e9);
    mixer.image_frequency_Hz = flat(3.5e9);
    mixer.image_noise_dB = flat(-17.0);
    mixer.cumulative_gain_dB = flat(-6.0);
    mixer.cumulative_nf_dB = flat(10.0);
    mixer.phase_noise_snr_dB = flat(37.0);
    mixer.reciprocal_mixing_floor_dBm = flat(-46.0);
    RfBudgetCascade cascade;
    cascade.output = "IF";
    cascade.frequencies_Hz = {1.0e9, 1.5e9, 2.0e9};
    cascade.stages.push_back(mixer);
    RfBudgetModeResult mode;
    mode.mode_id = 1;
    mode.mode_name = "RF";
    mode.status = RfBudgetModeStatus::Budgeted;
    mode.cascades.push_back(cascade);
    RfBudgetEvaluation evaluation;
    evaluation.modes.push_back(mode);
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back({"RF", config, 1});
    requirements.next_mode_id = 2;

    drawBudgetFrame(widget, budget, requirements, evaluation, size);
    drawBudgetFrame(widget, budget, requirements, evaluation, size);
    ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
    REQUIRE(window != nullptr);
    const ImGuiID id = ImHashStr("IF", 0, window->ID);
    window->StateStorage.SetInt(ImHashStr("At one frequency", 0, id), 1);
    window->StateStorage.SetInt(ImHashStr("Worst case over the band", 0, id), 1);
    for (int frame = 0; frame < 8; ++frame)
        drawBudgetFrame(widget, budget, requirements, evaluation, size);

    ImGui::NewFrame();
    ImGui::Begin("Log capture");
    ImGui::LogToBuffer();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    widget.draw("RF Budget", nullptr, budget, requirements, ComponentLibrary{}, evaluation);
    const std::string rendered = ImGui::GetCurrentContext()->LogBuffer.c_str();
    ImGui::End();
    ImGui::LogFinish();
    ImGui::Render();
    CHECK(rendered.find("Phase-noise blockers") != std::string::npos);
    CHECK(rendered.find("PN SNR (dB)") != std::string::npos);
    CHECK(rendered.find("RM floor (dBm)") != std::string::npos);
    CHECK(rendered.find("LO phase noise (analytic floor)") != std::string::npos);
    CHECK(rendered.find("37.00 dB") != std::string::npos);
    CHECK(rendered.find("-46.00 dBm") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_budget_widget,
                 "RF Budget mismatch mode draws a separate 2-port S-parameter cascade",
                 "[rf_budget][widget][mismatch]") {
    WidgetMismatchTempDir dir;
    {
        std::ostringstream out;
        out << "# Hz S RI R 50\n" << std::fixed << std::setprecision(12);
        for (const double frequency : {1.0e9, 2.0e9}) {
            out << frequency << " 0.2 0 0.5 0 0 0 0.1 0\n";
        }
        dir.write("amp.s2p", out.str());
    }
    dir.write("amp.json", R"({
      "schema_version": 2,
      "type": "amplifier",
      "part_number": "MISMATCH-AMP",
      "parameters": {"gain_dB": 20.0, "nf_dB": 1.0},
      "data_files": [{"type": "s_parameters", "path": "amp.s2p"}],
      "noise_parameters": [
        {"frequency_Hz": 1e9, "fmin_dB": 1.0, "gamma_opt_mag": 0.2, "gamma_opt_angle_deg": 0, "rn_ohm": 10},
        {"frequency_Hz": 2e9, "fmin_dB": 1.0, "gamma_opt_mag": 0.2, "gamma_opt_angle_deg": 0, "rn_ohm": 10}
      ]
    })");
    ComponentLibrary library;
    REQUIRE(library.scan(dir.root.string(), DefinitionSource::BuiltIn) ==
            LibraryScanStatus::Loaded);

    RfBudget budget;
    budget.point_count = 3;
    RfBudgetStage stage;
    stage.name = "LNA";
    stage.type = "amplifier";
    stage.source = RfBudgetStageSource::Library;
    stage.part_number = "MISMATCH-AMP";
    stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
    budget.stages.push_back(stage);
    std::string error;
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));
    ensureRfBudgetModeRecord(budget, 1);
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    config.measurement_conditions.input_level_dBm = -30.0;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back({"Band", config, 1});
    requirements.next_mode_id = 2;
    const auto evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const double power_budget_gain =
        evaluation.modes[0].cascades[0].stages.back().cumulative_gain_dB.values.front();

    RfBudgetWidget widget;
    const ImVec2 size(1200.0f, 900.0f);
    const ComponentLibrary *draw_library = &library;
    const RfBudgetEvaluation *draw_evaluation = &evaluation;
    const auto drawFrame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(size, ImGuiCond_Always);
        widget.draw("RF Budget", nullptr, budget, requirements, *draw_library, *draw_evaluation);
        ImGui::Render();
    };
    for (int i = 0; i < 6; ++i)
        drawFrame();
    CHECK_FALSE(rectIsEmpty(widget.lastItemRects().analysis_mode_combo));
    CHECK_FALSE(widget.mismatchAnalysis().available);
    CHECK(widget.lastItemRects().mismatch_point < 0);

    const auto clickWithLibrary = [&](const float rect[4]) {
        const ImVec2 centre = rectCenter(rect);
        ImGui::GetIO().AddMousePosEvent(2.0f, 2.0f);
        drawFrame();
        ImGui::GetIO().AddMousePosEvent(centre.x, centre.y);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        drawFrame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        drawFrame();
    };
    clickWithLibrary(widget.lastItemRects().analysis_mode_combo);
    REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
    ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
    REQUIRE(popup != nullptr);
    const float popup_x = popup->Pos.x + 30.0f;
    const float popup_y = popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                          1.5f * ImGui::GetTextLineHeightWithSpacing();
    const float item_rect[] = {popup_x - 1.0f, popup_y - 1.0f, popup_x + 1.0f, popup_y + 1.0f};
    clickWithLibrary(item_rect);
    for (int i = 0; i < 4; ++i)
        drawFrame();
    REQUIRE(widget.analysisMode() == RfBudgetWidget::AnalysisMode::Mismatch);
    const auto &mismatch = widget.mismatchAnalysis();
    REQUIRE(mismatch.available);
    REQUIRE(mismatch.stages.size() == 1);
    CHECK(mismatch.stages[0].used_two_port_data);
    CHECK(mismatch.stages[0].has_s11);
    CHECK(mismatch.stages[0].has_s22);
    CHECK(mismatch.stages[0].has_noise);
    REQUIRE(mismatch.cascade.points.size() == 3);
    CHECK(mismatch.cascade.points[0].transducer_gain_dB ==
          Approx(20.0 * std::log10(0.5)).margin(1e-3));
    CHECK(mismatch.cascade.points[0].input_vswr == Approx(1.5).margin(1e-3));
    CHECK(std::isfinite(mismatch.cascade.points[0].noise_figure_dB));
    CHECK(widget.lastItemRects().mismatch_point == 0);
    CHECK_FALSE(rectIsEmpty(widget.lastItemRects().mismatch_source_r));
    CHECK_FALSE(rectIsEmpty(widget.lastItemRects().mismatch_source_x));
    // The existing power-budget evaluation is untouched by the separate mismatch analysis.
    CHECK(evaluation.modes[0].cascades[0].stages.back().cumulative_gain_dB.values.front() ==
          power_budget_gain);

    // A rescan that changes only the noise table invalidates the mismatch cache even though
    // the evaluated power-budget gain is unchanged.
    const double initial_gain = mismatch.cascade.points[0].transducer_gain_dB;
    const double initial_nf = mismatch.cascade.points[0].noise_figure_dB;
    dir.write("amp.json", R"({
      "schema_version": 2,
      "type": "amplifier",
      "part_number": "MISMATCH-AMP",
      "parameters": {"gain_dB": 20.0, "nf_dB": 1.0},
      "data_files": [{"type": "s_parameters", "path": "amp.s2p"}],
      "noise_parameters": [
        {"frequency_Hz": 1e9, "fmin_dB": 3.0, "gamma_opt_mag": 0.2, "gamma_opt_angle_deg": 0, "rn_ohm": 10},
        {"frequency_Hz": 2e9, "fmin_dB": 3.0, "gamma_opt_mag": 0.2, "gamma_opt_angle_deg": 0, "rn_ohm": 10}
      ]
    })");
    ComponentLibrary noise_library;
    REQUIRE(noise_library.scan(dir.root.string(), DefinitionSource::BuiltIn) ==
            LibraryScanStatus::Loaded);
    const RfBudgetEvaluation noise_evaluation =
        evaluateRfBudget(budget, requirements, noise_library);
    REQUIRE(noise_evaluation.modes.size() == 1);
    REQUIRE(noise_evaluation.modes[0].cascades.size() == 1);
    CHECK(noise_evaluation.modes[0].cascades[0].stages.back().cumulative_gain_dB.values.front() ==
          Approx(power_budget_gain).margin(1e-12));
    draw_library = &noise_library;
    draw_evaluation = &noise_evaluation;
    drawFrame();
    drawFrame();
    const auto &noise_mismatch = widget.mismatchAnalysis();
    REQUIRE(noise_mismatch.available);
    REQUIRE(noise_mismatch.cascade.points.size() == 3);
    CHECK(noise_mismatch.cascade.points[0].noise_figure_dB == Approx(3.048102).margin(1e-3));
    CHECK(noise_mismatch.cascade.points[0].noise_figure_dB > initial_nf + 1.9);
    CHECK(noise_mismatch.cascade.points[0].transducer_gain_dB == Approx(initial_gain).margin(1e-9));

    // A rescan that changes complex S-parameters (S11) while keeping evaluated gain also
    // invalidates the cache and updates the match readout.
    {
        std::ostringstream out;
        out << "# Hz S RI R 50\n" << std::fixed << std::setprecision(12);
        for (const double frequency : {1.0e9, 2.0e9}) {
            out << frequency << " 0.5 0 0.5 0 0 0 0.1 0\n";
        }
        dir.write("amp.s2p", out.str());
    }
    ComponentLibrary match_library;
    REQUIRE(match_library.scan(dir.root.string(), DefinitionSource::BuiltIn) ==
            LibraryScanStatus::Loaded);
    const RfBudgetEvaluation match_evaluation =
        evaluateRfBudget(budget, requirements, match_library);
    REQUIRE(match_evaluation.modes.size() == 1);
    REQUIRE(match_evaluation.modes[0].cascades.size() == 1);
    CHECK(match_evaluation.modes[0].cascades[0].stages.back().cumulative_gain_dB.values.front() ==
          Approx(power_budget_gain).margin(1e-12));
    draw_library = &match_library;
    draw_evaluation = &match_evaluation;
    drawFrame();
    drawFrame();
    const auto &match_mismatch = widget.mismatchAnalysis();
    REQUIRE(match_mismatch.available);
    REQUIRE(match_mismatch.cascade.points.size() == 3);
    CHECK(match_mismatch.cascade.points[0].input_vswr == Approx(3.0).margin(1e-3));
    CHECK(match_mismatch.cascade.points[0].noise_figure_dB == Approx(3.048102).margin(1e-3));
}
