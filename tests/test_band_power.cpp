#include "band_power.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

// Shared band-power helper: integrates a Spectrum's stored tones (coherent groups) and
// noise density over an inclusive band. It is the one true-power path used by the analyzer
// channel-power/OBW measurements and the test-flow band metrics, so it must not depend on
// the displayed RBW normalization.

namespace {

constexpr double kMHz = 1.0e6;
constexpr double kTone_W = 1.0e-4; // -10 dBm
constexpr double kDensity = 1.0e-15;

// A uniform spectrum with a flat noise density and no tones.
Spectrum uniformSpectrum(double start_Hz, double step_Hz, size_t n, double density = 0.0) {
    Spectrum spec;
    spec.frequencies.resize(n);
    for (size_t i = 0; i < n; ++i)
        spec.frequencies[i] = start_Hz + static_cast<double>(i) * step_Hz;
    spec.noise_W.assign(n, 0.0);
    spec.noise_added_W.assign(n, 0.0);
    spec.noise_total_W.assign(n, density);
    spec.phase_deg.assign(n, 0.0);
    return spec;
}

} // namespace

TEST_CASE("band power integrates a tone and the noise density inside the band") {
    Spectrum spec = uniformSpectrum(0.0, kMHz, 101, kDensity);
    spec.tones.push_back({10.0 * kMHz, -10.0, 0.0, false});

    const rf_power::Band band{true, 8.0 * kMHz, 12.0 * kMHz};
    const rf_power::BandPower power = rf_power::bandPower(spec, band);

    REQUIRE(power.valid);
    CHECK(power.error == rf_power::BandPower::Error::None);
    REQUIRE(power.has_tone);
    // Five bin centres: 8, 9, 10, 11, 12 MHz.
    CHECK(power.tone_W == Catch::Approx(kTone_W).epsilon(1e-9));
    CHECK(power.noise_W == Catch::Approx(kDensity * kMHz * 5.0));
    CHECK(power.total_W == Catch::Approx(kTone_W + kDensity * kMHz * 5.0).epsilon(1e-9));
    CHECK(power.peak_tone_W == Catch::Approx(kTone_W).epsilon(1e-9));
}

TEST_CASE("band noise power scales with the band width") {
    Spectrum spec = uniformSpectrum(0.0, kMHz, 101, kDensity);
    // 10 bins (10..19 MHz) against 30 bins (10..39 MHz).
    const auto narrow = rf_power::bandPower(spec, {true, 10.0 * kMHz, 19.0 * kMHz});
    const auto wide = rf_power::bandPower(spec, {true, 10.0 * kMHz, 39.0 * kMHz});
    REQUIRE(narrow.valid);
    REQUIRE(wide.valid);
    CHECK(wide.noise_W == Catch::Approx(3.0 * narrow.noise_W).epsilon(1e-9));
    CHECK_FALSE(narrow.has_tone);
    CHECK(narrow.tone_W == 0.0);
}

TEST_CASE("a band that excludes the tone returns only noise") {
    Spectrum spec = uniformSpectrum(0.0, kMHz, 101, kDensity);
    spec.tones.push_back({10.0 * kMHz, -10.0, 0.0, false});

    const auto power = rf_power::bandPower(spec, {true, 50.0 * kMHz, 60.0 * kMHz});
    REQUIRE(power.valid);
    CHECK_FALSE(power.has_tone);
    CHECK(power.tone_W == 0.0);
    CHECK(power.noise_W == Catch::Approx(kDensity * kMHz * 11.0));
}

TEST_CASE("an unavailable band covers the whole grid") {
    Spectrum spec = uniformSpectrum(0.0, kMHz, 11, kDensity);
    spec.tones.push_back({10.0 * kMHz, -10.0, 0.0, false});

    const auto power = rf_power::bandPower(spec, {});
    REQUIRE(power.valid);
    REQUIRE(power.has_tone);
    CHECK(power.tone_W == Catch::Approx(kTone_W).epsilon(1e-9));
    CHECK(power.noise_W == Catch::Approx(kDensity * kMHz * 11.0));
}

TEST_CASE("coherent copies at one frequency add as phasors") {
    Spectrum in_phase = uniformSpectrum(0.0, kMHz, 11);
    in_phase.tones.push_back({5.0 * kMHz, -10.0, 0.0, false});
    in_phase.tones.push_back({5.0 * kMHz, -10.0, 0.0, false});
    const auto sum = rf_power::bandPower(in_phase, {true, 4.0 * kMHz, 6.0 * kMHz});
    REQUIRE(sum.valid);
    CHECK(sum.tone_W == Catch::Approx(4.0 * kTone_W).epsilon(1e-9));
    CHECK(sum.peak_tone_W == Catch::Approx(4.0 * kTone_W).epsilon(1e-9));

    Spectrum opposite = in_phase;
    opposite.tones[1].phase_deg = 180.0;
    const auto cancel = rf_power::bandPower(opposite, {true, 4.0 * kMHz, 6.0 * kMHz});
    REQUIRE(cancel.valid);
    // A cancelled group still counts as a tone in the band, but carries no power.
    REQUIRE(cancel.has_tone);
    CHECK(cancel.tone_W == Catch::Approx(0.0).margin(1e-18));
}

TEST_CASE("malformed spectra read as invalid") {
    SECTION("non-uniform grid") {
        Spectrum spec = uniformSpectrum(0.0, kMHz, 5);
        spec.frequencies[3] += 0.5 * kMHz;
        const auto power = rf_power::bandPower(spec, {});
        CHECK_FALSE(power.valid);
        CHECK(power.error == rf_power::BandPower::Error::InvalidGrid);
    }
    SECTION("noise array does not match the grid") {
        Spectrum spec = uniformSpectrum(0.0, kMHz, 5, kDensity);
        spec.noise_total_W.pop_back();
        const auto power = rf_power::bandPower(spec, {});
        CHECK_FALSE(power.valid);
        CHECK(power.error == rf_power::BandPower::Error::InvalidNoise);
    }
    SECTION("negative noise density") {
        Spectrum spec = uniformSpectrum(0.0, kMHz, 5, kDensity);
        spec.noise_total_W[2] = -kDensity;
        const auto power = rf_power::bandPower(spec, {});
        CHECK_FALSE(power.valid);
        CHECK(power.error == rf_power::BandPower::Error::InvalidNoise);
    }
    SECTION("non-finite tone") {
        Spectrum spec = uniformSpectrum(0.0, kMHz, 5);
        spec.tones.push_back({0.0, std::nan(""), 0.0, false});
        const auto power = rf_power::bandPower(spec, {});
        CHECK_FALSE(power.valid);
        CHECK(power.error == rf_power::BandPower::Error::InvalidTone);
    }
}

TEST_CASE("a single-bin grid is not a usable band grid") {
    Spectrum spec;
    spec.frequencies = {0.0};
    spec.noise_total_W = {kDensity};
    spec.noise_W = {0.0};
    spec.noise_added_W = {0.0};
    CHECK_FALSE(rf_power::bandPower(spec, {}).valid);
}

TEST_CASE("validFrequencyGrid rejects a one-bin or descending grid") {
    CHECK(rf_power::validFrequencyGrid({0.0, 1.0, 2.0}));
    CHECK_FALSE(rf_power::validFrequencyGrid({0.0}));
    CHECK_FALSE(rf_power::validFrequencyGrid({0.0, 2.0, 1.0}));
    CHECK_FALSE(rf_power::validFrequencyGrid({0.0, 1.0, 2.5}));
}
