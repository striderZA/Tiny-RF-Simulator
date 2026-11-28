#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <new>
#include <vector>

#include "node_graph_engine.h"
#include "pfb_channel_view.h"
#include "pfb_channel_view_fixture.h"
#include "pfb_channelizer_engine.h"

using Catch::Approx;
using namespace pfb_view;
using namespace pfb_view_test;

// Counts global heap allocations, so the overview's allocation behaviour is measured, not assumed.
namespace {
std::atomic<std::size_t> g_allocations{0};
} // namespace

void *operator new(std::size_t size) {
    ++g_allocations;
    if (void *p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc{};
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

TEST_CASE("Overview of M=2048 is one allocation and none per channel",
          "[pfb_channel_view][scale]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setChannelCount(2048);
    pfb.setFs_Hz(400e6);
    Spectrum input = makeInput(400e6, 4097, kFlatPsd);
    const double tone_freq = -200e6 + (1000 + 0.5) * (400e6 / 2048.0);
    input.tones.push_back({tone_freq, -30.0, 0.0, false});
    runEngine(pfb, input);
    REQUIRE(pfb.channelCount() == 2048);
    REQUIRE(pfb.channels().size() == 2048);

    std::vector<ChannelSummary> overview;
    const std::size_t before = g_allocations.load();
    summarizeOverview(pfb.channels(), kDefaultOccupancyThresholdDb, overview);
    const std::size_t first_call = g_allocations.load() - before;

    REQUIRE(overview.size() == 2048);
    REQUIRE(first_call <= 1); // the output vector itself, nothing per channel

    const std::size_t repeat_before = g_allocations.load();
    summarizeOverview(pfb.channels(), kDefaultOccupancyThresholdDb, overview);
    REQUIRE(g_allocations.load() - repeat_before == 0); // capacity reused, no allocation at all

    const double spacing = 400e6 / 2048.0;
    for (int k = 0; k < 2048; ++k) {
        REQUIRE(overview[k].index == k);
        REQUIRE(overview[k].nominal_bw_Hz == Approx(spacing));
        REQUIRE(overview[k].center_Hz == Approx(-200e6 + spacing / 2.0 + k * spacing).margin(1.0));
    }
}

TEST_CASE("Overview at M=2048 marks only the tone's channel occupied",
          "[pfb_channel_view][scale]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setChannelCount(2048);
    pfb.setFs_Hz(400e6);
    Spectrum input = makeInput(400e6, 4097, kFlatPsd);
    const double tone_freq = -200e6 + (1000 + 0.5) * (400e6 / 2048.0);
    input.tones.push_back({tone_freq, -30.0, 0.0, false});
    runEngine(pfb, input);

    std::vector<ChannelSummary> overview;
    summarizeOverview(pfb.channels(), kDefaultOccupancyThresholdDb, overview);
    int occupied = 0;
    for (const auto &c : overview)
        occupied += c.occupied ? 1 : 0;
    REQUIRE(occupied == 1);
    REQUIRE(overview[1000].occupied);
    REQUIRE(overview[1000].strongest_passband_tone_dBm == Approx(-30.0).margin(1e-6));
}

TEST_CASE("PfbChannelView resets on channel, ratio, grid, and engine changes",
          "[pfb_channel_view][reset]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    runEngine(pfb, input);

    PfbChannelView view;
    REQUIRE(view.refresh(pfb, &input)); // first use builds
    REQUIRE(view.resetCount() == 1);
    REQUIRE(view.selected().index == 0);
    REQUIRE(view.overview().size() == 32);
    REQUIRE_FALSE(view.refresh(pfb, &input)); // same key: nothing rebuilt
    REQUIRE(view.resetCount() == 1);

    const std::size_t repeat_before = g_allocations.load();
    const bool repeat_reset = view.refresh(pfb, &input);
    const std::size_t repeat_allocs = g_allocations.load() - repeat_before;
    REQUIRE_FALSE(repeat_reset);
    REQUIRE(repeat_allocs == 0); // measured outside any REQUIRE, so -s reporting cannot count

    pfb.setActiveChannel(5);
    pfb.update(0.0);
    REQUIRE(view.refresh(pfb, &input)); // channel change
    REQUIRE(view.selected().index == 5);
    REQUIRE(view.selected().summary.index == 5);

    pfb.setSamplingRatio(2);
    pfb.update(0.0);
    REQUIRE(view.refresh(pfb, &input)); // ratio change

    pfb.setTapsPerBranch(16);
    pfb.update(0.0);
    REQUIRE(view.refresh(pfb, &input)); // prototype change

    input.bumpGeneration(); // same grid object, new generation
    pfb.update(0.0);
    REQUIRE(view.refresh(pfb, &input));

    Spectrum copy = input; // same values, new object identity
    REQUIRE(view.refresh(pfb, &copy));

    Spectrum other = makeInput(400e6, 801, kFlatPsd); // different grid
    pfb.node().inputs[0] = &other;
    pfb.update(0.0);
    REQUIRE(view.refresh(pfb, &other));

    NodeGraphEngine graph2;
    PFBChannelizerEngine other_engine(1, graph2); // different engine id, same settings
    runEngine(other_engine, other);
    REQUIRE(view.refresh(other_engine, &other));

    REQUIRE_FALSE(view.refresh(other_engine, &other));
    REQUIRE(view.resetCount() == 8);
}

TEST_CASE("PfbChannelView without input has no selected channel", "[pfb_channel_view][reset]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    PfbChannelView view;
    REQUIRE(view.refresh(pfb, nullptr));
    REQUIRE_FALSE(view.selected().valid);
    REQUIRE(view.overview().empty());
}

TEST_CASE("PfbChannelView SNR matches the engine's active-channel SNR",
          "[pfb_channel_view][occupancy]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    input.tones.push_back({kCh16Centre_Hz, -30.0, 0.0, false});
    runEngine(pfb, input);
    pfb.setActiveChannel(16);
    pfb.update(0.0);

    PfbChannelView view;
    view.refresh(pfb, &input);
    REQUIRE(view.selected().summary.snr_dB == Approx(*pfb.computeActiveChannelSNRdB()));
    REQUIRE(*passbandSNRdB(pfb.channels()[16]) == Approx(*pfb.computeActiveChannelSNRdB()));
}

TEST_CASE("Selected channel at M=2048 builds from the same data", "[pfb_channel_view][scale]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setChannelCount(2048);
    pfb.setFs_Hz(400e6);
    Spectrum input = makeInput(400e6, 4097, kFlatPsd);
    runEngine(pfb, input);
    pfb.setActiveChannel(1000);
    pfb.update(0.0);

    PfbChannelView view;
    view.refresh(pfb, &input);
    REQUIRE(view.selected().index == 1000);
    REQUIRE(view.selected().x.hi == Approx(400e6 / 2048.0));
    REQUIRE(view.selected().y.has_data);
}

TEST_CASE("PfbChannelView does not commit a channel-count change before the engine updates",
          "[pfb_channel_view][reset]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 4097, kFlatPsd);
    runEngine(pfb, input);

    PfbChannelView view;
    REQUIRE(view.refresh(pfb, &input));
    REQUIRE(view.overview().size() == 32);

    pfb.setChannelCount(2048);
    REQUIRE_FALSE(view.refresh(pfb, &input)); // the engine still holds its 32 channels
    REQUIRE(view.overview().size() == 32);
    REQUIRE(view.resetCount() == 1);

    pfb.update(0.0);
    REQUIRE(view.refresh(pfb, &input)); // rebuilt from the 2048 channels
    REQUIRE(view.overview().size() == 2048);
    REQUIRE(view.resetCount() == 2);
}

TEST_CASE(
    "PfbChannelView rebuilds after an update recomputes channels that a pre-update refresh saw",
    "[pfb_channel_view][reset]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum input = makeInput(400e6, 401, kFlatPsd);
    runEngine(pfb, input);

    PfbChannelView view;
    REQUIRE(view.refresh(pfb, &input));

    // K changes the prototype, so ENBW and channel noise change at the next update. The view is
    // refreshed in between, while the engine still holds the K=8 channel table.
    pfb.setTapsPerBranch(16);
    (void)view.refresh(pfb, &input);
    pfb.update(0.0);

    REQUIRE(view.refresh(pfb, &input)); // the recomputed table is a new reset
    for (int k = 0; k < 32; ++k)
        REQUIRE(view.overview()[k].noise_dBm ==
                Approx(summarizeChannel(pfb.channels()[k]).noise_dBm).margin(1e-9));
}
