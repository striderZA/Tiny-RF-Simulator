#include "phase_noise.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

using Catch::Approx;
using namespace phase_noise;

namespace {

constexpr double kPi = 3.14159265358979323846;

Mask flatMask(double level_dBcPerHz) {
    return Mask{{MaskPoint{1.0, level_dBcPerHz}, MaskPoint{2e6, level_dBcPerHz}}};
}

} // namespace

TEST_CASE("spot noise interpolates log-linearly and clamps at the mask ends", "[phase_noise]") {
    const Mask mask{{MaskPoint{1e3, -100.0}, MaskPoint{1e4, -110.0}}};
    CHECK(spotNoise_dBcPerHz(mask, 1e3) == Approx(-100.0));
    CHECK(spotNoise_dBcPerHz(mask, 1e4) == Approx(-110.0));
    CHECK(spotNoise_dBcPerHz(mask, std::sqrt(1e3 * 1e4)) == Approx(-105.0));
    CHECK(spotNoise_dBcPerHz(mask, 10.0) == Approx(-100.0));
    CHECK(spotNoise_dBcPerHz(mask, 1e6) == Approx(-110.0));
}

TEST_CASE("a flat mask integrates to its level times the bandwidth", "[phase_noise]") {
    const Mask mask = flatMask(-100.0);
    // Band width 1e6 Hz: integral = 1e-10 * 1e6 = 1e-4.
    const double band_low = 1.0;
    const double band_high = 1000001.0;

    CHECK(integratedNoisePower_dBc(mask, band_low, band_high) == Approx(-40.0));
    CHECK(integratedPhaseRad2(mask, band_low, band_high) == Approx(2e-4));
    CHECK(integratedPhaseDegrees(mask, band_low, band_high) ==
          Approx(std::sqrt(2e-4) * 180.0 / kPi));
    CHECK(phaseNoiseLimitedSnr_dB(mask, band_low, band_high) == Approx(-10.0 * std::log10(2e-4)));

    const double expected_jitter = std::sqrt(2e-4) / (2.0 * kPi * 1e9);
    CHECK(integratedJitter_s(mask, band_low, band_high, 1e9) == Approx(expected_jitter));
}

TEST_CASE("piecewise integration follows the log-linear mask", "[phase_noise]") {
    const Mask mask{{MaskPoint{1e3, -100.0}, MaskPoint{1e4, -110.0}, MaskPoint{1e5, -115.0},
                     MaskPoint{1e6, -130.0}}};
    const double low = 2e3;
    const double high = 8e5;

    // Dense log-spaced midpoint sum of the same mask.
    constexpr int steps = 200000;
    const double log_low = std::log(low);
    const double log_high = std::log(high);
    const double dlog = (log_high - log_low) / steps;
    double linear_integral = 0.0;
    for (int i = 0; i < steps; ++i) {
        const double f1 = std::exp(log_low + i * dlog);
        const double f2 = std::exp(log_low + (i + 1) * dlog);
        const double f_mid = std::sqrt(f1 * f2);
        linear_integral += std::pow(10.0, spotNoise_dBcPerHz(mask, f_mid) / 10.0) * (f2 - f1);
    }

    CHECK(integratedNoisePower_dBc(mask, low, high) ==
          Approx(10.0 * std::log10(linear_integral)).epsilon(1e-6));
}

TEST_CASE("a -1 power-law segment integrates logarithmically", "[phase_noise]") {
    // L(1 Hz) = -100 dBc/Hz and L(1 MHz) = -160 dBc/Hz: linear power falls as 1/f.
    const Mask mask{{MaskPoint{1.0, -100.0}, MaskPoint{1e6, -160.0}}};
    const double expected = 10.0 * std::log10(1e-10 * std::log(1e4));
    CHECK(integratedNoisePower_dBc(mask, 10.0, 1e5) == Approx(expected));
}

TEST_CASE("the jitter-to-SNR helper follows the aperture-jitter limit", "[phase_noise]") {
    const double expected = -20.0 * std::log10(2.0 * kPi * 1e9 * 1e-12);
    CHECK(jitterLimitedSnr_dB(1e9, 1e-12) == Approx(expected));
    CHECK(jitterLimitedSnr_dB(2e9, 1e-12) ==
          Approx(jitterLimitedSnr_dB(1e9, 1e-12) - 20.0 * std::log10(2.0)));

    CHECK(std::isinf(jitterLimitedSnr_dB(0.0, 1e-12)));
    CHECK(std::isinf(jitterLimitedSnr_dB(1e9, 0.0)));
}

TEST_CASE("mask validation refuses unusable points", "[phase_noise]") {
    std::string error;

    Mask empty;
    CHECK_FALSE(empty.valid(&error));
    CHECK_FALSE(error.empty());

    error.clear();
    Mask zero_offset{{MaskPoint{0.0, -100.0}}};
    CHECK_FALSE(zero_offset.valid(&error));
    CHECK_FALSE(error.empty());

    error.clear();
    Mask negative_offset{{MaskPoint{-1.0, -100.0}}};
    CHECK_FALSE(negative_offset.valid(&error));

    error.clear();
    Mask nan_offset{{MaskPoint{std::numeric_limits<double>::quiet_NaN(), -100.0}}};
    CHECK_FALSE(nan_offset.valid(&error));

    error.clear();
    Mask nan_level{{MaskPoint{1e3, std::numeric_limits<double>::quiet_NaN()}}};
    CHECK_FALSE(nan_level.valid(&error));

    error.clear();
    Mask duplicate{{MaskPoint{1e3, -100.0}, MaskPoint{1e3, -110.0}}};
    CHECK_FALSE(duplicate.valid(&error));

    Mask sorted{{MaskPoint{1e3, -100.0}, MaskPoint{1e4, -110.0}}};
    Mask unsorted{{MaskPoint{1e4, -110.0}, MaskPoint{1e3, -100.0}}};
    CHECK(unsorted.valid());
    CHECK(spotNoise_dBcPerHz(unsorted, std::sqrt(1e3 * 1e4)) ==
          Approx(spotNoise_dBcPerHz(sorted, std::sqrt(1e3 * 1e4))));
}
