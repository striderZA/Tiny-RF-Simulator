#define private public
#include "pfb_calculator_widget.h"
#undef private

#include "component_registry.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imnodes.h"
#include "implot.h"
#include "pfb_channelizer_engine.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string_view>
#include <vector>

using Catch::Approx;

struct PfbCalculatorImGuiFixture {
    PfbCalculatorImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1920, 1080);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~PfbCalculatorImGuiFixture() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

TEST_CASE_METHOD(PfbCalculatorImGuiFixture,
                 "PFB calculator auto-target follows selected graph node", "[pfb_calculator]") {
    NodeGraphEngine graph;
    ViewManager views;
    ComponentRegistry components(graph, views);
    auto &first = components.add<PFBChannelizerEngine>(100, graph);
    auto &second = components.add<PFBChannelizerEngine>(101, graph);
    PfbCalculatorWidget calculator(components);

    ImGui::NewFrame();
    ImNodes::BeginNodeEditor();
    ImNodes::BeginNode(first.graphNodeId());
    ImNodes::EndNode();
    ImNodes::BeginNode(second.graphNodeId());
    ImNodes::EndNode();
    ImNodes::EndNodeEditor();
    ImGui::Render();
    ImNodes::SelectNode(second.graphNodeId());
    auto pfbs = components.byType<PFBChannelizerEngine>();
    REQUIRE(calculator.resolveTarget(pfbs) == &second);
    ImNodes::ClearNodeSelection();
    (void)first;
}

TEST_CASE_METHOD(PfbCalculatorImGuiFixture, "PFB calculator explicit target survives PFB removal",
                 "[pfb_calculator]") {
    NodeGraphEngine graph;
    ViewManager views;
    ComponentRegistry components(graph, views);
    auto &first = components.add<PFBChannelizerEngine>(100, graph);
    auto &second = components.add<PFBChannelizerEngine>(101, graph);
    auto &third = components.add<PFBChannelizerEngine>(102, graph);
    PfbCalculatorWidget calculator(components);
    calculator.m_target_node_id = second.graphNodeId();

    auto pfbs = components.byType<PFBChannelizerEngine>();
    REQUIRE(calculator.resolveTarget(pfbs) == &second);

    components.remove(third.graphNodeId());
    pfbs = components.byType<PFBChannelizerEngine>();
    REQUIRE(calculator.resolveTarget(pfbs) == &second);
    (void)first;
}

TEST_CASE_METHOD(PfbCalculatorImGuiFixture, "PFB calculator verdict uses the far-band floor",
                 "[pfb_calculator]") {
    // Regression (issue #290): with K=16, beta=8 the verdict must come from the far floor
    // (-93.3 dB over x in [1.0, 1.5]), not H(1.0) (-109.9 dB). Against a 100 dB target the
    // far floor is 6.7 dB short, which is Within10Db, never Meets.
    NodeGraphEngine graph;
    ViewManager views;
    ComponentRegistry components(graph, views);
    auto &pfb = components.add<PFBChannelizerEngine>(100, graph);
    pfb.setTapsPerBranch(16);
    pfb.setKaiserBeta(8.0);
    PfbCalculatorWidget calculator(components);
    calculator.m_target_db = 100.0f;

    ImGui::NewFrame();
    calculator.draw("Filter Calculator");
    ImGui::Render();
    REQUIRE(calculator.verdict() == RejectionStatus::Within10Db);
}

TEST_CASE_METHOD(PfbCalculatorImGuiFixture,
                 "PFB calculator basis follows the selected PFB sampling ratio",
                 "[pfb_calculator]") {
    NodeGraphEngine graph;
    ViewManager views;
    ComponentRegistry components(graph, views);
    auto &pfb = components.add<PFBChannelizerEngine>(100, graph);
    PfbCalculatorWidget calculator(components);

    ImGui::NewFrame();
    calculator.draw("Filter Calculator");
    ImGui::Render();
    REQUIRE(calculator.basisSamplingRatio() == 1);
    const RejectionStatus critical_verdict = calculator.verdict();

    // The ratio can change in the inspector while the calculator stays open;
    // the panel must follow it without a retarget.
    pfb.setSamplingRatio(2);
    ImGui::NewFrame();
    calculator.draw("Filter Calculator");
    ImGui::Render();
    REQUIRE(calculator.basisSamplingRatio() == 2);
    REQUIRE(calculator.verdict() == critical_verdict);
}

TEST_CASE("PFB calculator rejection basis matches the engine at 2x", "[pfb_calculator]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setChannelCount(32);
    pfb.setTapsPerBranch(8);
    pfb.setKaiserBeta(8.0);
    pfb.setSamplingRatio(2);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + static_cast<double>(i) * 1e6;
    in.noise_total_W.assign(in.frequencies.size(), 1e-20);
    in.fs_Hz = 400e6;
    in.tones.push_back({6.25e6, -30.0, 0.0}); // channel 16 centre
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const double engine_adjacent_db =
        pfb.channels().at(17).tones.at(0).power_dBm - pfb.channels().at(16).tones.at(0).power_dBm;
    const auto metrics = computePfbMetrics(PfbFilterDesign(32, 8, 8.0));
    REQUIRE(metrics.adjacent_rejection_db < -80.0);
    REQUIRE(engine_adjacent_db == Approx(metrics.adjacent_rejection_db).margin(0.01));
}

TEST_CASE_METHOD(PfbCalculatorImGuiFixture, "PFB calculator retains its selected export format",
                 "[pfb_calculator]") {
    NodeGraphEngine graph;
    ViewManager views;
    ComponentRegistry components(graph, views);
    PfbCalculatorWidget calculator(components);

    REQUIRE(calculator.m_export_format == PfbCoefficientFormat::Float64);
    calculator.m_export_format = PfbCoefficientFormat::UInt32;
    ImGui::NewFrame();
    calculator.draw("Filter Calculator");
    ImGui::Render();
    REQUIRE(calculator.m_export_format == PfbCoefficientFormat::UInt32);
}

TEST_CASE_METHOD(PfbCalculatorImGuiFixture,
                 "PFB coefficient export uses current design while a control is active",
                 "[pfb_calculator]") {
    NodeGraphEngine graph;
    ViewManager views;
    ComponentRegistry components(graph, views);
    PfbCalculatorWidget calculator(components);
    bool exported = false;
    int exported_M = 0;
    int exported_K = 0;
    PfbCoefficientFormat exported_format = PfbCoefficientFormat::Float64;
    std::vector<double> exported_taps;
    calculator.onExport = [&](const PfbFilterDesign &design, PfbCoefficientFormat format) {
        exported = true;
        exported_M = design.channelCount();
        exported_K = design.tapsPerBranch();
        exported_format = format;
        exported_taps = design.taps();
    };

    ImGui::NewFrame();
    calculator.draw("Filter Calculator");
    ImGui::Render();
    ImGuiContext *context = ImGui::GetCurrentContext();
    ImGuiWindow *controls = nullptr;
    for (ImGuiWindow *window : context->Windows) {
        if (std::string_view(window->Name).find("##calc_controls") != std::string_view::npos) {
            controls = window;
            break;
        }
    }
    REQUIRE(controls != nullptr);

    calculator.m_M = 64;
    calculator.m_K = 4;
    calculator.m_export_format = PfbCoefficientFormat::UInt32;
    ImGui::NewFrame();
    ImGui::SetActiveID(controls->GetID("Channels M"), controls);
    context->NavActivateId = controls->GetID("Export coefficients");
    context->NavActivateDownId = context->NavActivateId;
    calculator.draw("Filter Calculator");
    ImGui::Render();

    const PfbFilterDesign expected(64, 4, 8.0);
    REQUIRE(exported);
    REQUIRE(exported_format == PfbCoefficientFormat::UInt32);
    REQUIRE(exported_M == 64);
    REQUIRE(exported_K == 4);
    REQUIRE(exported_taps == expected.taps());
}

TEST_CASE_METHOD(PfbCalculatorImGuiFixture,
                 "PFB calculator quantized readout keeps the float baseline and recomputes only "
                 "on design or format change",
                 "[pfb_calculator]") {
    NodeGraphEngine graph;
    ViewManager views;
    ComponentRegistry components(graph, views);
    PfbCalculatorWidget calculator(components);
    calculator.m_export_format = PfbCoefficientFormat::Int16;

    const auto drawFrame = [&calculator]() {
        ImGui::NewFrame();
        calculator.draw("Filter Calculator");
        ImGui::Render();
    };
    drawFrame();

    const PfbFilterDesign base(32, 8, 8.0);
    const auto float_metrics = computePfbMetrics(base);
    REQUIRE(calculator.m_cached_metrics.far_floor_db == float_metrics.far_floor_db);
    REQUIRE(calculator.m_cached_metrics.adjacent_rejection_db ==
            float_metrics.adjacent_rejection_db);
    REQUIRE(calculator.m_cached_metrics.enbw_channels == float_metrics.enbw_channels);
    REQUIRE(calculator.m_quant_refresh_count == 1);

    std::string error;
    const auto taps = quantizePfbCoefficients(base.taps(), PfbCoefficientFormat::Int16, error);
    REQUIRE(error.empty());
    const auto quantized = computePfbMetrics(*base.withTaps(taps));
    REQUIRE(calculator.m_quant_metrics.far_floor_db == quantized.far_floor_db);
    REQUIRE(calculator.m_quant_metrics.adjacent_rejection_db == quantized.adjacent_rejection_db);
    REQUIRE(calculator.m_quant_metrics.enbw_channels == quantized.enbw_channels);

    drawFrame();
    REQUIRE(calculator.m_quant_refresh_count == 1);

    calculator.m_export_format = PfbCoefficientFormat::UInt32;
    drawFrame();
    REQUIRE(calculator.m_quant_refresh_count == 2);

    calculator.m_M = 64;
    drawFrame();
    REQUIRE(calculator.m_quant_refresh_count == 3);
}

TEST_CASE_METHOD(
    PfbCalculatorImGuiFixture,
    "PFB calculator quantized readout leaves channel centres, spacing and taps unchanged",
    "[pfb_calculator]") {
    NodeGraphEngine graph;
    ViewManager views;
    ComponentRegistry components(graph, views);
    auto &pfb = components.add<PFBChannelizerEngine>(100, graph);
    pfb.setChannelCount(32);
    pfb.setTapsPerBranch(8);
    pfb.setKaiserBeta(8.0);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + static_cast<double>(i) * 1e6;
    in.noise_total_W.assign(in.frequencies.size(), 1e-20);
    in.fs_Hz = 400e6;
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    std::vector<double> centres_before;
    for (const auto &channel : pfb.channels())
        centres_before.push_back(channel.center_freq_Hz);
    const std::vector<double> taps_before = pfb.prototype().taps();
    REQUIRE(centres_before.size() == 32);

    PfbCalculatorWidget calculator(components);
    calculator.m_export_format = PfbCoefficientFormat::Int16;
    ImGui::NewFrame();
    calculator.draw("Filter Calculator");
    ImGui::Render();
    REQUIRE(calculator.m_quant_refresh_count == 1);

    std::vector<double> centres_after;
    for (const auto &channel : pfb.channels())
        centres_after.push_back(channel.center_freq_Hz);
    REQUIRE(centres_after == centres_before);
    for (std::size_t k = 1; k < centres_after.size(); ++k)
        REQUIRE(centres_after[k] - centres_after[k - 1] ==
                Catch::Approx(centres_before[1] - centres_before[0]));
    REQUIRE(pfb.prototype().taps() == taps_before);
}
