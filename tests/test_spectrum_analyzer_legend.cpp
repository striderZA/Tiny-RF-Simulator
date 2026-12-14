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

// This synthetic fixture supplies a TX antenna's radiated suffix and readout directly;
// role-specific RX legend/readout formatting is covered by the app integration test.
TEST_CASE_METHOD(ImGuiFixture_spectrum_legend,
                 "TX antenna probe shows the radiated readout line, a non-antenna probe does not",
                 "[spectrum_analyzer][legend][antenna]") {
    ViewManager view;
    SignalNode antenna_node;
    SignalNode plain_node;
    giveGrid(antenna_node);
    giveGrid(plain_node);
    view.registerNode(&antenna_node);
    view.registerNode(&plain_node);

    SpectrumAnalyzerEngine engine;
    SpectrumAnalyzerWidget widget(engine, view);

    widget.setProbes({{10, &antenna_node, 0, "Antenna 1 OUT - radiated (isotropic-equiv.)", 0,
                       "radiated (isotropic-equiv.): P_in -10.00 dBm, EIRP 0.00 dBm, "
                       "S_boresight(100 m) 7.96e-09 W/m²"},
                      {11, &plain_node, 0, "Amp 2 OUT", 1, {}}});
    drawAnalyzerFrame(widget);

    // Test seam: the drawn readout lines after the probe list. The widget renders only the
    // non-empty slots, in probe order; the wording travels inside the app-built string.
    const auto &lines = widget.antennaReadoutLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("[0] radiated (isotropic-equiv.)") != std::string::npos);
    CHECK(lines[0].find("P_in -10.00 dBm") != std::string::npos);
    CHECK(lines[0].find("EIRP 0.00 dBm") != std::string::npos);
    CHECK(lines[0].find("S_boresight(100 m)") != std::string::npos);
    // The legend label keeps the suffix passed by the app.
    const auto &entries = widget.legendEntries();
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].label == "Antenna 1 OUT - radiated (isotropic-equiv.)");
    CHECK(entries[1].label == "Amp 2 OUT");
}

TEST_CASE_METHOD(ImGuiFixture_spectrum_legend,
                 "An unresolved pin does not change the last resolved output plotted",
                 "[spectrum_analyzer][legend]") {
    ViewManager view;
    SignalNode node;
    giveGrid(node);
    giveGrid(node);
    view.registerNode(&node);
    SpectrumAnalyzerEngine engine;
    SpectrumAnalyzerWidget widget(engine, view);

    widget.setProbes({{10, nullptr, 0, {}, 0, {}},
                      {11, &node, 0, "Splitter OUT", 1, {}},
                      {12, &node, 1, "Splitter OUT2", 2, {}}});
    drawAnalyzerFrame(widget);
    REQUIRE(widget.legendEntries().size() == 1);
    // OUT2 is the last resolved probe. Its legacy resolved ordinal is 1, so the
    // legend reads full-list slot 1 until the unresolved slot is removed.
    CHECK(widget.legendEntries()[0].label == "Splitter OUT");
    CHECK(widget.legendEntries()[0].color_slot == 1);

    widget.setProbes(
        {{11, &node, 0, "Splitter OUT", 1, {}}, {12, &node, 1, "Splitter OUT2", 2, {}}});
    drawAnalyzerFrame(widget);
    REQUIRE(widget.legendEntries().size() == 1);
    CHECK(widget.legendEntries()[0].label == "Splitter OUT2");
    CHECK(widget.legendEntries()[0].color_slot == 2);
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
    // indexes active nodes by probe slot names the wrong trace. The colour slots are the node
    // graph's: C was probed first (0), A second (1), B third (2).
    widget.setProbes(
        {{12, &c, 0, "C OUT", 0, {}}, {10, &a, 0, "A OUT", 1, {}}, {11, &b, 0, "B OUT", 2, {}}});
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
    // Each trace uses the node graph's slot for its probe, even though probe order differs from
    // node registration order.
    CHECK(colorOf(before, &c) == 0);
    CHECK(colorOf(before, &a) == 1);
    CHECK(colorOf(before, &b) == 2);

    // Deselect the middle probe (A). B and C keep their own labels and colours; neither
    // label shifts onto the other trace.
    a.view_enabled = false;
    widget.setProbes({{12, &c, 0, "C OUT", 0, {}}, {11, &b, 0, "B OUT", 2, {}}});
    drawAnalyzerFrame(widget);

    const auto &after = widget.legendEntries();
    REQUIRE(after.size() == 2);
    CHECK(labelOf(after, &b) == "B OUT");
    CHECK(labelOf(after, &c) == "C OUT");
    CHECK(colorOf(after, &b) == 2);
    CHECK(colorOf(after, &c) == 0);
}
