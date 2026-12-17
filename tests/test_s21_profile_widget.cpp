// Headless-frame coverage of the S21 Profile inspector drawer: the table
// editor draws, the per-tone gain readout follows the input, and drawing never
// rewrites an out-of-range stored value (the shared field contract).
#include "circuit_runtime.h"
#include "editor_commands.h"
#include "graph_editor_actions.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "inspector_panel.h"
#include "node_graph_engine.h"
#include "s21_profile_engine.h"
#include "spectrum.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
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

    void frame(const std::function<void()> &drawn, const std::function<void()> &second_host = {}) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(480.0f, 640.0f), ImGuiCond_Always);
        ImGui::Begin("S21 Profile");
        drawn();
        ImGui::End();
        if (second_host) {
            ImGui::SetNextWindowPos(ImVec2(540.0f, 20.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(480.0f, 640.0f), ImGuiCond_Always);
            ImGui::Begin("Second S21 Profile host");
            second_host();
            ImGui::End();
        }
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

TEST_CASE_METHOD(ImGuiFixture_test_s21_profile,
                 "the S21 Profile drawer's Add point creates the first table point",
                 "[s21_profile][ui]") {
    CircuitRuntime runtime;
    GraphEditorActions actions{runtime};
    EditorCommands commands{runtime, actions};
    InspectorPanel panel(runtime.graph(), runtime.components(), commands);
    auto &profile = static_cast<S21ProfileEngine &>(
        *runtime.createComponent([](ComponentRegistry &, NodeGraphEngine &g, int id) {
            return static_cast<IComponentEngine *>(new S21ProfileEngine(id, g));
        }));

    // The button renders for an empty table and creates the first point.
    // The drawer draws: title, separator, Measure checkbox, the two disabled
    // captions, then Add point — so the button is the last item of the frame.
    ImVec2 button_min(0, 0), button_max(0, 0);
    frame([&] {
        panel.drawS21ProfileProperties(profile);
        button_min = ImGui::GetItemRectMin();
        button_max = ImGui::GetItemRectMax();
    });
    CHECK_FALSE(profile.hasTable());
    REQUIRE(button_max.x > button_min.x);

    // Click it: real mouse events, parked off-window first (clickStep
    // pattern), press inside the button, release on the next frame.
    const float cx = (button_min.x + button_max.x) * 0.5f;
    const float cy = (button_min.y + button_max.y) * 0.5f;
    auto &io = ImGui::GetIO();
    io.AddMousePosEvent(2.0f, 2.0f);
    frame([&] { panel.drawS21ProfileProperties(profile); });
    io.AddMousePosEvent(cx, cy);
    io.AddMouseButtonEvent(0, true);
    frame([&] { panel.drawS21ProfileProperties(profile); });
    io.AddMouseButtonEvent(0, false);
    frame([&] { panel.drawS21ProfileProperties(profile); });

    REQUIRE(profile.pointsFreqs_Hz().size() == 1);
    CHECK(profile.pointsFreqs_Hz()[0] == Catch::Approx(1e9));
    CHECK(profile.pointsGain_dB()[0] == Catch::Approx(0.0));
    CHECK(profile.hasTable());
}

TEST_CASE_METHOD(ImGuiFixture_test_s21_profile,
                 "holding an S21 frequency step edits only the original point",
                 "[s21_profile][ui]") {
    CircuitRuntime runtime;
    GraphEditorActions actions{runtime};
    EditorCommands commands{runtime, actions};
    InspectorPanel panel(runtime.graph(), runtime.components(), commands);
    auto &profile = static_cast<S21ProfileEngine &>(
        *runtime.createComponent([](ComponentRegistry &, NodeGraphEngine &g, int id) {
            return static_cast<IComponentEngine *>(new S21ProfileEngine(id, g));
        }));
    profile.setPoints({100.5e6, 101e6, 300e6}, {-1.0, -2.0, -3.0});
    auto &io = ImGui::GetIO();
    io.DeltaTime = 1.0f / 60.0f;
    bool edit_second = false;
    SECTION("first host") {}
    SECTION("second host") { edit_second = true; }

    ImGuiID plus = 0;
    float x = 0.0f;
    int edits = 0;
    const auto draw = [&](bool second) {
        if (second == edit_second) {
            ImGui::PushID(0);
            ImGui::PushID("##Freq (MHz)");
            plus = ImGui::GetID("+");
            ImGui::PopID();
            ImGui::PopID();
            x = ImGui::GetCursorScreenPos().x +
                std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) /
                           2) -
                ImGui::GetFrameHeight() / 2;
        }
        panel.m_param_edited = false;
        panel.drawS21ProfileProperties(profile);
        edits += panel.m_param_edited;
    };
    const auto redraw = [&] { frame([&] { draw(false); }, [&] { draw(true); }); };
    redraw();
    // Locate the actual step button by its hover ID, not hard-coded row heights.
    for (int y = 40; y < 220 && GImGui->HoveredId != plus; y += 2) {
        io.AddMousePosEvent(x, static_cast<float>(y));
        redraw();
    }
    REQUIRE(GImGui->HoveredId == plus);
    io.AddMouseButtonEvent(0, true);
    for (int i = 0; i < 120; ++i)
        redraw();
    CHECK(profile.pointsFreqs_Hz() == std::vector<double>{100.5e6, 101e6, 300e6});
    io.AddMouseButtonEvent(0, false);
    redraw();
    redraw();

    const auto &freqs = profile.pointsFreqs_Hz();
    REQUIRE(freqs.size() == 3);
    CHECK(freqs[0] == 101e6);
    CHECK(freqs[1] > 101.5e6);
    CHECK(freqs[2] == 300e6);
    CHECK(profile.pointsGain_dB() == std::vector<double>{-2.0, -1.0, -3.0});
    CHECK(edits == 1);
}
