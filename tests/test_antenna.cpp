// AntennaEngine: 1-in/1-out transducer. TX applies its effective gain
// (gain_dBi - feed_loss_dB) to every tone and noise bin and adds no noise. RX
// treats its input as EIRP, applies receive gain less polarization mismatch and
// path loss, and injects a uniform k*T_ant density (0 K by default).
#include "antenna_engine.h"
#include "node_graph_engine.h"
#include "spectrum.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <limits>
#include <numbers>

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

TEST_CASE("Antenna: output tone powers are EIRP per tone, no noise added", "[antenna]") {
    // The central claim (TRS-71 item 6): the output Spectrum is a normal
    // conducted-format Spectrum whose tone power is that tone's EIRP
    // (input power + G_eff), and the engine adds no noise of its own.
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(13.0);
    antenna.setFeedLoss_dB(1.0); // G_eff = 12 dB

    Spectrum in = buildTestSpectrum();
    in.noise_total_W.assign(3, kT);
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    const double g_linear = std::pow(10.0, 12.0 / 10.0);
    for (size_t i = 0; i < out.tones.size(); ++i) {
        // EIRP per tone: input + G_eff, tone by tone.
        REQUIRE_THAT(out.tones[i].power_dBm, WithinAbs(in.tones[i].power_dBm + 12.0, 1e-9));
        // No added noise on any bin: the antenna contributes nothing of its own.
        REQUIRE(out.noise_added_W[i] == Catch::Approx(0.0).margin(1e-30));
        // The output noise is exactly the input noise scaled by the gain.
        REQUIRE(out.noise_W[i] == Catch::Approx(g_linear * kT).margin(1e-30));
        REQUIRE(out.noise_total_W[i] == Catch::Approx(g_linear * kT).margin(1e-30));
    }
    // The engine's own EIRP readout agrees with the strongest output tone.
    REQUIRE_THAT(antenna.eirp_dBm(), WithinAbs(out.tones[0].power_dBm, 1e-9));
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

TEST_CASE("Antenna RX readouts pair path loss with the strongest input tone", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    antenna.setGain_dBi(10.0);
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::FreeSpace));
    REQUIRE(antenna.setDistance_m(1.0));
    Spectrum in = buildTestSpectrum();
    in.tones = {{1e8, -10.0, 0.0}, {1e9, -5.0, 0.0}};
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const double input_peak_Hz = antenna.strongestToneFrequency_Hz();
    const double high_tone_loss = antenna.pathLoss_dB(1e9);
    REQUIRE(input_peak_Hz == 1e9);
    REQUIRE(antenna.node().outputs[0].tones[0].power_dBm >
            antenna.node().outputs[0].tones[1].power_dBm);
    const std::string summary = antenna.hoverSummary();
    REQUIRE(summary.find("Path loss 32.45 dB at 1e+09 Hz") != std::string::npos);
    REQUIRE(summary.find("Received at input peak -27.45 dBm") != std::string::npos);
    REQUIRE_THAT(antenna.node().outputs[0].tones[1].power_dBm,
                 WithinAbs(-5.0 + 10.0 - high_tone_loss, 1e-9));
}

TEST_CASE("Antenna RX hover summary reports effective gain and path loss at input tone",
          "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0);
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::ExplicitDb));
    REQUIRE(antenna.setPathLoss_dB(3.0));
    Spectrum in = buildTestSpectrum();
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const std::string summary = antenna.hoverSummary();
    REQUIRE(summary.find("Effective gain 10.00 dB") != std::string::npos);
    REQUIRE(summary.find("Path loss 3.00 dB at 1e+09 Hz") != std::string::npos);
    REQUIRE(summary.find("Received at input peak -3.00 dBm") != std::string::npos);
    REQUIRE(summary.find("EIRP:") == std::string::npos);
    REQUIRE(summary.find("S_boresight") == std::string::npos);
}

TEST_CASE("Antenna: hover summary names the effective gain", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0);
    REQUIRE(antenna.hoverSummary().find("10") != std::string::npos);
}

TEST_CASE("Antenna: readout reports P_in, EIRP, and boresight density", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0); // G_eff = 10 dB
    REQUIRE(std::isnan(antenna.portPower_dBm()));
    REQUIRE(std::isnan(antenna.eirp_dBm()));
    REQUIRE(std::isnan(antenna.boresightDensityAtReference()));
    // Without an input tone the hover falls back: the radiated part reads "--".
    REQUIRE(antenna.hoverSummary().find("S_boresight: --") != std::string::npos);

    Spectrum in = buildTestSpectrum(); // strongest tone -10 dBm at 1 GHz
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    REQUIRE_THAT(antenna.portPower_dBm(), WithinAbs(-10.0, 1e-9));
    REQUIRE_THAT(antenna.eirp_dBm(), WithinAbs(0.0, 1e-9)); // -10 + 10
    // EIRP 0 dBm = 1 mW over the isotropic sphere at R: S = 1e-3/(4π·R²) W/m²;
    // R defaults to 100 m.
    REQUIRE_THAT(antenna.boresightDensityAtReference(),
                 WithinAbs(1e-3 / (4.0 * std::numbers::pi * 100.0 * 100.0), 1e-15));
    // Hover summary carries the readout but no density ever enters the Spectrum bins.
    REQUIRE(antenna.hoverSummary().find("EIRP") != std::string::npos);
    REQUIRE(antenna.hoverSummary().find("S_boresight") != std::string::npos);
    REQUIRE(antenna.hoverSummary().find("W/m2") != std::string::npos);
    // EIRP 0 dBm = 1 mW -> S = 1e-3/(4π·100²) ≈ 7.96e-9 W/m² = -80.99 dBW/m².
    REQUIRE(antenna.hoverSummary().find("-80.99") != std::string::npos);
    const auto &out = antenna.node().outputs[0];
    for (double added : out.noise_added_W)
        REQUIRE(added == 0.0);
}

TEST_CASE("Antenna: reference distance edits and round-trips", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.referenceDistance_m() == Catch::Approx(100.0));
    antenna.setReferenceDistance_m(250.0);
    REQUIRE(antenna.referenceDistance_m() == Catch::Approx(250.0));

    AntennaEngine restored(2, graph);
    restored.deserialize(antenna.serialize());
    REQUIRE(restored.referenceDistance_m() == Catch::Approx(250.0));

    // A project saved before the field existed keeps the default.
    AntennaEngine legacy(3, graph);
    legacy.deserialize(nlohmann::json::object());
    REQUIRE(legacy.referenceDistance_m() == Catch::Approx(100.0));
}

TEST_CASE("Antenna: density halves when the reference distance doubles", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setReferenceDistance_m(100.0);
    Spectrum in = buildTestSpectrum();
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);
    const double s_100 = antenna.boresightDensityAtReference();
    antenna.setReferenceDistance_m(200.0);
    REQUIRE_THAT(antenna.boresightDensityAtReference(), WithinAbs(s_100 / 4.0, 1e-18));
}

TEST_CASE("Antenna: a non-finite reference distance leaves the density unavailable", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0); // G_eff = 10 dB
    antenna.setReferenceDistance_m(std::numeric_limits<double>::infinity());
    Spectrum in = buildTestSpectrum();
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    // P_in and EIRP stay finite; the density does not: the hover falls back to "--"
    // and never prints a W/m2 figure for an unphysical reference distance.
    REQUIRE_THAT(antenna.portPower_dBm(), WithinAbs(-10.0, 1e-9));
    REQUIRE_THAT(antenna.eirp_dBm(), WithinAbs(0.0, 1e-9));
    REQUIRE(std::isnan(antenna.boresightDensityAtReference()));
    const std::string summary = antenna.hoverSummary();
    REQUIRE(summary.find("S_boresight: --") != std::string::npos);
    REQUIRE(summary.find("W/m2") == std::string::npos);
}

TEST_CASE("Antenna: output pin label says radiated (isotropic-equiv.)", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.kOutputPinLabel == "radiated (isotropic-equiv.)");
    for (const auto &node : graph.nodes()) {
        if (node.node_id != antenna.graphNodeId())
            continue;
        REQUIRE(node.output_labels.size() == 1);
        REQUIRE(node.output_labels[0] == "radiated (isotropic-equiv.)");
    }
}
TEST_CASE("Antenna RX output pin label describes received circuit-side power", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    REQUIRE(std::isnan(antenna.eirp_dBm()));
    for (const auto &node : graph.nodes()) {
        if (node.node_id != antenna.graphNodeId())
            continue;
        REQUIRE(node.input_labels.size() == 1);
        REQUIRE(node.input_labels[0] == "EIRP source");
        REQUIRE(node.output_labels.size() == 1);
        REQUIRE(node.output_labels[0] == "received (circuit-side)");
    }
}
TEST_CASE("Antenna RX applies explicit path loss per tone and noise bin", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    antenna.setGain_dBi(10.0);
    antenna.setFeedLoss_dB(1.0);
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::ExplicitDb));
    REQUIRE(antenna.setPathLoss_dB(3.0));

    Spectrum in = buildTestSpectrum();
    in.noise_total_W.assign(3, 1e-12);
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-4.0, 1e-9));
    REQUIRE_THAT(out.tones[1].power_dBm, WithinAbs(-14.0, 1e-9));
    REQUIRE_THAT(out.noise_total_W[0], WithinAbs(std::pow(10.0, 6.0 / 10.0) * 1e-12, 1e-24));
    REQUIRE(out.noise_added_W[0] == 0.0);
}

TEST_CASE("Antenna RX derives free-space loss per positive tone frequency", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::FreeSpace));
    REQUIRE(antenna.setDistance_m(10.0));
    const double l1 = 20.0 * std::log10(4.0 * std::numbers::pi * 10.0 * 1e9 / 299792458.0);
    const double l2 = 20.0 * std::log10(4.0 * std::numbers::pi * 10.0 * 2e9 / 299792458.0);
    REQUIRE_THAT(antenna.pathLoss_dB(1e9), WithinAbs(l1, 1e-12));
    REQUIRE_THAT(antenna.pathLoss_dB(2e9), WithinAbs(l2, 1e-12));

    Spectrum in = buildTestSpectrum();
    in.tones = {{1e9, 0.0, 0.0}, {2e9, 0.0, 0.0}};
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);
    REQUIRE_THAT(antenna.node().outputs[0].tones[0].power_dBm, WithinAbs(-l1, 1e-9));
    REQUIRE_THAT(antenna.node().outputs[0].tones[1].power_dBm, WithinAbs(-l2, 1e-9));
}

TEST_CASE("Antenna rejects invalid path-loss inputs and silences invalid RX frequencies",
          "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE_FALSE(antenna.setDistance_m(0.0));
    REQUIRE_FALSE(antenna.setDistance_m(-1.0));
    REQUIRE_FALSE(antenna.setDistance_m(std::numeric_limits<double>::quiet_NaN()));
    REQUIRE_FALSE(antenna.setDistance_m(std::numeric_limits<double>::infinity()));
    REQUIRE_FALSE(antenna.setPathLoss_dB(-1.0));
    REQUIRE_FALSE(antenna.setPathLoss_dB(std::numeric_limits<double>::quiet_NaN()));
    REQUIRE_FALSE(antenna.setPathLoss_dB(std::numeric_limits<double>::infinity()));
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::FreeSpace));
    REQUIRE(antenna.setDistance_m(1.0));
    REQUIRE(std::isinf(antenna.pathLoss_dB(0.0)));
    REQUIRE(std::isinf(antenna.pathLoss_dB(-1.0)));
    REQUIRE(std::isinf(antenna.pathLoss_dB(std::numeric_limits<double>::quiet_NaN())));
    REQUIRE(std::isinf(antenna.pathLoss_dB(std::numeric_limits<double>::infinity())));

    Spectrum in = buildTestSpectrum();
    in.frequencies[0] = 0.0;
    in.noise_total_W.assign(3, 1e-12);
    in.tones = {{0.0, 0.0, 0.0}};
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);
    REQUIRE(antenna.node().outputs[0].tones[0].power_dBm ==
            -std::numeric_limits<double>::infinity());
    REQUIRE(antenna.node().outputs[0].noise_total_W[0] == 0.0);
}

TEST_CASE("Antenna deserialization rejects invalid RX path-loss state", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.deserialize(
        {{"role", 1}, {"path_loss_mode", 2}, {"path_loss_dB", -4.0}, {"distance_m", 0.0}});
    REQUIRE(antenna.role() == AntennaEngine::Role::Rx);
    REQUIRE(antenna.pathLossMode() == AntennaEngine::PathLossMode::FreeSpace);
    REQUIRE(antenna.pathLoss_dB() == Catch::Approx(0.0));
    REQUIRE(antenna.distance_m() == Catch::Approx(1.0));
    REQUIRE(std::isfinite(antenna.pathLoss_dB(1e9)));
}

TEST_CASE("Antenna role and path-loss fields round-trip with legacy defaults", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.role() == AntennaEngine::Role::Tx);
    REQUIRE(antenna.pathLossMode() == AntennaEngine::PathLossMode::None);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::FreeSpace));
    REQUIRE(antenna.setDistance_m(25.0));

    AntennaEngine restored(2, graph);
    restored.deserialize(antenna.serialize());
    REQUIRE(restored.role() == AntennaEngine::Role::Rx);
    REQUIRE(restored.pathLossMode() == AntennaEngine::PathLossMode::FreeSpace);
    REQUIRE(restored.distance_m() == Catch::Approx(25.0));

    AntennaEngine legacy(3, graph);
    legacy.deserialize({{"gain_dBi", 3.0}});
    REQUIRE(legacy.role() == AntennaEngine::Role::Tx);
    REQUIRE(legacy.pathLossMode() == AntennaEngine::PathLossMode::None);
    REQUIRE(legacy.distance_m() == Catch::Approx(1.0));
}
TEST_CASE("Antenna RX defaults to no path loss", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.role() == AntennaEngine::Role::Tx);
    REQUIRE(antenna.pathLossMode() == AntennaEngine::PathLossMode::None);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    antenna.setGain_dBi(5.0);
    Spectrum in = buildTestSpectrum();
    in.tones = {{1e9, -10.0, 0.0}};
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);
    REQUIRE_THAT(antenna.node().outputs[0].tones[0].power_dBm, WithinAbs(-5.0, 1e-9));
    REQUIRE(antenna.pathLossMode() == AntennaEngine::PathLossMode::None);
}

TEST_CASE("Antenna reference distance remains display-only in RX mode", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::FreeSpace));
    REQUIRE(antenna.setDistance_m(25.0));
    const double loss = antenna.pathLoss_dB(1e9);
    const double gain = antenna.transferGain_dB(1e9);
    antenna.setReferenceDistance_m(250.0);
    REQUIRE(antenna.pathLoss_dB(1e9) == Catch::Approx(loss));
    REQUIRE(antenna.transferGain_dB(1e9) == Catch::Approx(gain));
}

TEST_CASE("Antenna RX injects a uniform antenna noise density", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.noiseTemperatureK() == Catch::Approx(0.0));
    REQUIRE(antenna.polarizationMismatch_dB() == Catch::Approx(0.0));
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    antenna.setGain_dBi(10.0);
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::ExplicitDb));
    REQUIRE(antenna.setPathLoss_dB(3.0));
    REQUIRE(antenna.setNoiseTemperatureK(150.0));

    Spectrum in = buildTestSpectrum();
    in.noise_total_W.assign(3, kT);
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    const double transfer = std::pow(10.0, (10.0 - 3.0) / 10.0);
    for (size_t i = 0; i < 3; ++i) {
        REQUIRE(out.noise_W[i] == Catch::Approx(transfer * kT).margin(1e-30));
        REQUIRE(out.noise_added_W[i] == Catch::Approx(k * 150.0).margin(1e-40));
        REQUIRE(out.noise_total_W[i] == Catch::Approx(transfer * kT + k * 150.0).margin(1e-30));
    }
    REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-3.0, 1e-9));
}

TEST_CASE("Antenna TX ignores a stored RX noise temperature", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(10.0);
    REQUIRE(antenna.setNoiseTemperatureK(500.0));
    Spectrum in = buildTestSpectrum();
    in.noise_total_W.assign(3, kT);
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);

    const auto &out = antenna.node().outputs[0];
    for (size_t i = 0; i < 3; ++i) {
        REQUIRE(out.noise_added_W[i] == 0.0);
        REQUIRE(out.noise_total_W[i] == Catch::Approx(10.0 * kT).margin(1e-30));
    }
    REQUIRE(std::isnan(antenna.gOverT_dB_per_K()));
}

TEST_CASE("Antenna RX polarization mismatch attenuates receive transfer and G/T", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0);
    REQUIRE(antenna.setPolarizationMismatch_dB(3.0));
    REQUIRE(antenna.setNoiseTemperatureK(300.0));
    REQUIRE(antenna.transferGain_dB(1e9) == Catch::Approx(12.0 - 2.0 - 3.0));

    const double expected_g_over_t = (12.0 - 2.0 - 3.0) - 10.0 * std::log10(300.0);
    REQUIRE(antenna.gOverT_dB_per_K() == Catch::Approx(expected_g_over_t).margin(1e-12));

    Spectrum in = buildTestSpectrum();
    in.noise_total_W.assign(3, kT);
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);
    const auto &out = antenna.node().outputs[0];
    const double transfer = std::pow(10.0, 7.0 / 10.0);
    REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-10.0 + 7.0, 1e-9));
    REQUIRE(out.noise_W[0] == Catch::Approx(transfer * kT).margin(1e-30));
    REQUIRE(out.noise_added_W[0] == Catch::Approx(k * 300.0).margin(1e-40));

    const std::string summary = antenna.hoverSummary();
    REQUIRE(summary.find("Effective gain 10.00 dB") != std::string::npos);
    REQUIRE(summary.find("Polarization mismatch 3.00 dB") != std::string::npos);
    REQUIRE(summary.find("Noise temperature 300.0 K") != std::string::npos);
    REQUIRE(summary.find("G/T -17.77 dB/K") != std::string::npos);
}

TEST_CASE("Antenna TX ignores polarization mismatch and has no G/T", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    antenna.setGain_dBi(10.0);
    REQUIRE(antenna.setPolarizationMismatch_dB(4.0));
    REQUIRE(antenna.transferGain_dB(1e9) == Catch::Approx(10.0));
    REQUIRE(std::isnan(antenna.gOverT_dB_per_K()));
    Spectrum in = buildTestSpectrum();
    antenna.node().inputs[0] = &in;
    antenna.update(0.016);
    REQUIRE_THAT(antenna.node().outputs[0].tones[0].power_dBm, WithinAbs(0.0, 1e-9));
}

TEST_CASE("Antenna RX noise and polarization state round-trip with legacy defaults", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE_FALSE(antenna.setNoiseTemperatureK(-1.0));
    REQUIRE_FALSE(antenna.setNoiseTemperatureK(std::numeric_limits<double>::quiet_NaN()));
    REQUIRE_FALSE(antenna.setNoiseTemperatureK(std::numeric_limits<double>::infinity()));
    REQUIRE_FALSE(antenna.setPolarizationMismatch_dB(-0.1));
    REQUIRE_FALSE(antenna.setPolarizationMismatch_dB(std::numeric_limits<double>::infinity()));
    REQUIRE(antenna.setNoiseTemperatureK(120.0));
    REQUIRE(antenna.setPolarizationMismatch_dB(2.5));
    antenna.setPolarization("LHCP");

    const auto saved = antenna.serialize();
    AntennaEngine restored(2, graph);
    restored.deserialize(saved);
    REQUIRE(restored.noiseTemperatureK() == Catch::Approx(120.0));
    REQUIRE(restored.polarizationMismatch_dB() == Catch::Approx(2.5));
    REQUIRE(restored.polarization() == "LHCP");

    AntennaEngine legacy(3, graph);
    legacy.deserialize(nlohmann::json::object());
    REQUIRE(legacy.noiseTemperatureK() == Catch::Approx(0.0));
    REQUIRE(legacy.polarizationMismatch_dB() == Catch::Approx(0.0));

    AntennaEngine invalid(4, graph);
    invalid.deserialize({{"noise_temperature_K", -5.0}, {"polarization_mismatch_dB", -2.0}});
    REQUIRE(invalid.noiseTemperatureK() == Catch::Approx(0.0));
    REQUIRE(invalid.polarizationMismatch_dB() == Catch::Approx(0.0));
}

TEST_CASE("Antenna RX G/T is unavailable at zero noise temperature", "[antenna]") {
    NodeGraphEngine graph;
    AntennaEngine antenna(1, graph);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    antenna.setGain_dBi(10.0);
    REQUIRE(std::isnan(antenna.gOverT_dB_per_K()));
    REQUIRE(antenna.hoverSummary().find("G/T --") != std::string::npos);
    REQUIRE(antenna.setNoiseTemperatureK(10.0));
    REQUIRE(antenna.gOverT_dB_per_K() ==
            Catch::Approx(10.0 - 10.0 * std::log10(10.0)).margin(1e-12));
}
