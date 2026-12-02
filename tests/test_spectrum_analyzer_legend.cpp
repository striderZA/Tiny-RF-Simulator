// Headless-frame coverage for the Spectrum Analyzer plot legend: a trace's legend label and
// colour follow its probe identity (node and output), not its slot in the probe list. Probing
// several points in an order that differs from node registration, then deselecting a middle
// probe, must leave every remaining label naming its own trace.
#include "common.h"
#include "imgui.h"
#include "implot.h"
#include "spectrum_analyzer_widget.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

namespace {

struct ImGuiFixture_spectrum_legend {
    ImGuiFixture_spectrum_legend() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_spectrum_legend() {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

void giveGrid(SignalNode &node) {
    node.view_enabled = true;
    Spectrum &out = node.outputs.emplace_back();
    out.frequencies = {0.0, 10e6, 20e6};
    out.noise_W.assign(3, 1e-12);
    out.computeTotalNoise();
}

void drawAnalyzerFrame(SpectrumAnalyzerWidget &widget) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(640.0f, 700.0f), ImGuiCond_Always);
    widget.draw("Spectrum Analyzer");
    ImGui::Render();
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_spectrum_legend,
                 "legend labels and colours stay with their probes when a middle probe is "
                 "removed",
                 "[spectrum_analyzer][legend]") {
    ViewManager view;
    SignalNode a;
    SignalNode b;
    SignalNode c;
    giveGrid(a);
    giveGrid(b);
    giveGrid(c);
    view.registerNode(&a);
    view.registerNode(&b);
    view.registerNode(&c);

    SpectrumAnalyzerEngine engine;
    SpectrumAnalyzerWidget widget(engine, view);

    // Probe order C, A, B differs from registration order A, B, C, so any label lookup that
    // indexes active nodes by probe slot names the wrong trace.
    widget.setProbeTargets({{&c, 0}, {&a, 0}, {&b, 0}});
    widget.setProbeLabels({"C OUT", "A OUT", "B OUT"});
    drawAnalyzerFrame(widget);

    const auto labelOf = [](const std::vector<SpectrumAnalyzerWidget::TraceLegendEntry> &entries,
                            SignalNode *node) {
        for (const auto &entry : entries)
            if (entry.node == node)
                return entry.label;
        return std::string();
    };
    const auto colorOf = [](const std::vector<SpectrumAnalyzerWidget::TraceLegendEntry> &entries,
                            SignalNode *node) {
        for (const auto &entry : entries)
            if (entry.node == node)
                return entry.color_slot;
        return -1;
    };

    const auto &before = widget.legendEntries();
    REQUIRE(before.size() == 3);
    CHECK(labelOf(before, &a) == "A OUT");
    CHECK(labelOf(before, &b) == "B OUT");
    CHECK(labelOf(before, &c) == "C OUT");
    const int a_color = colorOf(before, &a);
    const int b_color = colorOf(before, &b);
    const int c_color = colorOf(before, &c);
    CHECK(a_color >= 0);
    CHECK(b_color >= 0);
    CHECK(c_color >= 0);
    CHECK(a_color != b_color);
    CHECK(a_color != c_color);
    CHECK(b_color != c_color);

    // Deselect the middle probe (A). B and C keep their own labels and colours; neither
    // label shifts onto the other trace.
    a.view_enabled = false;
    widget.setProbeTargets({{&c, 0}, {&b, 0}});
    widget.setProbeLabels({"C OUT", "B OUT"});
    drawAnalyzerFrame(widget);

    const auto &after = widget.legendEntries();
    REQUIRE(after.size() == 2);
    CHECK(labelOf(after, &b) == "B OUT");
    CHECK(labelOf(after, &c) == "C OUT");
    CHECK(colorOf(after, &b) == b_color);
    CHECK(colorOf(after, &c) == c_color);
}
