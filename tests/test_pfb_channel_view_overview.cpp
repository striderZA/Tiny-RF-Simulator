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

TEST_CASE("A channel with one input bin still shows its tone in the overview",
          "[pfb_channel_view][overview][acceptance]") {
    // 17 bins over 400 MHz is a 25 MHz grid: channel 16 holds one input bin, so its noise is
    // unavailable. The tone must still be a bar and a stem.
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 17, kFlatPsd);
    input.tones.push_back({kCh16Centre_Hz, -30.0, 0.0});
    pfb.setFs_Hz(400e6);
    pfb.setActiveChannel(16);
    runEngine(pfb, input);

    PfbChannelView view;
    REQUIRE(view.refresh(pfb, &input));
    const ChannelSummary &bar = view.overview()[16];
    REQUIRE(std::isnan(bar.noise_dBm));
    REQUIRE(bar.strongest_passband_tone_dBm == Approx(-30.0).margin(0.1));
    REQUIRE(bar.power_dBm == Approx(-30.0).margin(0.1));
    REQUIRE(view.overviewRange().axis.contains(bar.power_dBm));

    bool found = false;
    for (const ToneStem &stem : view.selected().stems) {
        if (std::abs(stem.offset_Hz) < 1.0) {
            found = true;
            REQUIRE(view.selected().y.axis.contains(stem.level));
        }
    }
    REQUIRE(found);
}
