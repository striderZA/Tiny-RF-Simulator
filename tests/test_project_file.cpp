#include "app.h"
#include "coax_cable_engine.h"
#include "combiner_engine.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "s21_profile_engine.h"
#include "test_temp_paths.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <complex>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <numbers>
#include <string>

using Catch::Approx;

// Unique temp filename per call so parallel test processes don't step on each
// other's files. The counter only orders calls within this process, so the pid
// carries the cross-process uniqueness: `catch_discover_tests` runs each
// TEST_CASE as its own process, and two of them starting at counter 0 would
// otherwise open the same file.
static int s_temp_counter = 0;
static std::string tempPath(const std::string &suffix = "") {
    return "test_roundtrip_" + test_temp_paths::processTag() + "_" +
           std::to_string(s_temp_counter++) + suffix + ".rfsim";
}

// A save writes a container: removing the manifest alone leaves the sidecar
// behind, and Windows recycles pids — a later test process that reuses this
// tag would then hit the ownership gate against the orphaned sidecar and its
// save would be refused. Remove both; without a sidecar this is the old
// behaviour.
static void removeProjectFiles(const std::string &path) {
    std::remove(path.c_str());
    std::error_code ec;
    std::filesystem::remove_all(path + ".parts", ec);
}

struct ImGuiFixture_test_project_file {
    ImGuiFixture_test_project_file() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_project_file() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// ---------------------------------------------------------------------------
// 1 — Save the default app (2 components), reload, verify count
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Round-trip: empty project", "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.saveProject(path);
        REQUIRE(app.isDirty() == false);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.isDirty() == false);
        REQUIRE(app.componentCount() == 2); // default gen + amp
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 2 — Create an actual link between the two default components, save, reload,
//     verify the link survived.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file,
                 "Round-trip: single generator and amplifier with link", "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;

        // The app starts with a SignalGenerator (index 0) and an Amplifier (index 1).
        auto comps = app.testComponents().all();
        REQUIRE(comps.size() == 2);

        int start_pin = comps[0]->outputPinId();
        int end_pin = comps[1]->inputPinId(0);
        const auto link = app.testConnectLink(start_pin, end_pin);
        REQUIRE(link.has_value());
        REQUIRE(*link > 0);
        REQUIRE(app.testGraphEngine().links().size() == 1);

        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 2);
        REQUIRE(app.testGraphEngine().links().size() == 1);
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 3 — newProject clears everything; save + reload stays empty
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Round-trip: zero components after newProject",
                 "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();
        app.saveProject(path);
        REQUIRE(app.componentCount() == 0);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 0);
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 4 — Discard via newProject clears dirty flag
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Discard clears dirty state", "[project_file]") {
    {
        RfSimulatorApp app;
        REQUIRE(app.componentCount() == 2);
        REQUIRE(app.isDirty() == false);

        // Mark dirty — simulates unsaved changes
        app.testMakeDirty();
        REQUIRE(app.isDirty() == true);

        // Discard via newProject (same path as Discard button for New/Open)
        app.newProject();
        REQUIRE(app.isDirty() == false);
        REQUIRE(app.componentCount() == 0);
    }
}

// ---------------------------------------------------------------------------
// 5 — Save a dirty project, reload, verify content
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Discard then save round-trip", "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.testMakeDirty();
        REQUIRE(app.isDirty() == true);

        // Save the dirty project
        app.saveProject(path);
        REQUIRE(app.isDirty() == false);
    }
    {
        // Open it fresh — should have default 2 components (save was from dirty default state)
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.isDirty() == false);
        REQUIRE(app.componentCount() == 2);
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 6 — Loading garbage JSON doesn't crash and leaves a clean default project
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Load invalid JSON does not crash",
                 "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        std::ofstream out(path);
        out << "not valid json {{{";
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 2);
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 6b — Loading valid JSON with the wrong shape must not crash: either it loads
//      as an empty project or it fails gracefully, leaving a usable app.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Load empty object JSON is a valid empty project",
                 "[project_file]") {
    auto path = tempPath("_empty");
    removeProjectFiles(path);
    {
        std::ofstream out(path);
        out << "{}";
    }
    {
        RfSimulatorApp app;
        app.loadProject(path); // must not crash (regression: shape access was unguarded)
        REQUIRE(app.componentCount() == 0); // {} is a valid (empty) project
    }
    removeProjectFiles(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Load wrong-shape JSON fails gracefully, no crash",
                 "[project_file]") {
    SECTION("components is not an array") {
        auto path = tempPath("_comp5");
        removeProjectFiles(path);
        {
            std::ofstream out(path);
            out << R"({"components": 5})";
        }
        {
            RfSimulatorApp app;
            app.loadProject(path); // must not crash; load fails, project cleared
            REQUIRE(app.componentCount() == 0);
        }
        removeProjectFiles(path);
    }
    SECTION("component entry wrong-typed (type is a number)") {
        auto path = tempPath("_typed");
        removeProjectFiles(path);
        {
            std::ofstream out(path);
            out << R"({"components": [{"type": 42}]})";
        }
        {
            RfSimulatorApp app;
            app.loadProject(path);              // must not crash; bad component is skipped
            REQUIRE(app.componentCount() == 0); // skipped, nothing else to load
        }
        removeProjectFiles(path);
    }
    SECTION("window_state wrong-typed") {
        auto path = tempPath("_ws");
        removeProjectFiles(path);
        {
            std::ofstream out(path);
            out << R"({"window_state": 5})";
        }
        {
            RfSimulatorApp app;
            app.loadProject(path); // must not crash; load fails, project cleared
            REQUIRE(app.componentCount() == 0);
        }
        removeProjectFiles(path);
    }
}

// ---------------------------------------------------------------------------
// 7 — Add components with custom parameter values, save, reload, verify that
//     every parameter survived the round-trip.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Round-trip: parameter values survive save/load",
                 "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();

        auto &gen =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
        gen.addTone(200e6, -10.0);
        gen.setFs_Hz(500e6);

        auto &amp = static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 10002));
        amp.setGain_dB(20.0);
        amp.setNF_dB(3.5);

        auto &mixer = static_cast<MixerEngine &>(*app.testCreateComponent("mixer", 10003));
        mixer.setLoFreq_Hz(2.4e9);
        mixer.setConversionGain_dB(8.0);
        mixer.setNF_dB(5.0);

        auto &coax = static_cast<CoaxCableEngine &>(*app.testCreateComponent("coax", 10004));
        coax.setLengthM(2.5);

        REQUIRE(app.componentCount() == 4);
        app.saveProject(path);
        REQUIRE(app.isDirty() == false);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 4);

        // SignalGenerator
        auto gens = app.testComponents().byType<SignalGeneratorEngine>();
        REQUIRE(gens.size() == 1);
        CHECK(gens[0]->toneCount() == 1);
        CHECK(gens[0]->tones()[0].freq_Hz == Approx(200e6));
        CHECK(gens[0]->tones()[0].power_dBm == Approx(-10.0));

        // Amplifier
        auto amps = app.testComponents().byType<AmplifierEngine>();
        REQUIRE(amps.size() == 1);
        CHECK(amps[0]->gain_dB() == Approx(20.0));
        CHECK(amps[0]->nf_dB() == Approx(3.5));

        // Mixer
        auto mixers = app.testComponents().byType<MixerEngine>();
        REQUIRE(mixers.size() == 1);
        CHECK(mixers[0]->loFreq_Hz() == Approx(2.4e9));
        CHECK(mixers[0]->conversionGain_dB() == Approx(8.0));
        CHECK(mixers[0]->nf_dB() == Approx(5.0));

        // Coax cable
        auto coaxs = app.testComponents().byType<CoaxCableEngine>();
        REQUIRE(coaxs.size() == 1);
        CHECK(coaxs[0]->lengthM() == Approx(2.5));
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 8 — Create a group containing components, save, reload, verify the group
//     (name, member count) survived.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Round-trip: groups survive save/load",
                 "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();

        app.testCreateComponent("generator", 10001);
        app.testCreateComponent("amplifier", 10002);
        app.testCreateComponent("mixer", 10003);
        REQUIRE(app.componentCount() == 3);

        // Group the first two components
        auto comps = app.testComponents().all();
        REQUIRE(comps.size() == 3);
        std::vector<int> member_ids = {comps[0]->graphNodeId(), comps[1]->graphNodeId()};
        int gid = app.testCreateGroup("RF Frontend", member_ids);
        REQUIRE(gid >= 0);
        REQUIRE(app.testGraphEngine().numGroups() == 1);

        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 3);
        REQUIRE(app.testGraphEngine().numGroups() == 1);

        const auto &groups = app.testGraphEngine().groups();
        REQUIRE(groups.size() == 1);
        CHECK(groups[0].name == "RF Frontend");
        CHECK(groups[0].member_node_ids.size() == 2);
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 9 — Round-trip Attenuator, Combiner, and Equalizer with modified parameters
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Round-trip: Attenuator, Combiner, Equalizer",
                 "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();

        auto &atten =
            static_cast<AttenuatorEngine &>(*app.testCreateComponent("attenuator", 10001));
        atten.setAttenuation(15.5);

        auto &comb = static_cast<CombinerEngine &>(*app.testCreateComponent("combiner", 10002));
        comb.setManualMode(true);

        auto &eq = static_cast<EqualizerEngine &>(*app.testCreateComponent("equalizer", 10003));
        eq.setRefGain_dB(-3.0);
        eq.setRefFreq_Hz(500e6);
        eq.setSlope_dBPerDecade(6.0);

        REQUIRE(app.componentCount() == 3);
        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 3);

        auto attens = app.testComponents().byType<AttenuatorEngine>();
        REQUIRE(attens.size() == 1);
        CHECK(attens[0]->attenuation() == Approx(15.5));

        auto combs = app.testComponents().byType<CombinerEngine>();
        REQUIRE(combs.size() == 1);
        CHECK(combs[0]->manualMode() == true);

        auto eqs = app.testComponents().byType<EqualizerEngine>();
        REQUIRE(eqs.size() == 1);
        CHECK(eqs[0]->refGain_dB() == Approx(-3.0));
        CHECK(eqs[0]->refFreq_Hz() == Approx(500e6));
        CHECK(eqs[0]->slope_dBPerDecade() == Approx(6.0));
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 9b — Round-trip the S21 gain profile component's point table
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Round-trip: S21 profile points and noise figure",
                 "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();

        auto &profile =
            static_cast<S21ProfileEngine &>(*app.testCreateComponent("s21_profile", 10001));
        profile.setPoints({1e9, 5e9, 10e9}, {-0.02, -0.10, -0.25});
        profile.setNF_dB(4.0);

        REQUIRE(app.componentCount() == 1);
        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 1);

        auto profiles = app.testComponents().byType<S21ProfileEngine>();
        REQUIRE(profiles.size() == 1);
        REQUIRE(profiles[0]->pointsFreqs_Hz().size() == 3);
        CHECK(profiles[0]->pointsFreqs_Hz()[0] == Approx(1e9));
        CHECK(profiles[0]->pointsGain_dB()[2] == Approx(-0.25));
        CHECK(profiles[0]->hasTable());
        CHECK(profiles[0]->nf_dB() == Approx(4.0));
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 10 — Save/load preserves amplifier P1dB
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file, "Project save/load preserves amplifier P1dB",
                 "[project][p1db]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();

        auto &amp = static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 100));
        amp.setGain_dB(20.0);
        amp.setNF_dB(2.5);
        amp.setP1dB_dBm(15.0);
        amp.setEnableNonlinear(true);

        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);

        auto amps = app.testComponents().byType<AmplifierEngine>();
        REQUIRE(amps.size() == 1);
        REQUIRE(amps[0]->p1db_dBm() == Catch::Approx(15.0));
        REQUIRE(amps[0]->gain_dB() == Catch::Approx(20.0));
        REQUIRE(amps[0]->nf_dB() == Catch::Approx(2.5));
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 11 — Component positions survive save/load round-trip
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file,
                 "Round-trip: component positions survive save/load", "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();

        auto &gen =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
        auto &amp = static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 10002));
        REQUIRE(app.componentCount() == 2);

        // Register nodes in the pool first, then set explicit positions
        app.testGraphWidget().syncNodesFromEngine();
        ImNodes::EditorContextSet(app.testGraphWidget().context());
        ImNodes::SetNodeEditorSpacePos(gen.graphNodeId(), ImVec2(150.0f, 250.0f));
        ImNodes::SetNodeEditorSpacePos(amp.graphNodeId(), ImVec2(350.0f, 100.0f));

        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);

        REQUIRE(app.componentCount() == 2);

        auto gens = app.testComponents().byType<SignalGeneratorEngine>();
        REQUIRE(gens.size() == 1);
        auto amps = app.testComponents().byType<AmplifierEngine>();
        REQUIRE(amps.size() == 1);

        // Verify positions survived round-trip
        ImNodes::EditorContextSet(app.testGraphWidget().context());
        ImVec2 gen_pos = ImNodes::GetNodeEditorSpacePos(gens[0]->graphNodeId());
        CHECK(gen_pos.x == Catch::Approx(150.0f));
        CHECK(gen_pos.y == Catch::Approx(250.0f));

        ImVec2 amp_pos = ImNodes::GetNodeEditorSpacePos(amps[0]->graphNodeId());
        CHECK(amp_pos.x == Catch::Approx(350.0f));
        CHECK(amp_pos.y == Catch::Approx(100.0f));
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 11b — Saving under two different pans produces identical bytes
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file,
                 "Round-trip: saving under two different pans produces identical bytes",
                 "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    const auto readBytes = [&path]() {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };

    RfSimulatorApp app;
    app.newProject();
    auto &gen = static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10011));
    auto &amp = static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 10012));
    REQUIRE(app.componentCount() == 2);
    app.testGraphWidget().syncNodesFromEngine();
    ImNodes::EditorContextSet(app.testGraphWidget().context());
    ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
    ImNodes::SetNodeEditorSpacePos(gen.graphNodeId(), ImVec2(150.0f, 250.0f));
    ImNodes::SetNodeEditorSpacePos(amp.graphNodeId(), ImVec2(350.0f, 100.0f));

    // The pan is view state: the same project saved under two pans must be
    // byte-identical, so every serialized value is pan-independent.
    ImNodes::EditorContextResetPanning(ImVec2(40.0f, -25.0f));
    REQUIRE(app.saveProject(path));
    const std::string first = readBytes();

    ImNodes::EditorContextResetPanning(ImVec2(-300.0f, 175.0f));
    REQUIRE(app.saveProject(path));
    const std::string second = readBytes();

    CHECK_FALSE(first.empty());
    CHECK(first == second);
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 11c — Loading under a pan restores grid positions from the file
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file,
                 "Round-trip: loading under a pan restores grid positions from the file",
                 "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();
        auto &gen =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10021));
        auto &amp = static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 10022));
        app.testGraphWidget().syncNodesFromEngine();
        ImNodes::EditorContextSet(app.testGraphWidget().context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        ImNodes::SetNodeEditorSpacePos(gen.graphNodeId(), ImVec2(150.0f, 250.0f));
        ImNodes::SetNodeEditorSpacePos(amp.graphNodeId(), ImVec2(350.0f, 100.0f));
        REQUIRE(app.saveProject(path));
    }
    {
        RfSimulatorApp app;
        ImNodes::EditorContextSet(app.testGraphWidget().context());
        ImNodes::EditorContextResetPanning(ImVec2(120.0f, -40.0f));
        REQUIRE(app.loadProject(path));

        auto gens = app.testComponents().byType<SignalGeneratorEngine>();
        REQUIRE(gens.size() == 1);
        ImNodes::EditorContextSet(app.testGraphWidget().context());
        const ImVec2 grid = ImNodes::GetNodeGridSpacePos(gens[0]->graphNodeId());
        const ImVec2 editor = ImNodes::GetNodeEditorSpacePos(gens[0]->graphNodeId());
        // The file carries grid space: the live pan shifts only the editor view.
        CHECK(grid.x == Catch::Approx(150.0f));
        CHECK(grid.y == Catch::Approx(250.0f));
        CHECK(editor.x == Catch::Approx(270.0f));
        CHECK(editor.y == Catch::Approx(210.0f));
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 12 — Default (unrendered) component positions are (0,0)
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file,
                 "Round-trip: default component positions are (0,0)", "[project_file]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        app.newProject();

        auto &gen =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
        auto &amp = static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 10002));

        // syncNodesFromEngine called by constructor registers default positions.
        // Save without moving nodes — should preserve (0,0).
        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);

        REQUIRE(app.componentCount() == 2);

        auto gens = app.testComponents().byType<SignalGeneratorEngine>();
        REQUIRE(gens.size() == 1);
        auto amps = app.testComponents().byType<AmplifierEngine>();
        REQUIRE(amps.size() == 1);

        // Default unrendered nodes should still be at (0,0)
        ImNodes::EditorContextSet(app.testGraphWidget().context());
        ImVec2 gen_pos = ImNodes::GetNodeEditorSpacePos(gens[0]->graphNodeId());
        CHECK(gen_pos.x == Catch::Approx(0.0f));
        CHECK(gen_pos.y == Catch::Approx(0.0f));

        ImVec2 amp_pos = ImNodes::GetNodeEditorSpacePos(amps[0]->graphNodeId());
        CHECK(amp_pos.x == Catch::Approx(0.0f));
        CHECK(amp_pos.y == Catch::Approx(0.0f));
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// 13 — Issue #56: S-param mode survives save/load for amplifier, ideal filter,
//      equalizer, attenuator, and combiner. Previously deserialize() restored
//      sparam_mode/sparam_filepath but never reloaded the Touchstone file, so
//      a reloaded project silently fell back to ideal/manual mode.
// ---------------------------------------------------------------------------
static std::string sparamFixturePath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/amplifiers/adm-3844psm/ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}
static std::string combinerSparamFixturePath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/splitters/mpd-0226ch/MPD-0226CH_CH_25C_F.s3p";
}

TEST_CASE_METHOD(ImGuiFixture_test_project_file,
                 "Round-trip: S-param mode survives save/load (issue #56)",
                 "[project_file][sparam]") {
    auto path = tempPath();
    removeProjectFiles(path);
    const std::string s2p = sparamFixturePath();
    // S1 containment (2026-08-09): S-param paths in project files resolve
    // against the project file's directory and must stay inside it, so the
    // fixture is staged next to the project file and referenced by its
    // relative name (the project file itself lives in the CWD).
    const std::string local_s2p = path.substr(0, path.find_last_of('.')) + "_fixture.s2p";
    const std::string local_s3p = path.substr(0, path.find_last_of('.')) + "_combiner_fixture.s3p";
    std::filesystem::copy_file(combinerSparamFixturePath(), local_s3p,
                               std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(s2p, local_s2p, std::filesystem::copy_options::overwrite_existing);
    {
        RfSimulatorApp app;
        app.newProject();

        auto &amp = static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 10001));
        amp.setSParamFilepath(local_s2p);
        REQUIRE(amp.sparamLoaded());

        auto &flt = static_cast<IdealFilterEngine &>(*app.testCreateComponent("filter", 10002));
        flt.setSParamFilepath(local_s2p);
        REQUIRE(flt.sparamLoaded());

        auto &eq = static_cast<EqualizerEngine &>(*app.testCreateComponent("equalizer", 10003));
        eq.setSParamFilepath(local_s2p);
        REQUIRE(eq.sparamLoaded());

        auto &atten =
            static_cast<AttenuatorEngine &>(*app.testCreateComponent("attenuator", 10004));
        atten.setSParamFilepath(local_s2p);
        REQUIRE(atten.sparamMode());

        auto &comb = static_cast<CombinerEngine &>(*app.testCreateComponent("combiner", 10005));
        comb.setSParamFilepath(local_s3p);
        REQUIRE(comb.sparamMode());

        REQUIRE(app.componentCount() == 5);
        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 5);

        auto amps = app.testComponents().byType<AmplifierEngine>();
        REQUIRE(amps.size() == 1);
        CHECK(amps[0]->sparamMode() == true);
        CHECK(amps[0]->sparamLoaded() == true);

        // Issue #56 regression: sparamMode()/sparamLoaded() are necessary but
        // not sufficient — the old deserialize() restored the mode flags and
        // filepath without reloading the Touchstone file, so a reloaded
        // amplifier reported sparamMode()==true but applied ideal gain. Drive
        // a tone through the loaded amplifier via the app DSP chain and
        // compare the output against the S21-derived expectation (mirrors
        // tests/test_amplifier_sparam.cpp).
        auto &gen =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 20001));
        gen.addTone(1e9, -20.0);
        gen.update(0.0);

        int gen_pin = gen.outputPinId();
        int amp_pin = amps[0]->inputPinId();
        const auto link_id = app.testConnectLink(gen_pin, amp_pin);
        REQUIRE(link_id.has_value());
        REQUIRE(*link_id > 0);

        app.update_dsp();

        const auto &amp_out = amps[0]->node().outputs[0];
        REQUIRE(amp_out.tones.size() == 1);
        auto S21 = amps[0]->sparamData().interpolate(1e9, 2);
        double expected_gain = 20.0 * std::log10(std::abs(S21));
        REQUIRE(amp_out.tones[0].power_dBm == Approx(-20.0 + expected_gain).margin(0.5));
        double expected_phase = std::arg(S21) * 180.0 / std::numbers::pi;
        REQUIRE(amp_out.tones[0].phase_deg == Approx(expected_phase).margin(1.0));

        auto flts = app.testComponents().byType<IdealFilterEngine>();
        REQUIRE(flts.size() == 1);
        CHECK(flts[0]->sparamMode() == true);
        CHECK(flts[0]->sparamLoaded() == true);

        auto eqs = app.testComponents().byType<EqualizerEngine>();
        REQUIRE(eqs.size() == 1);
        CHECK(eqs[0]->sparamMode() == true);
        CHECK(eqs[0]->sparamLoaded() == true);

        auto attens = app.testComponents().byType<AttenuatorEngine>();
        REQUIRE(attens.size() == 1);
        CHECK(attens[0]->sparamMode() == true);

        auto combs = app.testComponents().byType<CombinerEngine>();
        REQUIRE(combs.size() == 1);
        CHECK(combs[0]->sparamMode() == true);
    }
    removeProjectFiles(path);
    std::filesystem::remove(local_s2p);
    std::filesystem::remove(local_s3p);
}

// ---------------------------------------------------------------------------
// Round-trip: the singleton Network Analyzer instrument state (four sweep
// params + Point A/B as {comp, port, is_output} pairs) survives save/load.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file,
                 "Round-trip: Network Analyzer sweep params and probe points",
                 "[project_file][network_analyzer]") {
    auto path = tempPath();
    removeProjectFiles(path);
    {
        RfSimulatorApp app;
        auto &na = app.testNetworkAnalyzerEngine();
        na.setStartFrequency(2.4e9);
        na.setStopFrequency(2.5e9);
        na.setPoints(51);
        na.setStimulusPower(-15.0);
        na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
        na.setSourceEnrDb(18.5);
        const auto gens = app.testComponents().byType<SignalGeneratorEngine>();
        const auto amps = app.testComponents().byType<AmplifierEngine>();
        REQUIRE(gens.size() == 1);
        REQUIRE(amps.size() == 1);
        na.setPointA(gens[0]->outputPinId());
        na.setPointB(amps[0]->outputPinId());
        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        auto &na = app.testNetworkAnalyzerEngine();
        REQUIRE(na.startFrequency() == Approx(2.4e9));
        REQUIRE(na.stopFrequency() == Approx(2.5e9));
        REQUIRE(na.points() == 51);
        REQUIRE(na.stimulusPower() == Approx(-15.0));
        REQUIRE(na.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
        REQUIRE(na.sourceEnrDb() == Approx(18.5));
        // Points restore to the reloaded components' output pins (the raw pin
        // ids are regenerated on load; the {comp, port} mapping must resolve).
        const auto gens = app.testComponents().byType<SignalGeneratorEngine>();
        const auto amps = app.testComponents().byType<AmplifierEngine>();
        REQUIRE(gens.size() == 1);
        REQUIRE(amps.size() == 1);
        REQUIRE(na.pointAPin() == gens[0]->outputPinId());
        REQUIRE(na.pointBPin() == amps[0]->outputPinId());
    }
    removeProjectFiles(path);
}

// ---------------------------------------------------------------------------
// Regression: loading a second project (with no Network Analyzer points set)
// into an app that already had Point A/B set from a prior project must clear
// them, not leave a stale pin id that could alias an unrelated pin in the
// new project (pin ids are reallocated deterministically from the same base
// counters on every reset()/load()).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_file,
                 "Network Analyzer probe points clear when a project without them loads",
                 "[project_file][network_analyzer]") {
    auto path_with_points = tempPath();
    auto path_without_points = tempPath();
    removeProjectFiles(path_with_points);
    removeProjectFiles(path_without_points);

    {
        RfSimulatorApp app;
        auto &na = app.testNetworkAnalyzerEngine();
        const auto gens = app.testComponents().byType<SignalGeneratorEngine>();
        const auto amps = app.testComponents().byType<AmplifierEngine>();
        REQUIRE(gens.size() == 1);
        REQUIRE(amps.size() == 1);
        na.setPointA(gens[0]->outputPinId());
        na.setPointB(amps[0]->outputPinId());
        app.saveProject(path_with_points);
    }
    {
        // A second project, saved with the Network Analyzer's points left
        // unset (default state).
        RfSimulatorApp app;
        app.saveProject(path_without_points);
    }

    RfSimulatorApp app;
    app.loadProject(path_with_points);
    REQUIRE(app.testNetworkAnalyzerEngine().pointAPin() >= 0);
    REQUIRE(app.testNetworkAnalyzerEngine().pointBPin() >= 0);

    app.loadProject(path_without_points);
    REQUIRE(app.testNetworkAnalyzerEngine().pointAPin() == -1);
    REQUIRE(app.testNetworkAnalyzerEngine().pointBPin() == -1);
    REQUIRE(app.testNetworkAnalyzerEngine().noiseFigureMode() ==
            NetworkAnalyzerEngine::NoiseFigureMode::kT);
    REQUIRE(app.testNetworkAnalyzerEngine().sourceEnrDb() == Approx(15.0));

    removeProjectFiles(path_with_points);
    removeProjectFiles(path_without_points);
}