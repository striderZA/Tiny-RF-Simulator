// End-to-end regressions for per-state S-parameter files (sparam_states) through the real
// RfSimulatorApp::saveComponentForm(): a kept file and a re-coded pick must land on distinct
// files, and a removed state's leftover file must never be overwritten by a new pick. Each
// case saves, reopens the library entry, and checks the file each code answers from once the
// component is placed.
#include "app.h"
#include "circuit_runtime.h"
#include "component_form_model.h"
#include "component_library.h"
#include "digital_step_attenuator_engine.h"
#include "graph_editor_actions.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "s_parameter_data.h"
#include "test_temp_paths.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <complex>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

namespace fs = std::filesystem;

struct ImGuiFixture_component_state_save {
    ImGuiFixture_component_state_save() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_component_state_save() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

fs::path scratchDir(const std::string &name) {
    auto base = fs::temp_directory_path() / (name + "_" + test_temp_paths::processTag());
    fs::remove_all(base);
    fs::create_directories(base);
    return base;
}

// A minimal 2-port Touchstone file whose comment names the picked state, so a file's bytes
// identify which pick it came from.
void writeStateS2p(const fs::path &path, const std::string &tag, double s21) {
    std::ofstream ofs(path, std::ios::binary);
    ofs << "! state " << tag << "\n# GHz S MA R 50\n1.0 0 0 " << s21 << " 0 0 0 0 0\n";
}

std::string readFile(const fs::path &path) {
    std::ifstream ifs(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
}

ComponentDefinition loadSavedDefinition(const fs::path &json) {
    ComponentLibrary lib;
    lib.loadFile(json.string());
    REQUIRE(lib.all().size() == 1);
    return *lib.all().front();
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_component_state_save,
                 "Component state save keeps a kept file and a re-coded pick on distinct files",
                 "[library][digital_step_attenuator][form][regression]") {
    const auto base = scratchDir("component_state_kept");
    const fs::path root = base / "library";
    const fs::path dir = root / "digital_step_attenuator" / "Acme";
    const fs::path json = dir / "ZX76.json";
    const fs::path pick_a = base / "a.s2p";
    const fs::path pick_b = base / "b.s2p";
    writeStateS2p(pick_a, "A", 0.7);
    writeStateS2p(pick_b, "B", 0.4);

    {
        RfSimulatorApp app;
        app.testOpenNewComponentForm("digital_step_attenuator", root.string());
        auto &model = app.testComponentFormModel();
        model.setPartNumber("ZX76");
        model.setManufacturer("Acme");
        model.addSparamState();
        model.setSparamStateCode(0, 6);
        model.setSparamStateSource(0, pick_a.string());
        REQUIRE(app.testSaveComponentForm());
    }

    {
        RfSimulatorApp app;
        app.testOpenEditComponentForm(loadSavedDefinition(json));
        auto &model = app.testComponentFormModel();
        // The kept file now answers code 12; the new pick takes the vacated code 6.
        model.setSparamStateCode(0, 12);
        model.addSparamState();
        model.setSparamStateCode(1, 6);
        model.setSparamStateSource(1, pick_b.string());
        REQUIRE(app.testSaveComponentForm());
    }

    const auto def = loadSavedDefinition(json);
    const auto &states = def.parameters["sparam_states"];
    REQUIRE(states.size() == 2);
    std::string file_for_12;
    std::string file_for_6;
    for (const auto &state : states) {
        if (state["code"] == 12)
            file_for_12 = state["sparam_filepath"];
        if (state["code"] == 6)
            file_for_6 = state["sparam_filepath"];
    }
    REQUIRE(!file_for_12.empty());
    REQUIRE(!file_for_6.empty());
    CHECK(file_for_12 != file_for_6);
    CHECK(readFile(dir / file_for_12) == readFile(pick_a));
    CHECK(readFile(dir / file_for_6) == readFile(pick_b));

    // Placed, the component answers each code from its own file.
    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    ComponentLibrary placed;
    auto *dsa =
        dynamic_cast<DigitalStepAttenuatorEngine *>(placed.instantiate(def, runtime, actions));
    REQUIRE(dsa != nullptr);
    dsa->setCode(12);
    CHECK(readFile(dsa->sparamFilepath()) == readFile(pick_a));
    REQUIRE(dsa->sparamDataPtr() != nullptr);
    CHECK(std::abs(dsa->sparamDataPtr()->interpolate(1e9, 2)) == Catch::Approx(0.7));
    dsa->setCode(6);
    CHECK(readFile(dsa->sparamFilepath()) == readFile(pick_b));
    REQUIRE(dsa->sparamDataPtr() != nullptr);
    CHECK(std::abs(dsa->sparamDataPtr()->interpolate(1e9, 2)) == Catch::Approx(0.4));

    fs::remove_all(base);
}

TEST_CASE_METHOD(ImGuiFixture_component_state_save,
                 "Component state save re-adds a removed code without overwriting its file",
                 "[library][digital_step_attenuator][form][regression]") {
    const auto base = scratchDir("component_state_readd");
    const fs::path root = base / "library";
    const fs::path dir = root / "digital_step_attenuator" / "Acme";
    const fs::path json = dir / "ZX76.json";
    const fs::path pick_a = base / "a.s2p";
    const fs::path pick_c = base / "c.s2p";
    writeStateS2p(pick_a, "A", 0.7);
    writeStateS2p(pick_c, "C", 0.4);

    {
        RfSimulatorApp app;
        app.testOpenNewComponentForm("digital_step_attenuator", root.string());
        auto &model = app.testComponentFormModel();
        model.setPartNumber("ZX76");
        model.setManufacturer("Acme");
        model.addSparamState();
        model.setSparamStateCode(0, 6);
        model.setSparamStateSource(0, pick_a.string());
        REQUIRE(app.testSaveComponentForm());
    }

    {
        RfSimulatorApp app;
        app.testOpenEditComponentForm(loadSavedDefinition(json));
        app.testComponentFormModel().removeSparamState(0);
        REQUIRE(app.testSaveComponentForm());
    }
    // The removed state's file stays beside the entry.
    const std::string orphan_before = readFile(dir / "ZX76_6.s2p");
    REQUIRE(orphan_before == readFile(pick_a));

    {
        RfSimulatorApp app;
        app.testOpenEditComponentForm(loadSavedDefinition(json));
        auto &model = app.testComponentFormModel();
        model.addSparamState();
        model.setSparamStateCode(0, 6);
        model.setSparamStateSource(0, pick_c.string());
        REQUIRE(app.testSaveComponentForm());
    }

    CHECK(readFile(dir / "ZX76_6.s2p") == orphan_before);
    const auto def = loadSavedDefinition(json);
    const auto &states = def.parameters["sparam_states"];
    REQUIRE(states.size() == 1);
    CHECK(states[0]["code"] == 6);
    const std::string file = states[0]["sparam_filepath"];
    CHECK(file != "ZX76_6.s2p");
    CHECK(readFile(dir / file) == readFile(pick_c));

    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    ComponentLibrary placed;
    auto *dsa =
        dynamic_cast<DigitalStepAttenuatorEngine *>(placed.instantiate(def, runtime, actions));
    REQUIRE(dsa != nullptr);
    dsa->setCode(6);
    CHECK(readFile(dsa->sparamFilepath()) == readFile(pick_c));
    REQUIRE(dsa->sparamDataPtr() != nullptr);
    CHECK(std::abs(dsa->sparamDataPtr()->interpolate(1e9, 2)) == Catch::Approx(0.4));

    fs::remove_all(base);
}

TEST_CASE_METHOD(ImGuiFixture_component_state_save,
                 "Component state save re-add leaves a placed original on its file",
                 "[library][digital_step_attenuator][form][regression]") {
    const auto base = scratchDir("component_state_placed_readd");
    const fs::path root = base / "library";
    const fs::path dir = root / "digital_step_attenuator" / "Acme";
    const fs::path json = dir / "ZX76.json";
    const fs::path pick_a = base / "a.s2p";
    const fs::path pick_c = base / "c.s2p";
    writeStateS2p(pick_a, "A", 0.7);
    writeStateS2p(pick_c, "C", 0.4);

    {
        RfSimulatorApp app;
        app.testOpenNewComponentForm("digital_step_attenuator", root.string());
        auto &model = app.testComponentFormModel();
        model.setPartNumber("ZX76");
        model.setManufacturer("Acme");
        model.addSparamState();
        model.setSparamStateCode(0, 6);
        model.setSparamStateSource(0, pick_a.string());
        REQUIRE(app.testSaveComponentForm());
    }

    const auto original_def = loadSavedDefinition(json);
    CircuitRuntime runtime;
    GraphEditorActions actions(runtime);
    ComponentLibrary placed;
    auto *original = dynamic_cast<DigitalStepAttenuatorEngine *>(
        placed.instantiate(original_def, runtime, actions));
    REQUIRE(original != nullptr);
    original->setCode(6);
    REQUIRE(original->sparamDataPtr() != nullptr);
    CHECK(std::abs(original->sparamDataPtr()->interpolate(1e9, 2)) == Catch::Approx(0.7));

    {
        RfSimulatorApp app;
        app.testOpenEditComponentForm(loadSavedDefinition(json));
        auto &model = app.testComponentFormModel();
        model.removeSparamState(0);
        model.addSparamState();
        model.setSparamStateCode(0, 6);
        model.setSparamStateSource(0, pick_c.string());
        REQUIRE(app.testSaveComponentForm());
    }

    // The placed original still answers from its file, which the re-add did not overwrite.
    CHECK(readFile(original->sparamFilepath()) == readFile(pick_a));
    CHECK(std::abs(original->sparamDataPtr()->interpolate(1e9, 2)) == Catch::Approx(0.7));

    const auto def = loadSavedDefinition(json);
    const auto &states = def.parameters["sparam_states"];
    REQUIRE(states.size() == 1);
    const std::string file = states[0]["sparam_filepath"];
    CHECK(file != "ZX76_6.s2p");
    CHECK(readFile(dir / file) == readFile(pick_c));

    auto *fresh =
        dynamic_cast<DigitalStepAttenuatorEngine *>(placed.instantiate(def, runtime, actions));
    REQUIRE(fresh != nullptr);
    fresh->setCode(6);
    REQUIRE(fresh->sparamDataPtr() != nullptr);
    CHECK(std::abs(fresh->sparamDataPtr()->interpolate(1e9, 2)) == Catch::Approx(0.4));

    fs::remove_all(base);
}
