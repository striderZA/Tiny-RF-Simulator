// The PFB channel window title carries the PFB's engine id, not its position in the registry.
// ImGui keys a window's position and size on its title, so an index-based title renamed the
// windows when another PFB was added or removed. These cases cover the title helper and the
// drawn window.
#include "app.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imnodes.h"
#include "implot.h"
#include "pfb_view_manager.h"
#include <catch2/catch_test_macros.hpp>
#include <string>

namespace {

struct ViewManagerImGuiFixture {
    ViewManagerImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int w = 0, h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~ViewManagerImGuiFixture() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

} // namespace

TEST_CASE("PFB channel window title carries the engine id", "[pfb_view_manager]") {
    REQUIRE(PFBViewManager::windowTitle(10003) == "PFB Channels - PFB 10003");
    REQUIRE(PFBViewManager::windowTitle(0) == "PFB Channels - PFB 0");
}

TEST_CASE_METHOD(ViewManagerImGuiFixture,
                 "the drawn PFB channel window is titled by the engine id, not its list index",
                 "[pfb_view_manager]") {
    RfSimulatorApp app;
    app.newProject();
    // The only PFB sits at list index 0 but has engine id 10003.
    IComponentEngine *pfb = app.testCreateComponent("pfb", 10003);
    REQUIRE(pfb != nullptr);
    REQUIRE(app.testPfbViewCount() == 1);
    app.testPfbViews().gridVisibility()[0] = true;

    ImGui::NewFrame();
    app.testPfbViews().draw();
    const bool keyed_by_id =
        ImGui::FindWindowByName(PFBViewManager::windowTitle(10003).c_str()) != nullptr;
    const bool keyed_by_index = ImGui::FindWindowByName("PFB Channels - PFB 0") != nullptr;
    ImGui::Render();

    CHECK(keyed_by_id);
    CHECK_FALSE(keyed_by_index);
}
