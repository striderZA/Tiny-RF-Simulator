#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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

TEST_CASE("A tone above the noise is inside the computed y range", "[pfb_channel_view][tones]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    const double tone_freq = kCh16Centre_Hz;
    input.tones.push_back({tone_freq, -30.0, 0.0, false});
    runEngine(pfb, input);

    const SelectedChannel sel =
        buildSelectedChannel(pfb.channels()[16], 16, input, pfb.prototype());

    const ToneStem *stem = nullptr;
    for (const auto &s : sel.stems)
        if (std::abs(s.offset_Hz) < 1.0)
            stem = &s;
    REQUIRE(stem != nullptr);
    REQUIRE(stem->passband);
    REQUIRE(stem->tone_dBm == Approx(-30.0).margin(1e-6));
    REQUIRE(stem->level == Approx(-100.39).margin(0.01)); // -30 dBm over the channel's ENBW

    // The stem is above every trace sample (the tone is above the noise), so a noise-only range
    // would have clipped it, and the stem is inside the range this policy computes.
    double trace_top = -std::numeric_limits<double>::infinity();
    for (const auto &p : sel.trace)
        trace_top = std::max(trace_top, p.level);
    REQUIRE(stem->level > trace_top);
    REQUIRE(sel.y.has_data);
    REQUIRE(sel.y.axis.contains(stem->level));
    REQUIRE(stem->level <= sel.y.axis.hi - kYHeadroomDb + 1e-9);

    // SNR counts the same tone against the integrated noise: -30 dBm vs -99.608 dBm.
    REQUIRE(sel.summary.snr_dB == Approx(69.608).margin(0.01));
    REQUIRE(sel.summary.occupied);
}

TEST_CASE("Every tone stem is inside the y range, including weak and stopband tones",
          "[pfb_channel_view][tones]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    input.tones.push_back({kCh16Centre_Hz, -200.0, 0.0, false});      // far below the noise
    input.tones.push_back({kCh16Centre_Hz + 9e6, -30.0, 0.0, false}); // stopband leak
    runEngine(pfb, input);

    const SelectedChannel sel =
        buildSelectedChannel(pfb.channels()[16], 16, input, pfb.prototype());

    REQUIRE(sel.stems.size() >= 2);
    for (const auto &s : sel.stems)
        REQUIRE(sel.y.axis.contains(s.level));

    bool saw_stopband = false;
    for (const auto &s : sel.stems)
        if (!s.passband)
            saw_stopband = true;
    REQUIRE(saw_stopband);
}

TEST_CASE("Y range spends no span on the filter skirts", "[pfb_channel_view][tones]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    runEngine(pfb, input);

    const SelectedChannel sel =
        buildSelectedChannel(pfb.channels()[16], 16, input, pfb.prototype());

    REQUIRE(sel.y.has_data);
    REQUIRE(sel.y.axis.hi - sel.y.axis.lo <= kYMaxSpanDb + 2.0 * kYHeadroomDb + 1e-9);
    // The deepest skirt sample lies below the displayed range and is clipped, not spent on.
    double deepest = std::numeric_limits<double>::infinity();
    for (const auto &p : sel.trace)
        deepest = std::min(deepest, p.level);
    REQUIRE(deepest < sel.y.axis.lo);
}

TEST_CASE("selectYRange: empty, flat, and NaN-only data", "[pfb_channel_view][tones]") {
    const YRange empty = selectYRange({}, {}, {});
    REQUIRE_FALSE(empty.has_data);
    REQUIRE(empty.axis.lo == kYEmptyLowDb);
    REQUIRE(empty.axis.hi == kYEmptyHighDb);

    const std::vector<TracePoint> nan_only{{0.0, kNaN, true}};
    REQUIRE_FALSE(selectYRange(nan_only, {}, {}).has_data);

    // A flat passband trace is widened to the minimum span and still contains its value.
    const std::vector<TracePoint> flat{
        {-1.0, -100.0, true}, {0.0, -100.0, true}, {1.0, -100.0, true}};
    const YRange r = selectYRange(flat, {}, {});
    REQUIRE(r.has_data);
    REQUIRE(r.axis.hi - r.axis.lo == Approx(kYMinSpanDb));
    REQUIRE(r.axis.contains(-100.0));

    // A stem far below the trace extends the range down to it.
    const std::vector<ToneStem> stems{{0.0, -200.0, -200.0, true}};
    const YRange wide = selectYRange(flat, {}, stems);
    REQUIRE(wide.axis.contains(-200.0));
}

TEST_CASE("Channel summary: power from noise plus tones, in dBm", "[pfb_channel_view][units]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    input.tones.push_back({kCh16Centre_Hz, -30.0, 0.0, false});
    runEngine(pfb, input);

    const PFBChannel &ch = pfb.channels()[16];
    const ChannelSummary s = summarizeChannel(ch);

    REQUIRE(s.index == 16);
    REQUIRE(s.center_Hz == Approx(ch.center_freq_Hz));
    REQUIRE(s.nominal_bw_Hz == Approx(12.5e6));
    // The displayed bandwidth is the -3 dB width, not the nominal support; ENBW is at least it.
    REQUIRE(s.bw3dB_Hz == Approx(ch.bw3dB_Hz));
    REQUIRE(s.bw3dB_Hz == Approx(0.87534 * 12.5e6).epsilon(1e-4));
    REQUIRE(s.bw3dB_Hz < s.nominal_bw_Hz);
    REQUIRE(s.enbw_Hz >= s.bw3dB_Hz);
    REQUIRE(s.noise_dBm == Approx(-99.608).margin(0.001));

    double tones_W = 0.0;
    for (const auto &t : ch.tones)
        tones_W += 1e-3 * std::pow(10.0, t.power_dBm / 10.0);
    REQUIRE(s.power_dBm == Approx(wattsToDbm(ch.noise_W + tones_W)).margin(1e-9));
    REQUIRE(s.power_dBm > s.noise_dBm);
    REQUIRE(s.strongest_passband_tone_dBm == Approx(-30.0).margin(1e-6));
}

TEST_CASE("Occupancy: threshold is inclusive and only passband tones count",
          "[pfb_channel_view][occupancy]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    input.tones.push_back({kCh16Centre_Hz, -30.0, 0.0, false});
    runEngine(pfb, input);

    const double snr = summarizeChannel(pfb.channels()[16]).snr_dB;
    REQUIRE(std::isfinite(snr));
    REQUIRE(summarizeChannel(pfb.channels()[16], snr).occupied); // equal: occupied
    REQUIRE_FALSE(summarizeChannel(pfb.channels()[16], snr + 0.01).occupied);
    REQUIRE(summarizeChannel(pfb.channels()[16], snr - 0.01).occupied);

    // A channel that holds only a stopband leak has no passband SNR and is not occupied.
    const ChannelSummary neighbour = summarizeChannel(pfb.channels()[15]);
    REQUIRE(std::isnan(neighbour.snr_dB));
    REQUIRE_FALSE(neighbour.occupied);
    REQUIRE(neighbour.power_dBm > neighbour.noise_dBm); // the leak still counts toward power
}

TEST_CASE("Occupancy: a tone exactly on the passband edge counts",
          "[pfb_channel_view][occupancy]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    // Channel 16 spans -6.25 MHz..+6.25 MHz around its 6.25 MHz centre: 0 Hz is its lower edge.
    input.tones.push_back({0.0, -30.0, 0.0, false});
    runEngine(pfb, input);

    const ChannelSummary s = summarizeChannel(pfb.channels()[16]);
    REQUIRE(std::isfinite(s.snr_dB));
    REQUIRE(s.occupied);
}

TEST_CASE("A passband tone with zero noise is occupied with unbounded SNR",
          "[pfb_channel_view][occupancy]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, 0.0); // noiseless input
    input.tones.push_back({kCh16Centre_Hz, -30.0, 0.0, false});
    runEngine(pfb, input);

    const ChannelSummary s = summarizeChannel(pfb.channels()[16]);
    REQUIRE(s.noise_dBm == Approx(-300.0)); // zero noise reads the dBm floor, not NaN
    REQUIRE(s.strongest_passband_tone_dBm == Approx(-30.0).margin(1e-6));
    REQUIRE(s.snr_dB == std::numeric_limits<double>::infinity());
    REQUIRE(s.occupied);

    // The neighbour holds only the stopband leak of that tone: no passband tone, so unavailable.
    const ChannelSummary neighbour = summarizeChannel(pfb.channels()[15]);
    REQUIRE(std::isnan(neighbour.snr_dB));
    REQUIRE_FALSE(neighbour.occupied);
}
