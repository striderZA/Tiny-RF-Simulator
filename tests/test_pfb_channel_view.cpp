#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

#include "node_graph_engine.h"
#include "pfb_channel_view.h"
#include "pfb_channel_view_fixture.h"
#include "pfb_channelizer_engine.h"

using Catch::Approx;
using namespace pfb_view;
using namespace pfb_view_test;

TEST_CASE("Unit conversion: W to dBm and PSD/tone levels in dBm/Hz and dBm per bin",
          "[pfb_channel_view][units]") {
    REQUIRE(wattsToDbm(1e-3) == Approx(0.0));
    REQUIRE(wattsToDbm(1e-6) == Approx(-30.0));
    REQUIRE(wattsToDbm(0.0) == kFloorDbm);
    REQUIRE(wattsToDbm(-1.0) == kFloorDbm);
    REQUIRE(std::isnan(wattsToDbm(kNaN)));

    const double df = 1e6;
    REQUIRE(psdToLevel(kFlatPsd, df, YUnit::DbmPerHz) == Approx(kFlatDbmPerHz));
    REQUIRE(psdToLevel(kFlatPsd, df, YUnit::DbmPerBin) == Approx(-110.0)); // -170 + 10 log10(df)

    // A tone's stem in dBm/Hz is its power spread over the channel's ENBW (P/ENBW): integrating
    // that density back over the ENBW recovers the tone power exactly, on any input grid.
    const double enbw = 10e6;
    REQUIRE(toneToLevel(-30.0, enbw, YUnit::DbmPerHz) == Approx(-100.0));
    REQUIRE(toneToLevel(-30.0, enbw, YUnit::DbmPerBin) == Approx(-30.0));
    const double density_W_per_Hz =
        std::pow(10.0, toneToLevel(-30.0, enbw, YUnit::DbmPerHz) / 10.0) / 1e3;
    REQUIRE(density_W_per_Hz * enbw * 1e3 == Approx(std::pow(10.0, -3.0)).epsilon(1e-9));
}

TEST_CASE("Axis maps offsets to fractions and clips for drawing", "[pfb_channel_view][mapping]") {
    const Axis x{-6e6, 18e6};
    REQUIRE(x.fraction(6e6) == Approx(0.5));
    REQUIRE(x.fraction(-6e6) == Approx(0.0));
    REQUIRE(x.fraction(18e6) == Approx(1.0));
    REQUIRE(x.fraction(30e6) == Approx(1.5)); // unclamped
    REQUIRE(x.clampedFraction(30e6) == Approx(1.0));
    REQUIRE(x.clampedFraction(-30e6) == Approx(0.0));
    REQUIRE(x.contains(0.0));
    REQUIRE_FALSE(x.contains(18.5e6));

    const Axis degenerate{1.0, 1.0};
    REQUIRE(degenerate.fraction(1.0) == 0.0);
}

TEST_CASE("Selected channel x is offset from the centre over the Fs/M support",
          "[pfb_channel_view][mapping]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    runEngine(pfb, input);

    const int k = 16;
    const PFBChannel &ch = pfb.channels()[k];
    const SelectedChannel sel =
        buildSelectedChannel(ch, k, input, pfb.prototype(), kDefaultOccupancyThresholdDb);

    REQUIRE(sel.valid);
    REQUIRE(sel.index == k);
    REQUIRE(sel.x.lo == Approx(-12.5e6));
    REQUIRE(sel.x.hi == Approx(12.5e6));
    REQUIRE(sel.passband_half_Hz == Approx(6.25e6));
    REQUIRE(sel.bin_Hz == Approx(1e6));

    REQUIRE(sel.trace.size() == ch.bin_indices.size());
    REQUIRE(sel.trace.front().offset_Hz ==
            Approx(input.frequencies[ch.bin_indices.front()] - ch.center_freq_Hz));
    for (const auto &p : sel.trace) {
        REQUIRE(std::abs(p.offset_Hz) <= 12.5e6 * (1.0 + 1e-9));
        REQUIRE(p.passband == (std::abs(p.offset_Hz) <= 6.25e6 * (1.0 + 1e-9)));
    }

    // Flat input: each trace bin is the flat PSD times |H(offset)|^2 (in dB, 20 log10 |H|).
    for (const auto &p : sel.trace) {
        const double h = pfb.prototype().responseAt(p.offset_Hz / 12.5e6);
        REQUIRE(p.level == Approx(kFlatDbmPerHz + 20.0 * std::log10(h)).margin(1e-6));
    }
}

TEST_CASE("Reference curve is |H| on the channel's mean PSD, centred and symmetric",
          "[pfb_channel_view][mapping]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    runEngine(pfb, input);

    const SelectedChannel sel =
        buildSelectedChannel(pfb.channels()[16], 16, input, pfb.prototype());

    REQUIRE(sel.reference.size() == static_cast<std::size_t>(kReferencePoints));
    REQUIRE(sel.reference.front().offset_Hz == Approx(-12.5e6));
    REQUIRE(sel.reference.back().offset_Hz == Approx(12.5e6));

    const std::size_t mid = sel.reference.size() / 2;
    REQUIRE(sel.reference[mid].offset_Hz == Approx(0.0).margin(1.0));
    // P_mean equals the flat PSD and |H(0)| = 1, so the centre reads the PSD exactly.
    REQUIRE(sel.reference[mid].level == Approx(kFlatDbmPerHz).margin(1e-6));
    for (std::size_t i = 0; i < sel.reference.size(); ++i)
        REQUIRE(sel.reference[i].level ==
                Approx(sel.reference[sel.reference.size() - 1 - i].level).margin(1e-9));

    // Edge of the passband reads the -6.02 dB prototype edge.
    for (const auto &p : sel.reference) {
        if (std::abs(p.offset_Hz - 6.25e6) < 1.0)
            REQUIRE(p.level == Approx(kFlatDbmPerHz - 6.02).margin(0.05));
    }
}

TEST_CASE("Only the per-bin trace moves with the bin width; the dBm/Hz stem does not",
          "[pfb_channel_view][units]") {
    // DbmPerHz: the PSD is grid independent, and a stem is P/ENBW (grid independent too), so
    // neither moves with the bin width.
    REQUIRE(psdToLevel(kFlatPsd, 1e6, YUnit::DbmPerHz) == Approx(kFlatDbmPerHz));
    REQUIRE(psdToLevel(kFlatPsd, 5e5, YUnit::DbmPerHz) == Approx(kFlatDbmPerHz));
    REQUIRE(toneToLevel(-30.0, 10e6, YUnit::DbmPerHz) == Approx(-100.0));

    // DbmPerBin: a stem is the tone power (grid independent), but the PSD is per bin: halving df
    // lowers it by 3.01 dB.
    REQUIRE(toneToLevel(-30.0, 10e6, YUnit::DbmPerBin) == Approx(-30.0));
    REQUIRE(psdToLevel(kFlatPsd, 5e5, YUnit::DbmPerBin) ==
            Approx(kFlatDbmPerHz + 10.0 * std::log10(5e5)));
}

TEST_CASE("The same tone has the same dBm/Hz stem on a fine and a coarse input grid",
          "[pfb_channel_view][units][acceptance]") {
    auto stemLevel = [](int bins) {
        NodeGraphEngine graph;
        PFBChannelizerEngine pfb(0, graph);
        Spectrum input = makeInput(400e6, bins, kFlatPsd);
        input.tones.push_back({kCh16Centre_Hz, -30.0, 0.0});
        pfb.setFs_Hz(400e6);
        pfb.setActiveChannel(16);
        runEngine(pfb, input);
        PfbChannelView view;
        view.refresh(pfb, &input);
        for (const ToneStem &stem : view.selected().stems)
            if (std::abs(stem.offset_Hz) < 1.0)
                return stem.level;
        return kNaN;
    };
    const double fine = stemLevel(401);
    const double coarse = stemLevel(17);
    REQUIRE(std::isfinite(coarse));
    // ENBW is about 10.94 MHz on both grids: -30 dBm - 10 log10(ENBW) = -100.39 dBm/Hz.
    REQUIRE(fine == Approx(-100.39).margin(0.01));
    REQUIRE(coarse == Approx(fine).margin(1e-9));
}

TEST_CASE("Zero-noise channel has an unavailable reference, not the dBm floor",
          "[pfb_channel_view][reference]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, 0.0); // noiseless input
    runEngine(pfb, input);

    const SelectedChannel sel =
        buildSelectedChannel(pfb.channels()[16], 16, input, pfb.prototype());
    REQUIRE(sel.reference.size() == static_cast<std::size_t>(kReferencePoints));
    for (const auto &p : sel.reference)
        REQUIRE(std::isnan(p.level));
    REQUIRE(sel.trace.size() == pfb.channels()[16].bin_indices.size());
}
