// AntennaEngine: 1-in/1-out transducer applying its effective gain
// (gain_dBi - feed_loss_dB) to every tone and noise bin. The antenna adds no
// noise of its own — a deliberate, documented simplification (TRS-71 §6):
// kT(1-gain) is unphysical for a gain element that does not receive a field,
// and sky/ground noise enters later with the RF-environment feature.
#include "antenna_engine.h"
#include "node_graph_engine.h"
#include "spectrum.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>

using Catch::Matchers::WithinAbs;

namespace {
constexpr double kT = 1.3806e-23 * 290.0;

Spectrum buildTestSpectrum() {
    Spectrum s;
    s.frequencies = {1e9, 2e9, 3e9};
    s.tones = {{1e9, -10.0, 0.0}, {2e9, -20.0, 45.0}, {3e9, -30.0, 90.0}};
    s.noise_W.assign(3, 1e-21);
    s.noise_added_W.assign(3, 0.0);
    s.noise_total_W.assign(3, 1e-21);
    s.phase_deg.assign(3, 0.0);
    s.fs_Hz = 1e9;
    return s;
}
} // namespace

TEST_CASE("Antenna: applies effective gain to every tone (EIRP per tone)", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0);

    Spectrum in = buildTestSpectrum();
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    REQUIRE(out.tones.size() == 3);
    REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-10.0 + 10.0, 1e-9));
    REQUIRE_THAT(out.tones[1].power_dBm, WithinAbs(-20.0 + 10.0, 1e-9));
    REQUIRE_THAT(out.tones[2].power_dBm, WithinAbs(-30.0 + 10.0, 1e-9));
    // Phase passes through unchanged.
    REQUIRE_THAT(out.tones[1].phase_deg, WithinAbs(45.0, 1e-9));
}

TEST_CASE("Antenna: zero default gain passes tones through unchanged", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);

    Spectrum in = buildTestSpectrum();
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    REQUIRE(out.tones.size() == 3);
    REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-10.0, 1e-9));
}

TEST_CASE("Antenna: scales input noise by the gain and adds none of its own", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(10.0); // G = 10 linear

    Spectrum in = buildTestSpectrum();
    in.noise_total_W.assign(3, kT);
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    for (size_t i = 0; i < 3; ++i) {
        // Pure gain on whatever the chain feeds it: G·n_in, and noise_added_W
        // stays zero — the deliberate no-added-noise simplification.
        REQUIRE(out.noise_W[i] == Catch::Approx(10.0 * kT).margin(1e-30));
        REQUIRE(out.noise_added_W[i] == Catch::Approx(0.0).margin(1e-30));
        REQUIRE(out.noise_total_W[i] == Catch::Approx(10.0 * kT).margin(1e-30));
    }
}

TEST_CASE("Antenna: negative effective gain attenuates tones and noise", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(0.0);
    antenna.setFeedLoss_dB(3.0); // G_eff = -3 dB

    Spectrum in = buildTestSpectrum();
    in.noise_total_W.assign(3, kT);
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    const double g = std::pow(10.0, -3.0 / 10.0);
    REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-13.0, 1e-9));
    REQUIRE(out.noise_total_W[0] == Catch::Approx(g * kT).margin(1e-30));
    REQUIRE(out.noise_added_W[0] == Catch::Approx(0.0).margin(1e-30));
}

TEST_CASE("Antenna: propagates the input grid, domain flags, and out-of-band marks", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(6.0);

    Spectrum in = buildTestSpectrum();
    in.is_complex_baseband = true;
    in.out_of_band.assign(3, true);
    in.phase_deg.assign(3, 12.0);
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    REQUIRE(out.frequencies.size() == 3);
    REQUIRE(out.frequencies[2] == Catch::Approx(3e9));
    REQUIRE(out.is_complex_baseband);
    REQUIRE(out.fs_Hz == Catch::Approx(1e9));
    REQUIRE(out.out_of_band.size() == 3);
    REQUIRE(out.out_of_band[0]);
    REQUIRE_THAT(out.phase_deg[0], WithinAbs(12.0, 1e-9));
}

TEST_CASE("Antenna: with no input keeps a default grid and an empty output", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    REQUIRE(out.tones.empty());
    REQUIRE(out.frequencies.size() >= 2);
    REQUIRE((out.noise_added_W.empty() || out.noise_added_W[0] == 0.0));
}

TEST_CASE("Antenna: state round-trips through serialize/deserialize", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(15.5);
    antenna.setFeedLoss_dB(0.7);
    antenna.setPolarization("RHCP");

    const auto saved = antenna.serialize();

    AntennaEngine restored(2, graph);
    restored.deserialize(saved);
    REQUIRE(restored.gain_dBi() == Catch::Approx(15.5));
    REQUIRE(restored.feedLoss_dB() == Catch::Approx(0.7));
    REQUIRE(restored.polarization() == "RHCP");
    REQUIRE(restored.type_name() == "antenna");
}

TEST_CASE("Antenna: missing state keys deserialize to the defaults", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(20.0);
    antenna.deserialize(nlohmann::json::object());
    REQUIRE(antenna.gain_dBi() == Catch::Approx(0.0));
    REQUIRE(antenna.feedLoss_dB() == Catch::Approx(0.0));
    REQUIRE(antenna.polarization().empty());
}

TEST_CASE("Antenna: hover summary names the effective gain", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0);
    REQUIRE(antenna.hoverSummary().find("10") != std::string::npos);
}
