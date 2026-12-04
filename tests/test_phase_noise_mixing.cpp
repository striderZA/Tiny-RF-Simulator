#include "phase_noise_mixing.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <vector>

using Catch::Approx;
using namespace phase_noise;

namespace {

constexpr double kPi = 3.14159265358979323846;

Mask flatMask(double level_dBcPerHz) {
    return Mask{{MaskPoint{1.0, level_dBcPerHz}, MaskPoint{2e6, level_dBcPerHz}}};
}

} // namespace

TEST_CASE("reciprocal mixing converts one blocker through its offset", "[phase_noise]") {
    const Mask mask = flatMask(-100.0);
    const std::vector<Blocker> blockers{{1e6, -20.0}};
    const auto result = reciprocalMixing(mask, blockers, 1e6);

    REQUIRE(result.has_blockers);
    // -20 dBm + -100 dBc/Hz + 10*log10(1e6) = -60 dBm.
    CHECK(result.noise_dBm == Approx(-60.0));
    REQUIRE(result.contributions.size() == 1);
    CHECK(result.contributions[0].offset_Hz == Approx(1e6));
    CHECK(result.contributions[0].level_dBm == Approx(-20.0));
    CHECK(result.contributions[0].phase_noise_dBcPerHz == Approx(-100.0));
    CHECK(result.contributions[0].noise_dBm == Approx(-60.0));
}

TEST_CASE("no blocker reports no reciprocal contribution", "[phase_noise]") {
    const Mask mask = flatMask(-100.0);
    const auto result = reciprocalMixing(mask, {}, 1e6);
    CHECK_FALSE(result.has_blockers);
    CHECK(std::isnan(result.noise_dBm));
    CHECK(result.contributions.empty());
}

TEST_CASE("blockers sum in linear power", "[phase_noise]") {
    const Mask mask{{MaskPoint{1e5, -100.0}, MaskPoint{1e6, -120.0}}};
    const std::vector<Blocker> blockers{{1e5, -10.0}, {1e6, -10.0}};
    const auto result = reciprocalMixing(mask, blockers, 1e6);

    REQUIRE(result.has_blockers);
    REQUIRE(result.contributions.size() == 2);
    CHECK(result.contributions[0].noise_dBm == Approx(-50.0));
    CHECK(result.contributions[1].noise_dBm == Approx(-70.0));
    CHECK(result.noise_dBm == Approx(10.0 * std::log10(1e-5 + 1e-7)));
}

TEST_CASE("a blocker outside the mask uses the clamped endpoint level", "[phase_noise]") {
    const Mask mask{{MaskPoint{1e3, -100.0}, MaskPoint{1e4, -110.0}}};
    const std::vector<Blocker> below{{1.0, -10.0}};
    const std::vector<Blocker> above{{1e6, -10.0}};

    CHECK(reciprocalMixing(mask, below, 1e6).contributions[0].phase_noise_dBcPerHz ==
          Approx(-100.0));
    CHECK(reciprocalMixing(mask, above, 1e6).contributions[0].phase_noise_dBcPerHz ==
          Approx(-110.0));
}

TEST_CASE("evaluate carries the flat-mask acceptance values", "[phase_noise]") {
    PhaseNoiseInputs inputs;
    inputs.mask = flatMask(-100.0);
    inputs.blockers = {{1e6, -20.0}};
    inputs.carrier_Hz = 1e9;
    inputs.channel_bandwidth_Hz = 1e6;
    inputs.integration_low_Hz = 1.0;
    inputs.integration_high_Hz = 1000001.0;
    inputs.spot_offset_Hz = 1e6;

    const auto result = evaluate(inputs);
    REQUIRE(result.valid);
    CHECK(result.error.empty());
    CHECK(result.carrier_Hz == Approx(1e9));
    CHECK(result.channel_bandwidth_Hz == Approx(1e6));
    CHECK(result.spot_dBcPerHz == Approx(-100.0));
    CHECK(result.integrated_noise_dBc == Approx(-40.0));
    CHECK(result.integrated_phase_deg == Approx(std::sqrt(2e-4) * 180.0 / kPi));
    CHECK(result.jitter_s == Approx(std::sqrt(2e-4) / (2.0 * kPi * 1e9)));
    CHECK(result.snr_dB == Approx(-10.0 * std::log10(2e-4)));
    CHECK(result.reciprocal.noise_dBm == Approx(-60.0));
}

TEST_CASE("evaluate refuses unusable inputs", "[phase_noise]") {
    PhaseNoiseInputs good;
    good.mask = flatMask(-100.0);
    good.carrier_Hz = 1e9;
    good.channel_bandwidth_Hz = 1e6;
    good.integration_low_Hz = 1e3;
    good.integration_high_Hz = 1e6;
    good.spot_offset_Hz = 1e5;
    REQUIRE(evaluate(good).valid);

    const auto refuses = [](const PhaseNoiseInputs &inputs) {
        const auto result = evaluate(inputs);
        CHECK_FALSE(result.valid);
        CHECK_FALSE(result.error.empty());
    };

    auto bad = good;
    bad.mask.points.clear();
    refuses(bad);

    bad = good;
    bad.carrier_Hz = 0.0;
    refuses(bad);

    bad = good;
    bad.channel_bandwidth_Hz = 0.0;
    refuses(bad);

    bad = good;
    bad.integration_low_Hz = 0.0;
    refuses(bad);

    bad = good;
    bad.integration_low_Hz = 1e6;
    bad.integration_high_Hz = 1e3;
    refuses(bad);

    bad = good;
    bad.integration_high_Hz = bad.integration_low_Hz;
    refuses(bad);

    bad = good;
    bad.spot_offset_Hz = 0.0;
    refuses(bad);

    bad = good;
    bad.blockers = {{0.0, -20.0}};
    refuses(bad);
}

TEST_CASE("the default phase-noise inputs evaluate", "[phase_noise]") {
    const auto inputs = defaultPhaseNoiseInputs();
    CHECK(inputs.mask.valid());
    const auto result = evaluate(inputs);
    REQUIRE(result.valid);
    CHECK_FALSE(result.reciprocal.has_blockers);
    CHECK(std::isfinite(result.jitter_s));
    CHECK(std::isfinite(result.snr_dB));
}
