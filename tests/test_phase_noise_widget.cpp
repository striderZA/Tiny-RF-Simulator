// Headless-frame coverage for the Frequency Planner's phase-noise section: the planner's LO is
// the jitter carrier and its IF bandwidth is the reciprocal-mixing channel bandwidth.
#include "frequency_plan_widget.h"

#include "imgui.h"
#include "implot.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

namespace {

struct PhaseNoiseImGuiFixture {
    PhaseNoiseImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~PhaseNoiseImGuiFixture() {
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

phase_noise::Mask flatMask(double level_dBcPerHz) {
    return phase_noise::Mask{
        {phase_noise::MaskPoint{1.0, level_dBcPerHz}, phase_noise::MaskPoint{2e6, level_dBcPerHz}}};
}

void useFlatAcceptanceInputs(FrequencyPlanWidget &widget) {
    auto &inputs = widget.inputs();
    inputs.phase_noise.mask = flatMask(-100.0);
    inputs.phase_noise.blockers = {{1e6, -20.0}};
    inputs.phase_noise.integration_low_Hz = 1.0;
    inputs.phase_noise.integration_high_Hz = 1000001.0;
    inputs.phase_noise.spot_offset_Hz = 1e6;
    inputs.lo_Hz = 1e9;
    inputs.if_bandwidth_Hz = 1e6;
}

constexpr double kPi = 3.14159265358979323846;

} // namespace

TEST_CASE_METHOD(PhaseNoiseImGuiFixture,
                 "the planner phase-noise section uses the LO and IF bandwidth",
                 "[frequency_plan]") {
    FrequencyPlanWidget widget;
    useFlatAcceptanceInputs(widget);
    drawFrame(widget);

    const auto &result = widget.phaseNoiseResult();
    REQUIRE(result.valid);
    CHECK(result.carrier_Hz == Catch::Approx(1e9));
    CHECK(result.channel_bandwidth_Hz == Catch::Approx(1e6));
    CHECK(result.spot_dBcPerHz == Catch::Approx(-100.0));
    CHECK(result.reciprocal.noise_dBm == Catch::Approx(-60.0));
    CHECK(result.jitter_s == Catch::Approx(std::sqrt(2e-4) / (2.0 * kPi * 1e9)));
}

TEST_CASE_METHOD(PhaseNoiseImGuiFixture,
                 "clearing the blocker list reports no reciprocal contribution",
                 "[frequency_plan]") {
    FrequencyPlanWidget widget;
    useFlatAcceptanceInputs(widget);
    widget.inputs().phase_noise.blockers.clear();
    drawFrame(widget);

    const auto &result = widget.phaseNoiseResult();
    REQUIRE(result.valid);
    CHECK_FALSE(result.reciprocal.has_blockers);
    CHECK(std::isnan(result.reciprocal.noise_dBm));
}

TEST_CASE_METHOD(PhaseNoiseImGuiFixture,
                 "an unusable mask reports its reason and the panel still draws",
                 "[frequency_plan]") {
    FrequencyPlanWidget widget;
    useFlatAcceptanceInputs(widget);
    widget.inputs().phase_noise.mask.points.clear();
    drawFrame(widget);

    const auto &result = widget.phaseNoiseResult();
    CHECK_FALSE(result.valid);
    CHECK_FALSE(result.error.empty());
}

TEST_CASE_METHOD(PhaseNoiseImGuiFixture, "the planner fields drive jitter and reciprocal mixing",
                 "[frequency_plan]") {
    FrequencyPlanWidget widget;
    useFlatAcceptanceInputs(widget);
    drawFrame(widget);
    const double jitter_1ghz = widget.phaseNoiseResult().jitter_s;
    const double mixing_1mhz = widget.phaseNoiseResult().reciprocal.noise_dBm;

    widget.inputs().lo_Hz = 2e9;
    widget.inputs().if_bandwidth_Hz = 2e6;
    drawFrame(widget);
    const auto &result = widget.phaseNoiseResult();
    REQUIRE(result.valid);
    CHECK(result.jitter_s == Catch::Approx(0.5 * jitter_1ghz));
    CHECK(result.reciprocal.noise_dBm == Catch::Approx(mixing_1mhz + 10.0 * std::log10(2.0)));
}
