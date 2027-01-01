#include "circuit_runtime.h"
// Regression test for issue #51: adding an Equalizer from the canvas context
// menu must mark the project dirty.
//
// Root cause: the old onAddEqualizer lambda in RfSimulatorApp's constructor
// (app.cpp) forgot to call markDirty(), unlike every other onAdd* lambda. The
// unified RfSimulatorApp::addComponent() path (data-driven canvas menu built
// from ComponentTypeRegistry::all()) calls markDirty() unconditionally, which
// fixes the bug.
#include "app.h"
#include "component_type_registry.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "inspector_panel.h"
#include "pfb_channelizer_engine.h"
#include "test_temp_paths.h"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <map>
#include <string_view>

struct ImGuiFixture_test_component_dispatch {
    ImGuiFixture_test_component_dispatch() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_component_dispatch() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "Adding an Equalizer marks the project dirty (issue #51)",
                 "[dispatch][regression]") {
    RfSimulatorApp app;
    REQUIRE(app.isDirty() == false);
    bool clicked = false;
    for (const auto &addable : app.testGraphWidget().addableComponents()) {
        if (addable.menu_label == "Add Equalizer") {
            addable.on_add(ImVec2(0, 0));
            clicked = true;
        }
    }
    REQUIRE(clicked);
    REQUIRE(app.isDirty() == true);
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "Every registry label_prefix maps to its kind", "[dispatch]") {
    RfSimulatorApp app;
    for (const auto *d : ComponentTypeRegistry::instance().all()) {
        REQUIRE(app.testGraphWidget().kindForLabel(d->label_prefix + " 1") == d->kind);
    }
    REQUIRE(app.testGraphWidget().kindForLabel("UnknownThing 1") == NodeKind::Unknown);
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "All registry types round-trip through project save/load", "[dispatch]") {
    const auto path = (std::filesystem::temp_directory_path() /
                       ("test_dispatch_all_types_" + test_temp_paths::processTag() + ".rfsim"))
                          .string();
    std::filesystem::remove(path);
    {
        RfSimulatorApp app;
        app.newProject();
        for (const auto &addable : app.testGraphWidget().addableComponents())
            addable.on_add(ImVec2(0, 0));
        REQUIRE(app.componentCount() == 26);
        app.saveProject(path);
    }
    {
        RfSimulatorApp app;
        app.loadProject(path);
        REQUIRE(app.componentCount() == 26);
    }
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "Legacy .rfsim type strings still load (backward compat)", "[dispatch]") {
    const auto path = (std::filesystem::temp_directory_path() /
                       ("test_dispatch_legacy_" + test_temp_paths::processTag() + ".rfsim"))
                          .string();
    std::ofstream out(path);
    out << R"({
      "version": 1,
      "name": "legacy",
      "components": [
        {"type": "SignalGenerator", "params": {"tones": [{"freq_Hz": 100e6, "power_dBm": -20.0, "phase_deg": 0.0}]}},
        {"type": "Amplifier", "params": {"gain_dB": 10.0, "nf_dB": 2.0}},
        {"type": "ADC", "params": {"sample_rate_Hz": 1e9}},
        {"type": "IdealFilter", "params": {"filter_type": 1}},
        {"type": "PFBChannelizer", "params": {}},
        {"type": "CoaxCable", "params": {}}
      ],
      "links": [],
      "groups": []
    })";
    out.close();
    RfSimulatorApp app;
    app.loadProject(path);
    REQUIRE(app.componentCount() == 6);
    REQUIRE(app.testComponents().byType<PFBChannelizerEngine>().size() == 1);
    std::filesystem::remove(path);
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "Every registry descriptor has create and draw_inspector (issue #51)",
                 "[dispatch]") {
    // Constructing the app runs InspectorPanel::registerDrawers(), which is
    // the only place draw_inspector is populated; a forgotten branch would
    // otherwise pass CI silently.
    RfSimulatorApp app;
    CircuitRuntime runtime;
    for (const auto *d : ComponentTypeRegistry::instance().all()) {
        CAPTURE(d->type);
        REQUIRE(bool(d->create));
        REQUIRE(bool(d->draw_inspector));
        IComponentEngine *engine = runtime.createComponent(d->create);
        REQUIRE(engine != nullptr);
        REQUIRE(engine->type_name() == d->type);
    }
}

// Data-driven consistency across the three places a component type is
// declared: ComponentTypeRegistry rows, InspectorPanel drawers, and the
// NodeKind enum. A new type that forgets any one of them fails here loudly
// instead of silently rendering an empty properties panel or an unknown node
// kind. The expected tables are compiled against the enum's current values,
// so dropping a NodeKind or forgetting to register a drawer breaks the build
// or the test.
TEST_CASE("Registry rows, inspector drawers, and NodeKinds stay consistent", "[dispatch]") {
    // Canonical type key -> NodeKind, mirroring ComponentTypeRegistry rows.
    const std::map<std::string_view, NodeKind> expected_kind = {
        {"generator", NodeKind::Generator},
        {"amplifier", NodeKind::Amplifier},
        {"splitter", NodeKind::Splitter},
        {"splitter_1to4", NodeKind::Splitter1to4},
        {"mixer", NodeKind::Mixer},
        {"adc", NodeKind::Adc},
        {"pfb", NodeKind::PFB},
        {"filter", NodeKind::IdealFilter},
        {"coax", NodeKind::CoaxCable},
        {"equalizer", NodeKind::Equalizer},
        {"attenuator", NodeKind::Attenuator},
        {"combiner", NodeKind::Combiner},
        {"combiner_4to1", NodeKind::Combiner4to1},
        {"rf_switch_spdt", NodeKind::RFSwitchSPDT},
        {"rf_switch_spdt_2to1", NodeKind::RFSwitchSPDT2to1},
        {"rf_switch_sp3t_1to3", NodeKind::RFSwitchSP3T1to3},
        {"rf_switch_sp3t_3to1", NodeKind::RFSwitchSP3T3to1},
        {"rf_switch_sp4t_1to4", NodeKind::RFSwitchSP4T1to4},
        {"rf_switch_sp4t_4to1", NodeKind::RFSwitchSP4T4to1},
        {"digital_step_attenuator", NodeKind::DigitalStepAttenuator},
        {"antenna", NodeKind::Antenna},
        {"s21_profile", NodeKind::S21Profile},
        {"circulator", NodeKind::Circulator},
        {"isolator", NodeKind::Isolator},
        {"directional_coupler", NodeKind::DirectionalCoupler},
        {"phase_shifter", NodeKind::PhaseShifter},
    };
    // supports_sparam_file must be true exactly for the engines that
    // implement the Touchstone S-param API (verified against
    // AmplifierEngine, IdealFilterEngine, EqualizerEngine, AttenuatorEngine,
    // CombinerEngine, SplitterEngine).
    const std::map<std::string_view, bool> expected_sparam = {
        {"amplifier", true},
        {"attenuator", true},
        {"combiner", true},
        {"combiner_4to1", true},
        {"equalizer", true},
        {"filter", true},
        {"adc", false},
        {"coax", false},
        {"generator", false},
        {"mixer", false},
        {"pfb", false},
        {"splitter", true},
        {"splitter_1to4", true},
        {"rf_switch_spdt", true},
        {"rf_switch_spdt_2to1", true},
        {"rf_switch_sp3t_1to3", true},
        {"rf_switch_sp3t_3to1", true},
        {"rf_switch_sp4t_1to4", true},
        {"rf_switch_sp4t_4to1", true},
        {"digital_step_attenuator", false},
        {"antenna", false},
        {"s21_profile", false},
        {"circulator", false},
        {"isolator", false},
        {"directional_coupler", false},
        {"phase_shifter", false},
    };

    for (const auto *d : ComponentTypeRegistry::instance().all()) {
        CAPTURE(d->type);
        // (a) Every registered type must have an inspector drawer.
        CHECK(InspectorPanel::hasDrawer(d->type));

        // (b) Every type must map to a real NodeKind matching the canonical
        // table; a table miss means the enum doesn't cover the type yet.
        auto kind_it = expected_kind.find(d->type);
        REQUIRE(kind_it != expected_kind.end());
        CHECK(kind_it->second != NodeKind::Unknown);
        CHECK(d->kind == kind_it->second);

        // (c) The S-param capability flag must match engine reality.
        auto sparam_it = expected_sparam.find(d->type);
        REQUIRE(sparam_it != expected_sparam.end());
        CHECK(d->supports_sparam_file == sparam_it->second);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "kindForLabel resolves the longest matching label prefix", "[dispatch]") {
    // Registered shortest-first on purpose: a first-match scan would return
    // Amplifier for the longer label, so this pins order-independence rather
    // than the current registration order of the real registry.
    NodeGraphEngine engine;
    NodeGraphWidget widget(static_cast<const NodeGraphEngine &>(engine), {});
    widget.registerNodeKind("Amp", NodeKind::Amplifier);
    widget.registerNodeKind("Amplifier", NodeKind::Splitter);

    REQUIRE(widget.kindForLabel("Amplifier 3") == NodeKind::Splitter);
    REQUIRE(widget.kindForLabel("Amp 3") == NodeKind::Amplifier);
    REQUIRE(widget.kindForLabel("Unrelated 3") == NodeKind::Unknown);

    // The same overlapping pair registered longest-first must give identical
    // answers: a last-match scan would otherwise return Amplifier here.
    NodeGraphWidget reversed(static_cast<const NodeGraphEngine &>(engine), {});
    reversed.registerNodeKind("Amplifier", NodeKind::Splitter);
    reversed.registerNodeKind("Amp", NodeKind::Amplifier);

    REQUIRE(reversed.kindForLabel("Amplifier 3") == NodeKind::Splitter);
    REQUIRE(reversed.kindForLabel("Amp 3") == NodeKind::Amplifier);
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "kindForLabel separates the 1:2 and 2:1 SPDT prefixes", "[dispatch]") {
    NodeGraphEngine engine;
    NodeGraphWidget widget(static_cast<const NodeGraphEngine &>(engine), {});
    widget.registerNodeKind("SPDT Switch", NodeKind::RFSwitchSPDT);
    widget.registerNodeKind("SPDT Switch (2:1)", NodeKind::RFSwitchSPDT2to1);

    REQUIRE(widget.kindForLabel("SPDT Switch (2:1) 7") == NodeKind::RFSwitchSPDT2to1);
    REQUIRE(widget.kindForLabel("SPDT Switch 7") == NodeKind::RFSwitchSPDT);
}

TEST_CASE("SPDT 2:1 switch has its own theme colour", "[dispatch]") {
    REQUIRE(themeColor(NodeKind::RFSwitchSPDT2to1) != themeColor(NodeKind::Unknown));
}
TEST_CASE("SP3T switch kinds share the switch theme colour", "[dispatch]") {
    CHECK(themeColor(NodeKind::RFSwitchSP3T1to3) == themeColor(NodeKind::RFSwitchSPDT));
    CHECK(themeColor(NodeKind::RFSwitchSP3T3to1) == themeColor(NodeKind::RFSwitchSPDT));
    CHECK(themeColor(NodeKind::RFSwitchSP4T1to4) == themeColor(NodeKind::RFSwitchSPDT));
    CHECK(themeColor(NodeKind::RFSwitchSP4T4to1) == themeColor(NodeKind::RFSwitchSPDT));
}

TEST_CASE("Digital step attenuator has its own theme colour", "[dispatch]") {
    REQUIRE(themeColor(NodeKind::DigitalStepAttenuator) != themeColor(NodeKind::Unknown));
    REQUIRE(themeColor(NodeKind::DigitalStepAttenuator) != themeColor(NodeKind::Attenuator));
}

TEST_CASE("S21 Profile has its own theme colour", "[dispatch]") {
    REQUIRE(themeColor(NodeKind::S21Profile) != themeColor(NodeKind::Unknown));
    REQUIRE(themeColor(NodeKind::S21Profile) != themeColor(NodeKind::Equalizer));
}

TEST_CASE("Circulator and isolator share a theme colour, coupler and shifter have their own",
          "[dispatch]") {
    CHECK(themeColor(NodeKind::Isolator) == themeColor(NodeKind::Circulator));
    REQUIRE(themeColor(NodeKind::Circulator) != themeColor(NodeKind::Unknown));
    REQUIRE(themeColor(NodeKind::DirectionalCoupler) != themeColor(NodeKind::Unknown));
    REQUIRE(themeColor(NodeKind::DirectionalCoupler) != themeColor(NodeKind::Splitter));
    REQUIRE(themeColor(NodeKind::PhaseShifter) != themeColor(NodeKind::Unknown));
    REQUIRE(themeColor(NodeKind::PhaseShifter) != themeColor(NodeKind::Attenuator));
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "abbreviatedLabel uses the longest matching prefix's abbreviation", "[dispatch]") {
    NodeGraphEngine engine;
    NodeGraphWidget widget(static_cast<const NodeGraphEngine &>(engine), {});
    // Shortest-first registration again: a first-match scan would pick "Amp".
    widget.registerNodeKind("Amp", NodeKind::Amplifier, "AMP");
    widget.registerNodeKind("Amplifier", NodeKind::Splitter, "SPL");

    REQUIRE(widget.abbreviatedLabel("Amplifier 3") == "SPL 3");
    REQUIRE(widget.abbreviatedLabel("Amp 3") == "AMP 3");
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "abbreviatedLabel falls back to the full label without a prefix or abbrev",
                 "[dispatch]") {
    NodeGraphEngine engine;
    NodeGraphWidget widget(static_cast<const NodeGraphEngine &>(engine), {});
    widget.registerNodeKind("Amplifier", NodeKind::Amplifier, "");
    widget.registerNodeKind("Splitter", NodeKind::Splitter, "SPL");

    // Empty abbreviation on the matched type: keep the full label.
    REQUIRE(widget.abbreviatedLabel("Amplifier 3") == "Amplifier 3");
    // No registered prefix matches (extension/unknown component): full label.
    REQUIRE(widget.abbreviatedLabel("MysteryBox 9") == "MysteryBox 9");
}

TEST_CASE("Every registered type declares an abbreviation", "[dispatch]") {
    for (const auto *d : ComponentTypeRegistry::instance().all()) {
        INFO(d->type);
        REQUIRE_FALSE(d->abbrev.empty());
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_component_dispatch,
                 "Every registry abbrev resolves through the widget's label match", "[dispatch]") {
    RfSimulatorApp app;
    for (const auto *d : ComponentTypeRegistry::instance().all())
        REQUIRE(app.testGraphWidget().abbreviatedLabel(d->label_prefix + " 1") == d->abbrev + " 1");
}
