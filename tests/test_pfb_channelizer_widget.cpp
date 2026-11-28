// The PFB channel widget draws the UI-free view model under a headless ImGui frame. These cases
// check that a channel change re-selects the channel and resets the view, that every channel's
// bar fits the overview width (M=256 too), and that an engine without input draws no selection.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "node_graph_engine.h"
#include "pfb_channel_view_fixture.h"
#include "pfb_channel_widget.h"
#include "pfb_channelizer_engine.h"

using Catch::Approx;
using namespace pfb_view_test;

namespace {

struct WidgetImGuiFixture {
    WidgetImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int w = 0, h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~WidgetImGuiFixture() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// One headless frame: NewFrame, the widget, Render. No backend is needed to run the draw code.
void drawFrame(PFBChannelWidget &widget) {
    ImGui::NewFrame();
    bool open = true;
    widget.draw("PFB Channels", &open);
    ImGui::Render();
}

} // namespace

TEST_CASE_METHOD(WidgetImGuiFixture,
                 "PFB channel widget selects the active channel and resets its view on a change",
                 "[pfb_channelizer_widget]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    input.tones.push_back({kCh16Centre_Hz, -30.0, 0.0});
    pfb.setFs_Hz(400e6);
    pfb.setActiveChannel(16);
    runEngine(pfb, input);

    PFBChannelWidget widget(pfb);
    drawFrame(widget);
    REQUIRE(widget.view().overview().size() == 32);
    REQUIRE(widget.view().selected().valid);
    REQUIRE(widget.view().selected().index == 16);
    REQUIRE(widget.lastOverviewLayout().channel_count == 32);

    const std::size_t resets = widget.view().resetCount();
    pfb.setActiveChannel(3);
    drawFrame(widget);
    REQUIRE(widget.view().selected().index == 3);
    REQUIRE(widget.view().resetCount() == resets + 1);

    // Drawing again with the same channel does not rebuild the view.
    const std::size_t steady = widget.view().resetCount();
    drawFrame(widget);
    REQUIRE(widget.view().resetCount() == steady);
}

TEST_CASE_METHOD(WidgetImGuiFixture, "PFB channel widget fits all M channels in the overview",
                 "[pfb_channelizer_widget]") {
    // 256 channels in the window: every slot is inside the overview width, with no scroll.
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    pfb.setFs_Hz(400e6);
    pfb.setChannelCount(256);
    pfb.setActiveChannel(200);
    runEngine(pfb, input);

    PFBChannelWidget widget(pfb);
    drawFrame(widget);
    REQUIRE(widget.view().overview().size() == 256);
    const pfb_view::OverviewLayout &layout = widget.lastOverviewLayout();
    REQUIRE(layout.channel_count == 256);
    REQUIRE(layout.total_px > 0.0);
    REQUIRE(layout.slotLeft(255) + layout.pitch_px == Approx(layout.total_px));
    REQUIRE(widget.view().selected().index == 200);
}

TEST_CASE_METHOD(WidgetImGuiFixture, "PFB channel widget draws nothing to select without input",
                 "[pfb_channelizer_widget]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setFs_Hz(400e6);
    pfb.update(0.0);

    PFBChannelWidget widget(pfb);
    drawFrame(widget);
    REQUIRE_FALSE(widget.view().selected().valid);
    REQUIRE(widget.view().overview().empty());
}
