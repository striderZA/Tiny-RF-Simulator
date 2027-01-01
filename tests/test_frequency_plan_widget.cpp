// Headless-frame coverage for the Frequency Planner panel: the default plan renders the
// wanted, image, and half-IF rows, the CSV export carries the table, and the order limit and
// two-conversion switch recompute the analyses.
#include "frequency_plan_widget.h"

#include "imgui.h"
#include "implot.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

struct FrequencyPlanImGuiFixture {
    FrequencyPlanImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~FrequencyPlanImGuiFixture() {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

void drawFrame(FrequencyPlanWidget &widget) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(760.0f, 700.0f), ImGuiCond_Always);
    widget.draw("Frequency Planner");
    ImGui::Render();
}

const frequency_plan::SpurResponse *findKind(const frequency_plan::ConversionAnalysis &analysis,
                                             frequency_plan::ResponseKind kind) {
    for (const auto &response : analysis.responses)
        if (response.kind == kind)
            return &response;
    return nullptr;
}

std::string firstLine(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::string line;
    std::getline(in, line);
    return line;
}

} // namespace

TEST_CASE_METHOD(FrequencyPlanImGuiFixture,
                 "the default plan renders the wanted, image, and half-IF responses",
                 "[frequency_plan]") {
    FrequencyPlanWidget widget;
    drawFrame(widget);

    const auto &analysis = widget.analysis();
    REQUIRE(analysis.valid);
    CHECK(analysis.wanted_rf_Hz == Catch::Approx(2.4e9));
    REQUIRE(findKind(analysis, frequency_plan::ResponseKind::Wanted) != nullptr);
    REQUIRE(findKind(analysis, frequency_plan::ResponseKind::Image) != nullptr);
    REQUIRE(findKind(analysis, frequency_plan::ResponseKind::HalfIf) != nullptr);

    const auto path = test_temp_paths::kProcessTempRoot.root() / "frequency_plan.csv";
    REQUIRE(widget.exportCsv(path.string()));
    CHECK(firstLine(path).rfind("table,kind,order", 0) == 0);
}

TEST_CASE_METHOD(FrequencyPlanImGuiFixture,
                 "the order limit and two-conversion switch recompute on the next frame",
                 "[frequency_plan]") {
    FrequencyPlanWidget widget;
    drawFrame(widget);

    widget.inputs().max_order = 3;
    drawFrame(widget);
    for (const auto &response : widget.analysis().responses)
        CHECK(response.order() <= 3);

    widget.inputs().two_conversions = true;
    widget.inputs().if_bandwidth_Hz = 20e6;
    widget.inputs().lo2_Hz = 300e6;
    widget.inputs().if2_center_Hz = 100e6;
    widget.inputs().if2_bandwidth_Hz = 20e6;
    drawFrame(widget);
    REQUIRE(widget.chainAnalysis().valid);
    CHECK(widget.chainAnalysis().responses.size() > 0);

    const auto path = test_temp_paths::kProcessTempRoot.root() / "frequency_plan_chain.csv";
    REQUIRE(widget.exportCsv(path.string()));
    CHECK(firstLine(path).rfind("table,kind,total_order", 0) == 0);
}

TEST_CASE_METHOD(FrequencyPlanImGuiFixture, "a high-side second conversion reaches the final IF",
                 "[frequency_plan]") {
    FrequencyPlanWidget widget;
    widget.inputs().two_conversions = true;
    widget.inputs().if_bandwidth_Hz = 20e6;
    widget.inputs().lo2_Hz = 500e6;
    widget.inputs().side2 = frequency_plan::ConversionSide::HighSide;
    widget.inputs().if2_center_Hz = 100e6;
    widget.inputs().if2_bandwidth_Hz = 20e6;
    drawFrame(widget);
    REQUIRE(widget.chainAnalysis().valid);
    bool found_wanted = false;
    for (const auto &response : widget.chainAnalysis().responses) {
        if (!response.spurious && std::abs(response.rf_Hz - 2.4e9) <= 1e3) {
            found_wanted = true;
            CHECK(response.final_if_Hz == Catch::Approx(100e6));
        }
    }
    CHECK(found_wanted);
}

TEST_CASE_METHOD(FrequencyPlanImGuiFixture,
                 "an invalid plan shows its reason and exports the header only",
                 "[frequency_plan]") {
    FrequencyPlanWidget widget;
    widget.inputs().rf_start_Hz = 2500e6;
    widget.inputs().rf_stop_Hz = 2400e6;
    drawFrame(widget);
    CHECK_FALSE(widget.analysis().valid);
    CHECK_FALSE(widget.analysis().error.empty());

    const auto path = test_temp_paths::kProcessTempRoot.root() / "frequency_plan_invalid.csv";
    REQUIRE(widget.exportCsv(path.string()));
    CHECK(firstLine(path).rfind("table,kind,order", 0) == 0);
}

TEST_CASE_METHOD(FrequencyPlanImGuiFixture,
                 "candidate search runs in the widget and applies the chosen plan",
                 "[frequency_plan][search]") {
    FrequencyPlanWidget widget;
    int changes = 0;
    widget.onChange = [&]() { ++changes; };
    widget.inputs().rf_start_Hz = 2400e6;
    widget.inputs().rf_stop_Hz = 2500e6;
    widget.inputs().lo_Hz = 1800e6;
    widget.inputs().side = frequency_plan::ConversionSide::LowSide;
    widget.inputs().if_center_Hz = 300e6;
    widget.inputs().if_bandwidth_Hz = 10e6;
    widget.inputs().max_order = 5;
    widget.inputs().search_lo_start_Hz = 1800e6;
    widget.inputs().search_lo_stop_Hz = 2000e6;
    widget.inputs().search_lo_step_Hz = 100e6;
    widget.inputs().search_if_center_start_Hz = 390e6;
    widget.inputs().search_if_center_stop_Hz = 410e6;
    widget.inputs().search_if_center_step_Hz = 10e6;
    widget.inputs().search_max_evaluations = 100;

    REQUIRE(widget.runSearch());
    const auto &result = widget.searchResult();
    REQUIRE(result.valid);
    CHECK_FALSE(result.cancelled);
    CHECK_FALSE(result.truncated);
    CHECK(result.evaluated == 9);
    REQUIRE(result.candidates.size() == 9);
    const auto chosen = result.candidates.front();
    REQUIRE(widget.applySearchCandidate(0));
    CHECK(changes == 1);
    CHECK(widget.inputs().lo_Hz == Catch::Approx(chosen.plan.lo_Hz));
    CHECK(widget.inputs().side == chosen.plan.side);
    CHECK(widget.inputs().if_center_Hz == Catch::Approx(chosen.plan.if_band.center_Hz()));
    drawFrame(widget);
    REQUIRE(widget.analysis().valid);
    CHECK(widget.analysis().has_spurious == (chosen.in_band_spurs > 0));
    CHECK_FALSE(widget.applySearchCandidate(result.candidates.size()));
    CHECK(changes == 1);

    // Changing the sweep inputs drops the previous search result on the next frame.
    widget.inputs().max_order = 3;
    drawFrame(widget);
    CHECK_FALSE(widget.searchResult().valid);
}

TEST_CASE_METHOD(FrequencyPlanImGuiFixture,
                 "the search section renders after a search and reports invalid sweeps",
                 "[frequency_plan][search]") {
    FrequencyPlanWidget widget;
    widget.inputs().search_lo_step_Hz = 0.0;
    CHECK_FALSE(widget.runSearch());
    CHECK_FALSE(widget.searchResult().valid);
    CHECK_FALSE(widget.searchResult().error.empty());
    drawFrame(widget);

    widget.inputs().search_lo_step_Hz = 100e6;
    widget.inputs().search_lo_start_Hz = 1.5e9;
    widget.inputs().search_lo_stop_Hz = 1.9e9;
    widget.inputs().search_if_center_start_Hz = 400e6;
    widget.inputs().search_if_center_stop_Hz = 400e6;
    REQUIRE(widget.runSearch());
    drawFrame(widget);
}
