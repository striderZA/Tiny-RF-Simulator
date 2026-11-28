#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "pfb_channel_view.h"

using Catch::Approx;
using namespace pfb_view;

TEST_CASE("Overview layout fits all M channels when each can be at least the minimum pitch",
          "[pfb_channel_view][overview]") {
    const OverviewLayout fit = layoutOverview(32, 800.0, 6.0);
    REQUIRE(fit.channel_count == 32);
    REQUIRE(fit.pitch_px == Approx(25.0));
    REQUIRE(fit.total_px == Approx(800.0));
    REQUIRE_FALSE(fit.scrolls);

    // A modest window still fits all 32 slots without scrolling, down to the pitch floor.
    const OverviewLayout modest = layoutOverview(32, 300.0, 6.0);
    REQUIRE(modest.pitch_px == Approx(300.0 / 32.0));
    REQUIRE(modest.total_px == Approx(300.0));
    REQUIRE_FALSE(modest.scrolls);
    REQUIRE(layoutOverview(32, 32 * 6.0, 6.0).scrolls == false);
    REQUIRE(layoutOverview(32, 32 * 6.0 - 0.5, 6.0).scrolls);

    // Too many channels for the width at the minimum pitch: keep the minimum and scroll.
    const OverviewLayout wide = layoutOverview(2048, 800.0, 6.0);
    REQUIRE(wide.pitch_px == Approx(6.0));
    REQUIRE(wide.total_px == Approx(2048 * 6.0));
    REQUIRE(wide.scrolls);

    // A zero-width window cannot fit any channel and also scrolls.
    REQUIRE(layoutOverview(32, 0.0, 6.0).scrolls);
    REQUIRE(layoutOverview(0, 800.0, 6.0).total_px == Approx(0.0));
}

TEST_CASE("Overview bars sit inside their slots with a gap between neighbours",
          "[pfb_channel_view][overview]") {
    const OverviewLayout layout = layoutOverview(32, 800.0, 6.0);
    REQUIRE(layout.slotLeft(0) == Approx(0.0));
    REQUIRE(layout.slotLeft(31) == Approx(31 * 25.0));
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
    REQUIRE(channelAtPixel(0.0, OverviewLayout{}) == -1);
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

    // A layout that fits never scrolls: every channel's reveal is the scroll it was given (0).
    const OverviewLayout fit = layoutOverview(32, 300.0, 6.0);
    for (int c = 0; c < 32; ++c)
        REQUIRE(revealScrollPx(c, fit, 300.0, 0.0) == Approx(0.0));
    REQUIRE(revealScrollPx(5, layoutOverview(32, 800.0, 6.0), 800.0, 40.0) == Approx(0.0));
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
