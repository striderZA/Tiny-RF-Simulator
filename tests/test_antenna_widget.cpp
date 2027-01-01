// UI coverage for the role-specific antenna surfaces.
//
// TX/RX badges follow persisted role state, not graph links. The RX surface
// exposes path loss and received output power; TX retains EIRP and density
// readouts. Both use headless ImGui frames and preserve untouched stored values.
#include "antenna_engine.h"
#include "antenna_widget.h"
#include "circuit_runtime.h"
#include "combiner4_engine.h"
#include "component_registry.h"
#include "editor_commands.h"
#include "file_dialog_service.h"
#include "graph_editor_actions.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "inspector_panel.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "splitter4_engine.h"
#include "splitter_engine.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace {

class RetryDialogBackend : public FileDialogBackend {
  public:
    explicit RetryDialogBackend(std::string path) : path_(std::move(path)) {}
    std::vector<std::string> openFile(const std::string &,
                                      const std::vector<std::string> &) override {
        return {path_};
    }
    std::vector<std::string> saveFile(const std::string &, const std::vector<std::string> &,
                                      const std::string &) override {
        return {};
    }
    std::vector<std::string> selectFolder(const std::string &, const std::string &) override {
        return {};
    }

  private:
    std::string path_;
};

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

void feedReorderedTones(AntennaEngine &antenna) {
    static Spectrum input;
    input = Spectrum{};
    input.frequencies = {100e6, 1e9};
    input.noise_total_W.assign(2, 1e-18);
    input.tones = {{100e6, -10.0, 0.0}, {1e9, -5.0, 0.0}};
    antenna.node().inputs[0] = &input;
    antenna.update(0.0);
}

using Catch::Matchers::ContainsSubstring;

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_antenna_widget,
                 "antenna widget badges follow the serialized role, not wiring", "[antenna][ui]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    AntennaTxWidget tx_widget;
    AntennaRxWidget rx_widget;
    bool edited = false;
    frame([&] { tx_widget.draw(antenna, edited); });
    CHECK(tx_widget.lastDrawn().tx_badge);
    CHECK_FALSE(tx_widget.lastDrawn().rx_badge);

    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    frame([&] { rx_widget.draw(antenna, edited); });
    CHECK_FALSE(rx_widget.lastDrawn().tx_badge);
    CHECK(rx_widget.lastDrawn().rx_badge);
}
TEST_CASE_METHOD(ImGuiFixture_test_antenna_widget,
                 "the widget draws TX and RX readouts on role-specific surfaces", "[antenna][ui]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0);
    AntennaTxWidget tx_widget;
    AntennaRxWidget rx_widget;
    bool edited = false;
    SECTION("TX keeps radiated readout") {
        feedTone(antenna, -10.0);
        frame([&] { tx_widget.draw(antenna, edited); });
        REQUIRE(tx_widget.lastDrawn().readout_lines.size() == 2);
        CHECK_THAT(tx_widget.lastDrawn().readout_lines[0], ContainsSubstring("EIRP: 0.00 dBm"));
        CHECK_THAT(tx_widget.lastDrawn().readout_lines[1], ContainsSubstring("S_boresight"));
    }
    SECTION("RX outputs received circuit-side power without radiated readouts") {
        REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
        REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::FreeSpace));
        REQUIRE(antenna.setDistance_m(1.0));
        feedReorderedTones(antenna);
        frame([&] { rx_widget.draw(antenna, edited); });
        REQUIRE(rx_widget.lastDrawn().readout_lines.size() == 2);
        CHECK_THAT(rx_widget.lastDrawn().readout_lines[0],
                   ContainsSubstring("Path loss: 32.45 dB at 1e+03 MHz"));
        CHECK_THAT(rx_widget.lastDrawn().readout_lines[1],
                   ContainsSubstring("EIRP input: -5.00 dBm"));
        CHECK_THAT(rx_widget.lastDrawn().readout_lines[1],
                   ContainsSubstring("Received at input peak: -27.45 dBm"));
        CHECK_THAT(rx_widget.lastDrawn().readout_lines[1], !ContainsSubstring("S_boresight"));
        CHECK_THAT(rx_widget.lastDrawn().header_line,
                   ContainsSubstring("Noise temp: 0.0 K | G/T: --"));
    }
    SECTION("RX reports noise temperature, polarization mismatch, and G/T") {
        REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
        REQUIRE(antenna.setPolarizationMismatch_dB(3.0));
        REQUIRE(antenna.setNoiseTemperatureK(300.0));
        feedTone(antenna, -10.0);
        frame([&] { rx_widget.draw(antenna, edited); });
        CHECK_THAT(rx_widget.lastDrawn().header_line,
                   ContainsSubstring("Effective gain: 10.0 dB"));
        CHECK_THAT(rx_widget.lastDrawn().header_line,
                   ContainsSubstring("Noise temp: 300.0 K"));
        CHECK_THAT(rx_widget.lastDrawn().header_line,
                   ContainsSubstring("G/T: -17.77 dB/K"));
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

TEST_CASE_METHOD(ImGuiFixture_test_antenna_widget,
                 "four-way inspectors retain Browse and error after a wrong-port file",
                 "[inspector][sparam]") {
    const auto path = std::filesystem::temp_directory_path() / "wrong_port.s3p";
    {
        std::ofstream file(path);
        file << "# Hz S RI R 50\n";
        for (const char *freq : {"1e6", "2e6"}) {
            file << freq;
            for (int i = 0; i < 9; ++i)
                file << " 0 0";
            file << '\n';
        }
    }
    const auto valid_path = std::filesystem::temp_directory_path() / "valid_port.s5p";
    {
        std::ofstream file(valid_path);
        file << "# Hz S RI R 50\n";
        for (const char *freq : {"1e6", "2e6"}) {
            file << freq;
            for (int i = 0; i < 25; ++i)
                file << " 0 0";
            file << '\n';
        }
    }
    CircuitRuntime runtime;
    GraphEditorActions actions{runtime};
    EditorCommands commands{runtime, actions};
    InspectorPanel panel(runtime.graph(), runtime.components(), commands);
    FileDialogService dialogs(std::make_unique<RetryDialogBackend>(valid_path.string()));
    panel.setFileDialogService(&dialogs);
    auto verify = [&](auto &engine, auto draw) {
        engine.setSParamMode(true);
        engine.setSParamFilepath(path.string());
        REQUIRE(engine.sparamLoaded());
        REQUIRE_FALSE(engine.sparamMode());
        engine.setSParamMode(true);
        REQUIRE_FALSE(engine.sparamMode());
        std::string rendered;
        ImVec2 browse;
        frame([&] {
            ImGui::LogToBuffer();
            draw();
            rendered = GImGui->LogBuffer.c_str();
            browse = ImVec2(ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x + 20.0f,
                            GImGui->LastItemData.Rect.Min.y - ImGui::GetStyle().ItemSpacing.y -
                                ImGui::GetFrameHeight() * 0.5f);
            ImGui::LogFinish();
        });
        CHECK_THAT(rendered, ContainsSubstring("Browse"));
        CHECK_THAT(rendered, ContainsSubstring("5-port"));
        auto &io = ImGui::GetIO();
        io.AddMousePosEvent(browse.x, browse.y);
        frame(draw);
        io.AddMouseButtonEvent(0, true);
        frame(draw);
        io.AddMouseButtonEvent(0, false);
        frame(draw);
        REQUIRE(dialogs.busy());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (dialogs.busy() && std::chrono::steady_clock::now() < deadline) {
            dialogs.pump();
            std::this_thread::yield();
        }
        REQUIRE_FALSE(dialogs.busy());
        CHECK(engine.sparamFilepath() == valid_path.string());
        CHECK(engine.sparamMode());
        CHECK(engine.sparamData().numPorts() == 5);
    };
    SECTION("splitter") {
        auto &engine = static_cast<Splitter4Engine &>(*runtime.createComponent(
            [](ComponentRegistry &r, NodeGraphEngine &g, int id) -> IComponentEngine * {
                return &r.add<Splitter4Engine>(id, g);
            }));
        verify(engine, [&] { panel.drawSplitter4Properties(engine, 1); });
    }
    SECTION("combiner") {
        auto &engine = static_cast<Combiner4Engine &>(*runtime.createComponent(
            [](ComponentRegistry &r, NodeGraphEngine &g, int id) -> IComponentEngine * {
                return &r.add<Combiner4Engine>(id, g);
            }));
        verify(engine, [&] { panel.drawCombiner4Properties(engine, 1); });
    }
}
