// Headless-frame coverage of the S21 Profile inspector drawer: the table
// editor draws, the per-tone gain readout follows the input, and drawing never
// rewrites an out-of-range stored value (the shared field contract).
#include "circuit_runtime.h"
#include "editor_commands.h"
#include "graph_editor_actions.h"
#include "imgui.h"
#include "inspector_panel.h"
#include "node_graph_engine.h"
#include "s21_profile_engine.h"
#include "spectrum.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <functional>

namespace {

struct ImGuiFixture_test_s21_profile {
    ImGuiFixture_test_s21_profile() {
        ImGui::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_s21_profile() { ImGui::DestroyContext(); }

    void frame(const std::function<void()> &drawn) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(480.0f, 640.0f), ImGuiCond_Always);
        ImGui::Begin("S21 Profile");
        drawn();
        ImGui::End();
        ImGui::Render();
    }
};

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_s21_profile,
                 "the S21 Profile drawer draws a table and shows per-tone gains",
                 "[s21_profile][ui]") {
    CircuitRuntime runtime;
    GraphEditorActions actions{runtime};
    EditorCommands commands{runtime, actions};
    InspectorPanel panel(runtime.graph(), runtime.components(), commands);
    auto &profile = static_cast<S21ProfileEngine &>(
        *runtime.createComponent([](ComponentRegistry &, NodeGraphEngine &g, int id) {
            return static_cast<IComponentEngine *>(new S21ProfileEngine(id, g));
        }));
    profile.setPoints({1e9, 5e9, 10e9}, {-0.02, -0.10, -0.25});

    // An input tone: the readout reports the applied gain at its frequency.
    Spectrum input;
    input.frequencies = {1e9, 2e9, 3e9};
    input.tones = {{2e9, -20.0, 0.0}};
    input.noise_total_W.assign(3, 0.0);
    profile.node().inputs[0] = &input;
    profile.update(0.0);

    for (int frame_index = 0; frame_index < 30; ++frame_index)
        frame([&] { panel.drawS21ProfileProperties(profile); });

    // Drawing reads the table and never rewrites it (the field contract).
    REQUIRE(profile.pointsFreqs_Hz().size() == 3);
    CHECK(profile.pointsGain_dB()[2] == Catch::Approx(-0.25));
    CHECK_FALSE(panel.m_param_edited);
    // Linear magnitude interpolation between the -0.02 and -0.10 dB points.
    CHECK(profile.gainAt_Hz(2e9) == Catch::Approx(-0.0399310).margin(1e-5));
}

TEST_CASE_METHOD(ImGuiFixture_test_s21_profile,
                 "the S21 Profile drawer draws an empty table as pass-through",
                 "[s21_profile][ui]") {
    CircuitRuntime runtime;
    GraphEditorActions actions{runtime};
    EditorCommands commands{runtime, actions};
    InspectorPanel panel(runtime.graph(), runtime.components(), commands);
    auto &profile = static_cast<S21ProfileEngine &>(
        *runtime.createComponent([](ComponentRegistry &, NodeGraphEngine &g, int id) {
            return static_cast<IComponentEngine *>(new S21ProfileEngine(id, g));
        }));

    for (int frame_index = 0; frame_index < 30; ++frame_index)
        frame([&] { panel.drawS21ProfileProperties(profile); });
    CHECK_FALSE(profile.hasTable());
    CHECK_FALSE(panel.m_param_edited);
}
