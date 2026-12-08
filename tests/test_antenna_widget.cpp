// UI coverage for the dedicated AntennaWidget (TRS-78).
//
// The InspectorPanel's antenna drawer delegates to the widget, so the panel
// keeps the dispatch registration and the dirty/undo path while the widget owns
// the surface. The tests use real headless ImGui frames (the
// test_issue182_bounded_inputs precedent): the link-level TX/RX badges derive
// from the graph links per frame, the readout row follows the input tone, and
// drawing never rewrites an out-of-range stored value (the field contract).
#include "antenna_engine.h"
#include "antenna_widget.h"
#include "circuit_runtime.h"
#include "editor_commands.h"
#include "graph_editor_actions.h"
#include "imgui.h"
#include "inspector_panel.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "splitter_engine.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <functional>
#include <string>
#include <vector>

namespace {

struct ImGuiFixture_test_antenna_widget {
    ImGuiFixture_test_antenna_widget() {
        ImGui::CreateContext();
        // A bare context has a (-1,-1) DisplaySize sentinel and an imgui.ini
        // path, and with no renderer backend the font atlas must be built
        // explicitly (NewFrame() asserts TexIsBuilt).
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_antenna_widget() { ImGui::DestroyContext(); }

    void frame(const std::function<void()> &drawn) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(480.0f, 640.0f), ImGuiCond_Always);
        ImGui::Begin("Antenna");
        drawn();
        ImGui::End();
        ImGui::Render();
    }
};

// A flat two-bin Spectrum with one tone, fed into the engine's input.
void feedTone(AntennaEngine &antenna, double tone_power_dBm) {
    static Spectrum input;
    input = Spectrum{};
    input.frequencies = {0.0, 1e6};
    input.noise_total_W.assign(2, 1e-18);
    input.tones = {{1e6, tone_power_dBm, 0.0}};
    antenna.node().inputs[0] = &input;
    antenna.update(0.0);
}

using Catch::Matchers::ContainsSubstring;

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_antenna_widget,
                 "TX and RX badges derive from the graph links per frame", "[antenna][ui]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine generator(2, graph);
    AntennaEngine antenna(1, graph);
    SplitterEngine splitter(3, graph);

    SECTION("an unconnected antenna shows no direction badge") {
        const auto links = AntennaWidget::linkState(graph, antenna);
        CHECK_FALSE(links.tx);
        CHECK_FALSE(links.rx);
    }

    SECTION("a link into the input marks TX only") {
        REQUIRE(graph.addLink(generator.outputPinId(), antenna.inputPinId()) >= 0);
        const auto links = AntennaWidget::linkState(graph, antenna);
        CHECK(links.tx);
        CHECK_FALSE(links.rx);
    }

    SECTION("a link out of the output marks RX only") {
        REQUIRE(graph.addLink(antenna.outputPinId(), splitter.inputPinId()) >= 0);
        const auto links = AntennaWidget::linkState(graph, antenna);
        CHECK_FALSE(links.tx);
        CHECK(links.rx);
    }

    SECTION("TX and RX coexist on one node") {
        REQUIRE(graph.addLink(generator.outputPinId(), antenna.inputPinId()) >= 0);
        REQUIRE(graph.addLink(antenna.outputPinId(), splitter.inputPinId()) >= 0);
        const auto links = AntennaWidget::linkState(graph, antenna);
        CHECK(links.tx);
        CHECK(links.rx);
    }

    SECTION("the derivation is keyed on the engine's own node, not another's") {
        AntennaEngine other(4, graph);
        REQUIRE(graph.addLink(generator.outputPinId(), other.inputPinId()) >= 0);
        const auto links = AntennaWidget::linkState(graph, antenna);
        CHECK_FALSE(links.tx);
        CHECK_FALSE(links.rx);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_antenna_widget,
                 "the widget draws the badges, the fields, and the radiated readout",
                 "[antenna][ui]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine generator(2, graph);
    SplitterEngine splitter(3, graph);
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0); // G_eff = 10 dB

    AntennaWidget widget;
    bool edited = false;
    const auto draw_once = [&] {
        widget.draw(antenna, AntennaWidget::linkState(graph, antenna), edited);
    };

    SECTION("unconnected and toneless: no badges, no readout row") {
        frame(draw_once);
        const AntennaWidget::Drawn state = widget.lastDrawn();
        CHECK_FALSE(state.tx_badge);
        CHECK_FALSE(state.rx_badge);
        CHECK(state.readout_lines.empty());
        CHECK_FALSE(edited);
    }

    SECTION("the badges follow the links and the readout follows the input tone") {
        REQUIRE(graph.addLink(generator.outputPinId(), antenna.inputPinId()) >= 0);
        REQUIRE(graph.addLink(antenna.outputPinId(), splitter.inputPinId()) >= 0);
        feedTone(antenna, -10.0);

        frame(draw_once);
        const AntennaWidget::Drawn state = widget.lastDrawn();
        CHECK(state.tx_badge);
        CHECK(state.rx_badge);
        // Two readout lines, as the pre-change inspector drew them: the
        // P_in | EIRP line, then the density line.
        REQUIRE(state.readout_lines.size() == 2);
        // EIRP = -10 dBm + 10 dB effective gain; the density lives in the readout
        // only, never in Spectrum bins. The 0 dBm EIRP at the 100 m reference
        // distance is 7.9577e-09 W/m² = -80.99 dBW/m²: the %g density digits are
        // pinned so a fixed-decimal format regression (which would print 0.000)
        // fails here instead of passing with an unreadable number.
        CHECK_THAT(state.readout_lines[0], ContainsSubstring("P_in: -10.00 dBm"));
        CHECK_THAT(state.readout_lines[0], ContainsSubstring("EIRP: 0.00 dBm"));
        CHECK_THAT(state.readout_lines[1], ContainsSubstring("S_boresight(100.0 m)"));
        CHECK_THAT(state.readout_lines[1], ContainsSubstring("7.96e-09 W/m"));
        CHECK_THAT(state.readout_lines[1], ContainsSubstring("-80.99 dBW/m"));
        CHECK_FALSE(edited);
    }

    SECTION("a new frame replaces the previous draw state") {
        feedTone(antenna, -10.0);
        frame(draw_once);
        REQUIRE(widget.lastDrawn().readout_lines.size() == 2);
        antenna.node().inputs[0] = nullptr;
        antenna.update(0.0);
        frame(draw_once);
        CHECK(widget.lastDrawn().readout_lines.empty());
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_antenna_widget,
                 "the inspector antenna drawer delegates to the dedicated widget",
                 "[antenna][ui]") {
    CircuitRuntime runtime;
    GraphEditorActions actions{runtime};
    EditorCommands commands{runtime, actions};
    InspectorPanel panel(runtime.graph(), runtime.components(), commands);
    auto &antenna = static_cast<AntennaEngine &>(
        *runtime.createComponent([](ComponentRegistry &, NodeGraphEngine &g, int id) {
            return static_cast<IComponentEngine *>(new AntennaEngine(id, g));
        }));
    // A library-authored value outside the drawer's -60..80 dBi range: shown as
    // it is, logged once, and never rewritten by drawing (the field contract).
    antenna.setGain_dBi(100.0);

    for (int frame_index = 0; frame_index < 30; ++frame_index)
        frame([&] { panel.drawAntennaProperties(antenna, 0); });
    CHECK(antenna.gain_dBi() == 100.0);
    CHECK_FALSE(panel.m_param_edited);
}
