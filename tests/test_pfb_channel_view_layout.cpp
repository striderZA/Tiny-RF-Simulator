#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "pfb_channel_view.h"

using Catch::Approx;
using namespace pfb_view;

TEST_CASE("Overview layout fits all M channels in the window width, with no scroll",
          "[pfb_channel_view][overview]") {
    // M=32 at 800 px: 25 px slots, the whole window.
    const OverviewLayout fit = layoutOverview(32, 800.0);
    REQUIRE(fit.channel_count == 32);
    REQUIRE(fit.pitch_px == Approx(25.0));
    REQUIRE(fit.total_px == Approx(800.0));
    REQUIRE(fit.slotLeft(31) + fit.pitch_px == Approx(fit.total_px));

    // A modest window still holds all 32 slots.
    const OverviewLayout modest = layoutOverview(32, 300.0);
    REQUIRE(modest.pitch_px == Approx(300.0 / 32.0));
    REQUIRE(modest.total_px == Approx(300.0));
    REQUIRE(modest.slotLeft(31) + modest.pitch_px == Approx(modest.total_px));

    // Many channels in a narrow window: the slots get narrower than a pixel but still all fit.
    const OverviewLayout wide = layoutOverview(2048, 800.0);
    REQUIRE(wide.pitch_px == Approx(800.0 / 2048.0));
    REQUIRE(wide.total_px == Approx(800.0));
    REQUIRE(wide.slotLeft(2047) + wide.pitch_px == Approx(wide.total_px));

    // A non-positive width gives empty slots, and zero channels give an empty layout.
    REQUIRE(layoutOverview(32, 0.0).total_px == Approx(0.0));
    REQUIRE(layoutOverview(32, -10.0).total_px == Approx(0.0));
    REQUIRE(layoutOverview(0, 800.0).total_px == Approx(0.0));
}

TEST_CASE("Overview bars sit inside their slots, keep a visible width, and have a gap",
          "[pfb_channel_view][overview]") {
    const OverviewLayout layout = layoutOverview(32, 800.0);
    REQUIRE(layout.slotLeft(0) == Approx(0.0));
    REQUIRE(layout.slotLeft(31) == Approx(31 * 25.0));
    for (int k = 0; k < 32; ++k) {
        REQUIRE(layout.barLeft(k) >= layout.slotLeft(k));
        REQUIRE(layout.barRight(k) <= layout.slotLeft(k) + layout.pitch_px);
        REQUIRE(layout.barRight(k) > layout.barLeft(k));
    }
    REQUIRE(layout.barLeft(1) > layout.barRight(0));

    // With sub-pixel slots every bar is still at least kOverviewMinBarPx wide.
    const OverviewLayout dense = layoutOverview(2048, 800.0);
    REQUIRE(dense.total_px == Approx(800.0));
    REQUIRE(dense.barLeft(2047) < dense.total_px);
    REQUIRE(dense.barRight(2047) <= dense.total_px + 1e-9);
    for (int k = 0; k < 2048; ++k) {
        REQUIRE(dense.barLeft(k) >= 0.0);
        REQUIRE(dense.barRight(k) <= dense.total_px + 1e-9);
        REQUIRE(dense.barRight(k) - dense.barLeft(k) >= kOverviewMinBarPx - 1e-9);
    }
}

TEST_CASE("Overview hit test maps a pixel to its channel and rejects pixels outside",
          "[pfb_channel_view][overview]") {
    const OverviewLayout layout = layoutOverview(32, 800.0); // pitch 25 px
    REQUIRE(channelAtPixel(0.0, layout) == 0);
    REQUIRE(channelAtPixel(24.9, layout) == 0);
    REQUIRE(channelAtPixel(25.0, layout) == 1);
    REQUIRE(channelAtPixel(799.9, layout) == 31);
    REQUIRE(channelAtPixel(800.0, layout) == -1);
    REQUIRE(channelAtPixel(-0.5, layout) == -1);
    REQUIRE(channelAtPixel(0.0, OverviewLayout{}) == -1);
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
