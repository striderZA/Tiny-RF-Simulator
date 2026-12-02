// Headless-frame coverage for the S-Parameter Viewer: adding two components fills the trace
// list and legend, and the visibility toggles hide a whole component or one S-parameter
// without removing entries, changing labels, or reassigning colours.
#include "amplifier_engine.h"
#include "component_interface.h"
#include "imgui.h"
#include "implot.h"
#include "node_graph_engine.h"
#include "s_parameter_data.h"
#include "s_parameter_viewer_model.h"
#include "s_parameter_viewer_widget.h"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <vector>

namespace {

struct ImGuiFixture_sparameter_viewer {
    ImGuiFixture_sparameter_viewer() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_sparameter_viewer() {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

std::string am1143Path() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/library/amplifiers/mercury-systems/AM1143.s2p";
}

std::string admPath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/amplifiers/adm-3844psm/ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}

void drawViewerFrame(SParameterViewerWidget &widget) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(720.0f, 700.0f), ImGuiCond_Always);
    widget.draw("S-Parameter Viewer");
    ImGui::Render();
}

} // namespace

TEST_CASE("a placed component exposes its linked S-parameter data through the engine interface",
          "[sparameter_viewer]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(7, graph);
    IComponentEngine &base = amp;

    CHECK(base.sparamFilepath().empty());
    CHECK(base.sparamDataPtr() == nullptr);

    amp.setSParamFilepath(am1143Path());
    REQUIRE(base.sparamDataPtr() != nullptr);
    CHECK(base.sparamFilepath() == am1143Path());
    CHECK(base.sparamDataPtr()->numPorts() == 2);
    CHECK(base.sparamDataPtr()->loaded());
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "adding two components lists each S-parameter trace and legend entry",
                 "[sparameter_viewer]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.addComponent("adm", "ADM-8344PSM (library)", admPath()) ==
            SParameterViewerModel::AddResult::Added);
    // A source already in the list is reported, not added twice.
    CHECK(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
          SParameterViewerModel::AddResult::AlreadyAdded);

    REQUIRE(model.components().size() == 2);
    REQUIRE(model.components()[0].traces.size() == 4);
    REQUIRE(model.components()[1].traces.size() == 4);
    CHECK(model.components()[0].traces[0].label == "S11");
    CHECK(model.components()[0].traces[1].label == "S12");
    CHECK(model.components()[0].traces[2].label == "S21");
    CHECK(model.components()[0].traces[3].label == "S22");

    SParameterViewerWidget widget(model);
    widget.setSources(
        {{"am", "AM1143 (library)", am1143Path()}, {"adm", "ADM-8344PSM (library)", admPath()}});
    drawViewerFrame(widget);

    const auto &entries = widget.legendEntries();
    REQUIRE(entries.size() == 8);
    CHECK(entries[0].component_key == "am");
    CHECK(entries[0].component_label == "AM1143 (library)");
    CHECK(entries[0].parameter_label == "S11");
    CHECK(entries[4].component_key == "adm");
    CHECK(entries[4].parameter_label == "S11");
    for (const auto &entry : entries)
        CHECK(entry.visible);

    std::set<int> slots;
    for (const auto &entry : entries) {
        REQUIRE(entry.color_slot >= 0);
        slots.insert(entry.color_slot);
    }
    CHECK(slots.size() == entries.size());
    CHECK(model.visibleEntries().size() == entries.size());

    // A second source with the same display name gets a suffix, so the legend text names one
    // component unambiguously.
    REQUIRE(model.addComponent("am-copy", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    CHECK(model.components()[2].label == "AM1143 (library) (2)");
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "toggling a component off keeps its entries and leaves the other traces "
                 "unchanged",
                 "[sparameter_viewer]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.addComponent("adm", "ADM-8344PSM (library)", admPath()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    drawViewerFrame(widget);

    const auto before = widget.legendEntries();
    REQUIRE(before.size() == 8);

    REQUIRE(model.setComponentVisible("adm", false));
    drawViewerFrame(widget);
    const auto &after = widget.legendEntries();

    // The hidden component stays in the list; only its visibility bit changes.
    REQUIRE(after.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].component_key == "adm") {
            CHECK_FALSE(after[i].visible);
            CHECK(after[i].component_label == before[i].component_label);
            CHECK(after[i].parameter_label == before[i].parameter_label);
            CHECK(after[i].color_slot == before[i].color_slot);
        } else {
            CHECK(after[i] == before[i]);
        }
    }
    CHECK(model.visibleEntries().size() == 4);
    for (const auto &entry : model.visibleEntries())
        CHECK(entry.component_key == "am");

    // Turning it back on restores exactly the original entries.
    REQUIRE(model.setComponentVisible("adm", true));
    drawViewerFrame(widget);
    CHECK(widget.legendEntries() == before);
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "toggling one S-parameter off hides only that trace and keeps its colour",
                 "[sparameter_viewer]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.addComponent("adm", "ADM-8344PSM (library)", admPath()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    drawViewerFrame(widget);

    const auto before = widget.legendEntries();
    REQUIRE(before.size() == 8);

    // S21 is the third trace of the two-port file.
    REQUIRE(model.setParameterVisible("am", 2, false));
    drawViewerFrame(widget);
    const auto &after = widget.legendEntries();

    REQUIRE(after.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].component_key == "am" && before[i].parameter_label == "S21") {
            CHECK_FALSE(after[i].visible);
            CHECK(after[i].color_slot == before[i].color_slot);
        } else {
            CHECK(after[i] == before[i]);
        }
    }

    const auto visible = model.visibleEntries();
    REQUIRE(visible.size() == 7);
    for (const auto &entry : visible)
        CHECK_FALSE((entry.component_key == "am" && entry.parameter_label == "S21"));
}
