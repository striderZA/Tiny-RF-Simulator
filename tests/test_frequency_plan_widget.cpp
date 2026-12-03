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
