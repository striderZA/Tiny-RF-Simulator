#include "node_graph_engine.h"
#include "phase_shifter_engine.h"
#include "spectrum.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {

constexpr double kT = 1.3806e-23 * 290.0;

Spectrum buildTestSpectrum() {
    Spectrum s;
    s.frequencies = {125e6, 250e6, 1e9};
    s.tones = {{250e6, -10.0, 40.0}};
    s.noise_W.assign(3, kT);
    s.noise_added_W.assign(3, 0.0);
    s.noise_total_W.assign(3, kT);
    s.phase_deg = {10.0, 20.0, 30.0};
    s.out_of_band = {false, true, false};
    s.fs_Hz = 5e9;
    return s;
}

} // namespace

TEST_CASE("Phase shifter: applies phase and insertion loss to tones and bins", "[phase_shifter]") {
    NodeGraphEngine graph;
    PhaseShifterEngine shifter(1, graph);
    REQUIRE(shifter.numInputPins() == 1);
    REQUIRE(shifter.numOutputPins() == 1);

    shifter.setPhase_deg(90.0);
    shifter.setInsertionLoss_dB(2.0);
    Spectrum in = buildTestSpectrum();
    in.is_complex_baseband = true;
    shifter.node().inputs[0] = &in;
    shifter.update(0.016);

    const auto &out = shifter.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    CHECK_THAT(out.tones[0].power_dBm, WithinAbs(-12.0, 1e-9));
    CHECK_THAT(out.tones[0].phase_deg, WithinAbs(130.0, 1e-9));
    REQUIRE(out.phase_deg.size() == 3);
    CHECK_THAT(out.phase_deg[0], WithinAbs(100.0, 1e-9));
    CHECK_THAT(out.phase_deg[1], WithinAbs(110.0, 1e-9));
    CHECK_THAT(out.phase_deg[2], WithinAbs(120.0, 1e-9));
    CHECK(out.out_of_band == in.out_of_band);
    CHECK(out.fs_Hz == 5e9);
    CHECK(out.is_complex_baseband);
}

TEST_CASE("Phase shifter: true time delay is linear phase versus frequency and wraps",
          "[phase_shifter][delay]") {
    NodeGraphEngine graph;
    PhaseShifterEngine shifter(1, graph);
    shifter.setPhase_deg(15.0);
    shifter.setDelay_s(1e-9);

    Spectrum in = buildTestSpectrum();
    in.phase_deg.assign(3, 0.0);
    shifter.node().inputs[0] = &in;
    shifter.update(0.016);

    const auto &out = shifter.node().outputs[0];
    REQUIRE(out.phase_deg.size() == 3);
    // 125 MHz: 15 - 45 = -30 deg. 250 MHz: 15 - 90 = -75 deg.
    // 1 GHz: 15 - 360 = -345 deg, wrapped to +15 deg.
    CHECK_THAT(out.phase_deg[0], WithinAbs(-30.0, 1e-9));
    CHECK_THAT(out.phase_deg[1], WithinAbs(-75.0, 1e-9));
    CHECK_THAT(out.phase_deg[2], WithinAbs(15.0, 1e-9));
    REQUIRE(out.tones.size() == 1);
    CHECK_THAT(out.tones[0].phase_deg, WithinAbs(40.0 - 75.0, 1e-9));
}

TEST_CASE("Phase shifter: delay uses signed frequency", "[phase_shifter][delay]") {
    NodeGraphEngine graph;
    PhaseShifterEngine shifter(1, graph);
    shifter.setPhase_deg(15.0);
    shifter.setDelay_s(1e-9);
    Spectrum in;
    in.frequencies = {-250e6, 250e6};
    in.tones = {{-250e6, -10.0, 0.0}, {250e6, -20.0, 0.0}};
    in.noise_total_W.assign(2, 0.0);
    in.phase_deg.assign(2, 0.0);
    shifter.node().inputs[0] = &in;
    shifter.update(0.016);

    const auto &out = shifter.node().outputs[0];
    REQUIRE(out.phase_deg.size() == 2);
    // Negative frequency: 15 + 90 = +105 deg (wrapped), positive: 15 - 90 = -75 deg.
    CHECK_THAT(out.phase_deg[0], WithinAbs(105.0, 1e-9));
    CHECK_THAT(out.phase_deg[1], WithinAbs(-75.0, 1e-9));
    REQUIRE(out.tones.size() == 2);
    CHECK_THAT(out.tones[0].phase_deg, WithinAbs(105.0, 1e-9));
    CHECK_THAT(out.tones[1].phase_deg, WithinAbs(-75.0, 1e-9));
}

TEST_CASE("Phase shifter: passive loss adds kT", "[phase_shifter][noise]") {
    NodeGraphEngine graph;
    PhaseShifterEngine shifter(1, graph);
    constexpr double insertion_loss_dB = 3.0;
    shifter.setInsertionLoss_dB(insertion_loss_dB);
    const double gain = std::pow(10.0, -insertion_loss_dB / 10.0);
    Spectrum in = buildTestSpectrum();
    shifter.node().inputs[0] = &in;
    shifter.update(0.016);

    const auto &out = shifter.node().outputs[0];
    for (std::size_t bin = 0; bin < 3; ++bin) {
        CHECK(out.noise_W[bin] == Catch::Approx(gain * kT).epsilon(1e-9));
        CHECK(out.noise_added_W[bin] == Catch::Approx(kT * (1.0 - gain)).epsilon(1e-9));
        CHECK(out.noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));
    }
}

TEST_CASE("Phase shifter: default settings pass the spectrum through unchanged",
          "[phase_shifter]") {
    NodeGraphEngine graph;
    PhaseShifterEngine shifter(1, graph);
    Spectrum in = buildTestSpectrum();
    shifter.node().inputs[0] = &in;
    shifter.update(0.016);

    const auto &out = shifter.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    CHECK(out.tones[0].power_dBm == in.tones[0].power_dBm);
    CHECK(out.tones[0].phase_deg == in.tones[0].phase_deg);
    CHECK(out.phase_deg == in.phase_deg);
    CHECK(out.out_of_band == in.out_of_band);
    CHECK(out.noise_W == in.noise_W);
    CHECK(out.noise_added_W == std::vector<double>(3, 0.0));
    CHECK(out.noise_total_W == in.noise_total_W);
}

TEST_CASE("Phase shifter: dirty flag, serialization, clamping, and hover summary",
          "[phase_shifter]") {
    NodeGraphEngine graph;
    PhaseShifterEngine shifter(1, graph);
    const auto defaults = shifter.serialize();
    CHECK(defaults.at("phase_deg") == 0.0);
    CHECK(defaults.at("delay_s") == 0.0);
    CHECK(defaults.at("insertion_loss_dB") == 0.0);

    shifter.deserialize({{"phase_deg", 45.0}, {"delay_s", 2.5e-9}, {"insertion_loss_dB", 1.5}});
    CHECK(shifter.phase_deg() == 45.0);
    CHECK(shifter.delay_s() == 2.5e-9);
    CHECK(shifter.insertionLoss_dB() == 1.5);
    const auto round_trip = shifter.serialize();
    shifter.deserialize(round_trip);
    CHECK(shifter.serialize() == round_trip);

    shifter.setPhase_deg(999.0);
    CHECK(shifter.phase_deg() == PhaseShifterEngine::MAX_ABS_PHASE_DEG);
    shifter.setDelay_s(-1.0);
    CHECK(shifter.delay_s() == 0.0);
    shifter.setDelay_s(1.0);
    CHECK(shifter.delay_s() == PhaseShifterEngine::MAX_DELAY_S);
    shifter.setInsertionLoss_dB(999.0);
    CHECK(shifter.insertionLoss_dB() == PhaseShifterEngine::MAX_INSERTION_LOSS_DB);

    shifter.setPhase_deg(45.0);
    shifter.setDelay_s(2.5e-9);
    shifter.setInsertionLoss_dB(1.5);
    Spectrum in = buildTestSpectrum();
    shifter.node().inputs[0] = &in;
    shifter.update(0.016);
    const uint64_t generation = shifter.node().outputs[0].generation;
    shifter.update(0.016);
    CHECK(shifter.node().outputs[0].generation == generation);
    shifter.setPhase_deg(30.0);
    shifter.update(0.016);
    CHECK(shifter.node().outputs[0].generation != generation);

    CHECK(shifter.hoverSummary().find("deg") != std::string::npos);
    CHECK(shifter.hoverSummary().find("ns") != std::string::npos);
    CHECK(shifter.hoverSummary().find("dB") != std::string::npos);
}
