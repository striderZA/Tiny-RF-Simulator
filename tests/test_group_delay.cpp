// Group-delay, phase-unwrap, and flatness math shared by the S-parameter viewer, the Network
// Analyzer, and the RF budget. A known delay line fixes the sign and scale of the derivative;
// the wrap case proves the unwrap runs before differentiating.
#include "group_delay.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <vector>

using Catch::Approx;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::vector<double> linearSweep(double start_Hz, double stop_Hz, int points) {
    std::vector<double> out;
    for (int i = 0; i < points; ++i) {
        const double t = (points > 1) ? static_cast<double>(i) / (points - 1) : 0.0;
        out.push_back(std::lerp(start_Hz, stop_Hz, t));
    }
    return out;
}

} // namespace

TEST_CASE("unwrapPhaseDeg removes 360-degree jumps and keeps a linear ramp",
          "[group_delay][phase]") {
    // A delay line's principal-value phase wraps; unwrapping must recover the ramp.
    const std::vector<double> principal = {10.0, 100.0, 170.0, -160.0, -70.0};
    const std::vector<double> unwrapped = rf_dsp::unwrapPhaseDeg(principal);
    REQUIRE(unwrapped.size() == principal.size());
    CHECK(unwrapped[0] == Approx(10.0));
    CHECK(unwrapped[1] == Approx(100.0));
    CHECK(unwrapped[2] == Approx(170.0));
    CHECK(unwrapped[3] == Approx(200.0));
    CHECK(unwrapped[4] == Approx(290.0));

    // Non-finite points pass through and do not move the running offset.
    const std::vector<double> with_gap = {170.0, kNaN, -160.0};
    const std::vector<double> gap_unwrapped = rf_dsp::unwrapPhaseDeg(with_gap);
    CHECK(std::isnan(gap_unwrapped[1]));
    CHECK(gap_unwrapped[2] == Approx(200.0));
}

TEST_CASE("groupDelaySeconds reads a known 1 ns delay line across its band",
          "[group_delay][group_delay]") {
    constexpr double kDelay_s = 1e-9;
    const std::vector<double> freqs = linearSweep(0.5e9, 2.5e9, 21);
    std::vector<double> phase;
    phase.reserve(freqs.size());
    for (double f : freqs)
        phase.push_back(-360.0 * f * kDelay_s); // principal value; wraps many times

    const std::vector<double> delay = rf_dsp::groupDelaySeconds(freqs, phase);
    REQUIRE(delay.size() == freqs.size());
    for (double tau : delay)
        CHECK(tau == Approx(kDelay_s).epsilon(1e-6));
}

TEST_CASE("groupDelaySeconds is NaN where the phase ends or is missing",
          "[group_delay][group_delay]") {
    const std::vector<double> freqs = {1e9, 2e9};
    CHECK(std::isnan(rf_dsp::groupDelaySeconds(freqs, {0.0})[0]));
    const std::vector<double> no_phase = rf_dsp::groupDelaySeconds(freqs, {0.0, kNaN});
    CHECK(std::isnan(no_phase[0]));
    CHECK(std::isnan(no_phase[1]));
    // A single point cannot be differentiated.
    const std::vector<double> one = rf_dsp::groupDelaySeconds({1e9}, {0.0});
    REQUIRE(one.size() == 1);
    CHECK(std::isnan(one[0]));
}

TEST_CASE("bandRippleDb is the peak-to-peak of the in-band values", "[group_delay][flatness]") {
    const std::vector<double> freqs = {1e9, 2e9, 3e9, 4e9};
    const std::vector<double> gain = {-1.0, -3.0, -2.0, -10.0};
    // The band covers the first three points: max -1, min -3 -> 2 dB.
    CHECK(rf_dsp::bandRippleDb(gain, freqs, 1e9, 3e9) == Approx(2.0));
    // One in-band point has no ripple.
    CHECK(std::isnan(rf_dsp::bandRippleDb(gain, freqs, 1e9, 1.5e9)));
    // Non-finite values are ignored.
    const std::vector<double> with_nan = {-1.0, kNaN, -3.0, -2.0};
    CHECK(rf_dsp::bandRippleDb(with_nan, freqs, 1e9, 4e9) == Approx(2.0));
}
