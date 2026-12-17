// Project-file round trip for the SPDT switch (rf_switch).
//
// The switch is persisted by its registry `project_type` key, so this covers
// what the engine-level serialize/deserialize case in test_rf_switch.cpp
// cannot: the registry lookup, the serializer, and the restoration of a link
// attached to the switch's SECOND output pin (T2). Shares the engine-level
// assertions' intent but exercises the real save/load path.
//
// A standalone executable rather than a case in the main `tests` binary:
// the suite pins the include surface its guard asserts,
// and CI guards that binary's registration floor (see tests/CMakeLists.txt).
#include "app.h"
#include "attenuator_engine.h"
#include "combiner4_engine.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "rf_switch_1to3_engine.h"
#include "rf_switch_1to4_engine.h"
#include "rf_switch_3to1_engine.h"
#include "rf_switch_4to1_engine.h"
#include "rf_switch_engine.h"
#include "signal_generator_engine.h"
#include "splitter4_engine.h"
#include "test_temp_paths.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using Catch::Approx;

struct ImGuiFixture_test_rf_switch_project {
    ImGuiFixture_test_rf_switch_project() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_rf_switch_project() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

TEST_CASE_METHOD(ImGuiFixture_test_rf_switch_project,
                 "Round-trip: SPDT switch params and its T2 link survive save/load",
                 "[project_file][rf_switch]") {
    // Absolute temp path: this standalone executable runs with the source tree
    // as its CTest working directory, so a relative name would write into it.
    const std::string path =
        (std::filesystem::temp_directory_path() /
         ("test_rf_switch_project_" + test_temp_paths::processTag() + ".rfsim"))
            .string();
    const auto data = std::filesystem::path(path).replace_extension(".s3p");
    {
        std::ofstream file(data);
        file << "# MHz S DB R 50\n"
             << "90 -80 0 -80 0 -80 0 -2 0 -80 0 -80 0 -4 0 -80 0 -80 0\n"
             << "110 -80 0 -80 0 -80 0 -2 0 -80 0 -80 0 -4 0 -80 0 -80 0\n";
    }
    {
        RfSimulatorApp app;
        app.newProject();

        auto &gen =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
        auto &sw = static_cast<RFSwitchEngine &>(*app.testCreateComponent("rf_switch_spdt", 10002));
        auto &att = static_cast<AttenuatorEngine &>(*app.testCreateComponent("attenuator", 10003));

        sw.setActiveThrow(1); // T2 active
        sw.setInsertionLoss_dB(1.25);
        sw.setIsolation_dB(55.0);
        sw.setSParamFilepath(data.string());
        REQUIRE(sw.sparamMode());
        sw.setEnableNonlinear(true);
        sw.setP1dB_dBm(-15.0);
        sw.setOIP3_dBm(-10.0);
        gen.addTone(100e6, -20.0);

        REQUIRE(app.testConnectLink(gen.outputPinId(), sw.inputPinId()).has_value());
        REQUIRE(app.testConnectLink(sw.outputPinId(1), att.inputPinId()).has_value());

        REQUIRE(app.saveProject(path));
    }
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(path));

        auto switches = app.testComponents().byType<RFSwitchEngine>();
        REQUIRE(switches.size() == 1);
        auto *sw = switches[0];
        CHECK(sw->activeThrow() == 1);
        CHECK(sw->insertionLoss_dB() == Approx(1.25));
        CHECK(sw->isolation_dB() == Approx(55.0));
        CHECK(sw->numOutputPins() == 2);
        CHECK(sw->enableNonlinear());
        CHECK(sw->sparamMode());
        CHECK(sw->p1db_dBm() == -15.0);
        CHECK(sw->oip3_dBm() == -10.0);

        auto attens = app.testComponents().byType<AttenuatorEngine>();
        REQUIRE(attens.size() == 1);
        auto *att = attens[0];

        app.update_dsp();

        // T2 is output port 1: the restored link must bind that port, not 0.
        REQUIRE(sw->node().inputs[0] != nullptr);
        REQUIRE(att->node().inputs[0] == &sw->node().outputs[1]);

        // T2 uses its measured 4 dB insertion loss, then the cubic compression at -24 dBm.
        REQUIRE(sw->node().outputs[1].tones.size() == 2);
        REQUIRE(att->node().outputs[0].tones.size() == 2);
        CHECK(sw->node().outputs[1].tones[0].power_dBm == Approx(-24.353).margin(0.001));
        CHECK(att->node().outputs[0].tones[0].power_dBm == Approx(-24.353).margin(0.001));
        CHECK(sw->node().outputs[0].tones[0].power_dBm == Approx(-75.0));
    }
    std::remove(path.c_str());
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_switch_project,
                 "Round-trip: SP3T switches preserve active T3 and pin topology",
                 "[project_file][rf_switch]") {
    const std::string path =
        (std::filesystem::temp_directory_path() /
         ("test_sp3t_switch_project_" + test_temp_paths::processTag() + ".rfsim"))
            .string();
    std::remove(path.c_str());
    {
        RfSimulatorApp app;
        app.newProject();
        auto &generator =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 101));
        auto &sp3t_1to3 =
            static_cast<RFSwitch1to3Engine &>(*app.testCreateComponent("rf_switch_sp3t_1to3", 102));
        auto &sp3t_3to1 =
            static_cast<RFSwitch3to1Engine &>(*app.testCreateComponent("rf_switch_sp3t_3to1", 103));
        auto &attenuator =
            static_cast<AttenuatorEngine &>(*app.testCreateComponent("attenuator", 104));
        sp3t_1to3.setActiveThrow(2);
        sp3t_3to1.setActiveThrow(2);
        generator.addTone(100e6, -20.0);
        REQUIRE(app.testConnectLink(generator.outputPinId(), sp3t_1to3.inputPinId()).has_value());
        REQUIRE(app.testConnectLink(sp3t_1to3.outputPinId(2), attenuator.inputPinId()).has_value());
        REQUIRE(app.saveProject(path));
    }
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(path));
        auto out_switches = app.testComponents().byType<RFSwitch1to3Engine>();
        auto in_switches = app.testComponents().byType<RFSwitch3to1Engine>();
        REQUIRE(out_switches.size() == 1);
        REQUIRE(in_switches.size() == 1);
        CHECK(out_switches[0]->activeThrow() == 2);
        CHECK(in_switches[0]->activeThrow() == 2);
        CHECK(out_switches[0]->numOutputPins() == 3);
        CHECK(in_switches[0]->numInputPins() == 3);
        app.update_dsp();
        auto attenuators = app.testComponents().byType<AttenuatorEngine>();
        REQUIRE(attenuators.size() == 1);
        CHECK(attenuators[0]->node().inputs[0] == &out_switches[0]->node().outputs[2]);
        REQUIRE(out_switches[0]->node().outputs[2].tones.size() == 1);
        CHECK(out_switches[0]->node().outputs[2].tones[0].power_dBm == Approx(-20.5));
    }
    std::remove(path.c_str());
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_switch_project,
                 "Round-trip: SP4T switches preserve active T4 and pin topology",
                 "[project_file][rf_switch]") {
    const std::string path =
        (std::filesystem::temp_directory_path() /
         ("test_sp4t_switch_project_" + test_temp_paths::processTag() + ".rfsim"))
            .string();
    std::remove(path.c_str());
    {
        RfSimulatorApp app;
        app.newProject();
        auto &source14 =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 201));
        auto &source41 =
            static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 202));
        auto &switch14 =
            static_cast<RFSwitch1to4Engine &>(*app.testCreateComponent("rf_switch_sp4t_1to4", 203));
        auto &switch41 =
            static_cast<RFSwitch4to1Engine &>(*app.testCreateComponent("rf_switch_sp4t_4to1", 204));
        auto &load14 = static_cast<AttenuatorEngine &>(*app.testCreateComponent("attenuator", 205));
        auto &load41 = static_cast<AttenuatorEngine &>(*app.testCreateComponent("attenuator", 206));
        source14.addTone(100e6, -20.0);
        source41.addTone(200e6, -30.0);
        switch14.setActiveThrow(3);
        switch41.setActiveThrow(3);
        REQUIRE(app.testConnectLink(source14.outputPinId(), switch14.inputPinId()).has_value());
        REQUIRE(app.testConnectLink(switch14.outputPinId(3), load14.inputPinId()).has_value());
        REQUIRE(app.testConnectLink(source41.outputPinId(), switch41.inputPinId(3)).has_value());
        REQUIRE(app.testConnectLink(switch41.outputPinId(), load41.inputPinId()).has_value());
        REQUIRE(app.saveProject(path));
    }
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(path));
        auto out_switches = app.testComponents().byType<RFSwitch1to4Engine>();
        auto in_switches = app.testComponents().byType<RFSwitch4to1Engine>();
        REQUIRE(out_switches.size() == 1);
        REQUIRE(in_switches.size() == 1);
        CHECK(out_switches[0]->activeThrow() == 3);
        CHECK(in_switches[0]->activeThrow() == 3);
        CHECK(out_switches[0]->numOutputPins() == 4);
        CHECK(in_switches[0]->numInputPins() == 4);
        app.update_dsp();
        auto attenuators = app.testComponents().byType<AttenuatorEngine>();
        REQUIRE(attenuators.size() == 2);
        REQUIRE(attenuators[0]->node().inputs[0] != nullptr);
        CHECK(attenuators[0]->node().inputs[0] == &out_switches[0]->node().outputs[3]);
        REQUIRE(attenuators[0]->node().inputs[0]->tones.size() == 1);
        CHECK(attenuators[0]->node().inputs[0]->tones[0].power_dBm == Approx(-20.5));
        REQUIRE(in_switches[0]->node().inputs[3] != nullptr);
        REQUIRE(in_switches[0]->node().outputs[0].tones.size() == 1);
        CHECK(in_switches[0]->node().outputs[0].tones[0].power_dBm == Approx(-30.5));
    }
    std::remove(path.c_str());
}

TEST_CASE_METHOD(ImGuiFixture_test_rf_switch_project,
                 "Round-trip: four-way splitter and combiner retain every branch",
                 "[project_file][splitter4]") {
    const auto path = (std::filesystem::temp_directory_path() /
                       ("test_splitter4_" + test_temp_paths::processTag() + ".rfsim"))
                          .string();
    {
        RfSimulatorApp app;
        app.newProject();
        auto &source = *app.testCreateComponent("generator", 301);
        auto &split = *app.testCreateComponent("splitter_1to4", 302);
        auto &combine = *app.testCreateComponent("combiner_4to1", 303);
        REQUIRE(app.testConnectLink(source.outputPinId(), split.inputPinId()));
        for (int i = 0; i < 4; ++i)
            REQUIRE(app.testConnectLink(split.outputPinId(i), combine.inputPinId(i)));
        REQUIRE(app.saveProject(path));
    }
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(path));
        auto split = app.testComponents().byType<Splitter4Engine>();
        auto combine = app.testComponents().byType<Combiner4Engine>();
        REQUIRE(split.size() == 1);
        REQUIRE(combine.size() == 1);
        app.update_dsp();
        for (int i = 0; i < 4; ++i)
            CHECK(combine[0]->node().inputs[i] == &split[0]->node().outputs[i]);
    }
    std::remove(path.c_str());
    std::error_code ec;
    std::filesystem::remove_all(path + ".parts", ec);
}
