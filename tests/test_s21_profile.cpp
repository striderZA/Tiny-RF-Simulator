// S21 gain-profile component tests: installGainProfile + S21ProfileEngine.
#include "node_graph_engine.h"
#include "s21_profile_engine.h"
#include "s_parameter_data.h"
#include "spectrum.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

using Catch::Approx;

TEST_CASE("installGainProfile loads a 2-port response with S21 = gain", "[s21_profile]") {
    SParameterData data;
    REQUIRE(data.installGainProfile({1e9, 2e9, 3e9}, {0.5, 1.0, 2.0}));
    REQUIRE(data.loaded());
    REQUIRE(data.numPorts() == 2);

    // At points: exact linear magnitudes, zero phase.
    const auto s21_lo = data.interpolate(1e9, 2);
    REQUIRE(s21_lo.real() == Approx(0.5).margin(1e-12));
    REQUIRE(s21_lo.imag() == Approx(0.0).margin(1e-12));

    // Between points: linear in magnitude (MA convention).
    const auto mid = data.interpolate(1.5e9, 2);
    REQUIRE(std::abs(mid) == Approx(0.75).margin(1e-12));

    // Beyond the band: nearest edge value held.
    REQUIRE(std::abs(data.interpolate(0.5e9, 2)) == Approx(0.5).margin(1e-12));
    REQUIRE(std::abs(data.interpolate(4e9, 2)) == Approx(2.0).margin(1e-12));

    // Reflection/leakage terms are zero: ideal pass-through.
    const auto s11 = data.interpolate(2e9, 0);
    REQUIRE(std::abs(s11) == Approx(0.0).margin(1e-15));
    const auto s12 = data.interpolate(2e9, 1);
    REQUIRE(std::abs(s12) == Approx(0.0).margin(1e-15));
    const auto s22 = data.interpolate(2e9, 3);
    REQUIRE(std::abs(s22) == Approx(0.0).margin(1e-15));

    // In-band check matches the table band.
    REQUIRE(data.inBand(1e9));
    REQUIRE_FALSE(data.inBand(0.5e9));
}

TEST_CASE("installGainProfile refuses malformed input", "[s21_profile]") {
    SParameterData data;
    CHECK_FALSE(data.installGainProfile({1e9, 2e9}, {1.0}));
    CHECK_FALSE(data.installGainProfile({}, {}));
    CHECK_FALSE(data.installGainProfile({1e9, std::nan("")}, {1.0, 2.0}));
    CHECK_FALSE(data.installGainProfile({1e9, 2e9}, {1.0, std::nan("")}));
    CHECK_FALSE(data.loaded());
    // A refused install leaves a previous table intact.
    REQUIRE(data.installGainProfile({1e9}, {1.0}));
    CHECK_FALSE(data.installGainProfile({1e9, 2e9}, {1.0}));
    REQUIRE(data.numPorts() == 2);
    REQUIRE(std::abs(data.interpolate(1e9, 2)) == Approx(1.0));
}

namespace {

Spectrum buildTestSpectrum() {
    Spectrum s;
    s.frequencies = {1e9, 2e9, 3e9};
    s.tones = {{1e9, -10.0, 0.0}, {2e9, -20.0, 0.0}, {3e9, -30.0, 0.0}};
    s.noise_W.assign(3, 1e-21);
    s.noise_added_W.assign(3, 0.0);
    s.noise_total_W.assign(3, 1e-21);
    s.phase_deg.assign(3, 0.0);
    s.fs_Hz = 1e9;
    return s;
}

} // namespace

// --- S21ProfileEngine ---

namespace {
// A 3-point PCB-path-like table: insertion loss vs frequency, dB.
void setPcbProfile(S21ProfileEngine &engine) {
    // 0.05 dB flat-ish loss curve rising with frequency.
    engine.setPoints({1e9, 5e9, 10e9}, {-0.02, -0.10, -0.25});
}
} // namespace
