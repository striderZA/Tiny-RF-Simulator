#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <vector>

#include "node_graph_engine.h"
#include "pfb_channel_view.h"
#include "pfb_channel_view_fixture.h"
#include "pfb_channelizer_engine.h"

using Catch::Approx;
using namespace pfb_view;
using namespace pfb_view_test;

namespace {

ChannelSummary summaryWithPower(double power_dBm) {
    ChannelSummary s;
    s.power_dBm = power_dBm;
    return s;
}

} // namespace

TEST_CASE("Overview layout fits all M channels when each can be at least the minimum pitch",
          "[pfb_channel_view][overview]") {
    const OverviewLayout fit = layoutOverview(32, 800.0, 6.0);
    REQUIRE(fit.channel_count == 32);
    REQUIRE(fit.pitch_px == Approx(25.0));
    REQUIRE(fit.total_px == Approx(800.0));
    REQUIRE_FALSE(fit.scrolls);

    // Too many channels for the width at the minimum pitch: keep the minimum and scroll.
    const OverviewLayout wide = layoutOverview(2048, 800.0, 6.0);
    REQUIRE(wide.pitch_px == Approx(6.0));
    REQUIRE(wide.total_px == Approx(2048 * 6.0));
    REQUIRE(wide.scrolls);

    // A zero-width window cannot fit any channel and also scrolls.
    REQUIRE(layoutOverview(32, 0.0, 6.0).scrolls);
}

TEST_CASE("Overview bars sit inside their slots with a gap between neighbours",
          "[pfb_channel_view][overview]") {
    const OverviewLayout layout = layoutOverview(32, 800.0, 6.0);
    for (int k = 0; k < 32; ++k) {
        REQUIRE(layout.barLeft(k) >= layout.slotLeft(k));
        REQUIRE(layout.barRight(k) <= layout.slotLeft(k) + layout.pitch_px);
        REQUIRE(layout.barRight(k) > layout.barLeft(k));
    }
    REQUIRE(layout.barLeft(1) > layout.barRight(0));
}

TEST_CASE("Overview hit test maps a pixel to its channel and rejects pixels outside",
          "[pfb_channel_view][overview]") {
    const OverviewLayout layout = layoutOverview(32, 800.0, 6.0); // pitch 25 px
    REQUIRE(channelAtPixel(0.0, layout) == 0);
    REQUIRE(channelAtPixel(24.9, layout) == 0);
    REQUIRE(channelAtPixel(25.0, layout) == 1);
    REQUIRE(channelAtPixel(799.9, layout) == 31);
    REQUIRE(channelAtPixel(800.0, layout) == -1);
    REQUIRE(channelAtPixel(-0.5, layout) == -1);
}

TEST_CASE("Auto-scroll reveals the active channel and leaves a visible one alone",
          "[pfb_channel_view][overview]") {
    const OverviewLayout wide = layoutOverview(2048, 800.0, 6.0);
    const int k = 1000;
    const double view = 800.0;

    // Already visible: no change.
    const double visible_scroll = wide.barLeft(k) - 100.0;
    REQUIRE(revealScrollPx(k, wide, view, visible_scroll) == Approx(visible_scroll));

    // Off-screen to the right: the bar's right edge lands at the viewport's right edge.
    const double scrolled = revealScrollPx(k, wide, view, 0.0);
    REQUIRE(scrolled >= wide.barRight(k) - view - 1e-9);
    REQUIRE(scrolled <= wide.barLeft(k) + 1e-9);

    // Off-screen to the left: the bar's left edge lands at the viewport's left edge.
    REQUIRE(revealScrollPx(0, wide, view, 5000.0) == Approx(wide.barLeft(0)));

    // The scroll never leaves [0, total - view].
    REQUIRE(revealScrollPx(2047, wide, view, 0.0) <= wide.total_px - view + 1e-9);
    REQUIRE(revealScrollPx(2047, wide, view, 0.0) >= 0.0);

    // A layout that fits never scrolls.
    REQUIRE(revealScrollPx(5, layoutOverview(32, 800.0, 6.0), view, 40.0) == Approx(0.0));
}

TEST_CASE("Overview range spans every finite channel power with headroom and a minimum span",
          "[pfb_channel_view][overview]") {
    std::vector<ChannelSummary> bars = {summaryWithPower(-100.0), summaryWithPower(-30.0),
                                        summaryWithPower(kNaN)};
    const YRange range = selectOverviewRange(bars);
    REQUIRE(range.has_data);
    REQUIRE(range.axis.lo == Approx(-103.0)); // lowest bar minus kYHeadroomDb
    REQUIRE(range.axis.hi == Approx(-27.0));  // highest bar plus kYHeadroomDb

    // Two nearly equal bars would make a sliver: widened to the minimum span, bar kept inside.
    const YRange flat = selectOverviewRange({summaryWithPower(-30.0), summaryWithPower(-29.9)});
    REQUIRE(flat.axis.hi - flat.axis.lo == Approx(kYMinSpanDb));
    REQUIRE(flat.axis.contains(-30.0));
    REQUIRE(flat.axis.contains(-29.9));

    // A very deep bar does not stretch the range past the maximum span below the top.
    const YRange deep = selectOverviewRange({summaryWithPower(-200.0), summaryWithPower(-30.0)});
    REQUIRE(deep.axis.hi == Approx(-27.0));
    REQUIRE(deep.axis.lo == Approx(-30.0 - kYMaxSpanDb - kYHeadroomDb));
}

TEST_CASE("Overview range is empty when no channel has a finite power",
          "[pfb_channel_view][overview]") {
    REQUIRE_FALSE(selectOverviewRange({}).has_data);
    REQUIRE_FALSE(selectOverviewRange({summaryWithPower(kNaN)}).has_data);
}

TEST_CASE("Even ticks run from the axis low to high end inclusive", "[pfb_channel_view][mapping]") {
    const auto ticks = evenTicks(Axis{-100.0, 0.0}, 5);
    REQUIRE(ticks.size() == 5);
    REQUIRE(ticks.front() == Approx(-100.0));
    REQUIRE(ticks[2] == Approx(-50.0));
    REQUIRE(ticks.back() == Approx(0.0));

    REQUIRE(evenTicks(Axis{-100.0, 0.0}, 1).size() == 1);
    REQUIRE(evenTicks(Axis{-100.0, 0.0}, 0).empty());
}

TEST_CASE("Channel summary carries the channel's ENBW", "[pfb_channel_view][overview]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    runEngine(pfb, input);

    const PFBChannel &ch = pfb.channels()[16];
    REQUIRE(summarizeChannel(ch).enbw_Hz == Approx(ch.enbw_Hz));
    REQUIRE(summarizeChannel(ch).enbw_Hz == Approx(10.9439e6).epsilon(1e-4));
}

TEST_CASE("M=32 with a -30 dBm tone: the tone is inside the overview and the selected spectrum",
          "[pfb_channel_view][overview][acceptance]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    input.tones.push_back({kCh16Centre_Hz, -30.0, 0.0});
    pfb.setFs_Hz(400e6);
    pfb.setActiveChannel(16);
    runEngine(pfb, input);

    PfbChannelView view;
    REQUIRE(view.refresh(pfb, &input));
    REQUIRE(view.overview().size() == 32);

    // Overview: the tone's bar is the tallest and lies inside the overview range.
    const double tone_bar = view.overview()[16].power_dBm;
    REQUIRE(tone_bar == Approx(-30.0).margin(0.1));
    REQUIRE(view.overviewRange().axis.contains(tone_bar));
    for (int k = 0; k < 32; ++k) {
        if (k != 16)
            REQUIRE(view.overview()[k].power_dBm < tone_bar);
    }

    // Selected spectrum: the tone stem sits on the channel centre and inside the y range.
    const SelectedChannel &sel = view.selected();
    REQUIRE(sel.valid);
    REQUIRE(sel.index == 16);
    bool found = false;
    for (const ToneStem &stem : sel.stems) {
        if (std::abs(stem.offset_Hz) < 1.0) {
            found = true;
            REQUIRE(stem.passband);
            REQUIRE(sel.y.axis.contains(stem.level));
        }
    }
    REQUIRE(found);
}

TEST_CASE("The view exposes the output rate and rebuilds it with the sampling ratio",
          "[pfb_channel_view][reset]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    pfb.setFs_Hz(400e6);
    runEngine(pfb, input);

    PfbChannelView view;
    view.refresh(pfb, &input);
    REQUIRE(view.outputFs_Hz() == Approx(400e6 / 32.0));

    pfb.setSamplingRatio(2);
    runEngine(pfb, input);
    REQUIRE(view.refresh(pfb, &input));
    REQUIRE(view.outputFs_Hz() == Approx(2.0 * 400e6 / 32.0));
}
