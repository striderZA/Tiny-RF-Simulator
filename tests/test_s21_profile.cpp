// S21 gain-profile component tests: installGainProfile + S21ProfileEngine.
#include "node_graph_engine.h"
#include "s21_profile_engine.h"
#include "s_parameter_data.h"
#include "spectrum.h"
#include "spectrum_analyzer_engine.h"
#include <algorithm>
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
TEST_CASE("S21Profile applies table gain to tones", "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    setPcbProfile(engine);

    Spectrum input = buildTestSpectrum();
    engine.node().inputs[0] = &input;
    engine.update(0.0);

    const auto &out = engine.node().outputs[0];
    REQUIRE(out.tones.size() == 3);
    // 1 GHz inside the band interpolates; 10 GHz at the last point; 0.5 GHz below
    // the band would hold the edge - here 1 GHz is the first point: exact.
    REQUIRE(out.tones[0].power_dBm == Approx(-10.0 - 0.02).margin(1e-9));
    // 2 GHz: linear in linear magnitude between -0.02 and -0.10 dB.
    const double g1 = std::pow(10.0, -0.02 / 20.0), g2 = std::pow(10.0, -0.10 / 20.0);
    const double g_mid = g1 + 0.25 * (g2 - g1); // (2-1)/(5-1) = 0.25 of the way
    REQUIRE(out.tones[1].power_dBm == Approx(-20.0 + 20.0 * std::log10(g_mid)).margin(1e-9));
    // 3 GHz: t = 0.5.
    const double g_mid2 = g1 + 0.5 * (g2 - g1);
    REQUIRE(out.tones[2].power_dBm == Approx(-30.0 + 20.0 * std::log10(g_mid2)).margin(1e-9));
    // No reflection terms: S22 = 0 must not change anything.
    CHECK(out.tones[0].freq_Hz == input.tones[0].freq_Hz);
}

TEST_CASE("S21Profile holds edge values and marks out-of-band beyond the table",
          "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    setPcbProfile(engine);

    Spectrum input = buildTestSpectrum();
    input.tones = {{0.5e9, -10.0, 0.0}, {20e9, -20.0, 0.0}};
    engine.node().inputs[0] = &input;
    engine.update(0.0);

    const auto &out = engine.node().outputs[0];
    REQUIRE(out.tones.size() == 2);
    CHECK(out.tones[0].power_dBm == Approx(-10.0 - 0.02).margin(1e-9)); // held first point
    CHECK(out.tones[1].power_dBm == Approx(-20.0 - 0.25).margin(1e-9)); // held last point
    // Everything is out of band here, so the per-bin flag vector is dense.
    // The frequency grid stays the input's three bins, all inside the 1-10 GHz
    // table band: no bin flags. The two tones (0.5 and 20 GHz) are outside it
    // and do flag.
    REQUIRE(out.out_of_band.size() == 3);
    for (bool flag : out.out_of_band)
        CHECK_FALSE(flag);
    REQUIRE(out.tones[0].out_of_band);
    REQUIRE(out.tones[1].out_of_band);
}

TEST_CASE("S21Profile empty table is pass-through with no marks", "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);

    Spectrum input = buildTestSpectrum();
    input.noise_total_W.assign(input.frequencies.size(), 1e-40);
    engine.node().inputs[0] = &input;
    engine.update(0.0);

    const auto &out = engine.node().outputs[0];
    REQUIRE(out.tones.size() == 3);
    CHECK(out.noise_total_W == input.noise_total_W);
    CHECK(out.tones[1].power_dBm == -20.0);
    // Pass-through carries the input's own marks through unchanged; the input
    // was never flagged, so the vector stays empty per the Spectrum contract.
    CHECK(out.out_of_band.empty());
    REQUIRE(engine.gainAt_Hz(2e9) == Approx(0.0).margin(1e-12));
    CHECK_FALSE(engine.hasTable());
}

TEST_CASE("S21Profile noise factor follows gain and insertion loss per frequency",
          "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    engine.setPoints({1e9, 2e9}, {0.0, 6.0});

    Spectrum input = buildTestSpectrum();
    const double kT = 1.3806e-23 * 290.0;
    input.noise_total_W.assign(input.frequencies.size(), kT);
    engine.node().inputs[0] = &input;
    engine.update(0.0);

    const auto &out = engine.node().outputs[0];
    const double g6 = std::pow(10.0, 6.0 / 10.0);
    const double gains[] = {1.0, g6, g6};
    for (size_t i = 0; i < input.frequencies.size(); ++i) {
        const double noise_factor = out.noise_total_W[i] / (gains[i] * kT);
        CHECK(10.0 * std::log10(noise_factor) ==
              Approx(-10.0 * std::log10(gains[i])).margin(1e-10));
        CHECK(out.noise_total_W[i] == Approx(kT).margin(1e-28));
        CHECK(out.noise_added_W[i] == Approx(kT * (1.0 - gains[i])).margin(1e-28));
    }
    Spectrum zero_input;
    zero_input.frequencies = input.frequencies;
    zero_input.noise_total_W.assign(zero_input.frequencies.size(), 0.0);
    engine.node().inputs[0] = &zero_input;
    engine.update(0.0);
    for (size_t i = 0; i < zero_input.frequencies.size(); ++i) {
        CHECK(out.noise_W[i] == 0.0);
        CHECK(out.noise_added_W[i] == 0.0);
        CHECK(out.noise_total_W[i] == 0.0);
    }
    engine.setPoints({1e9}, {200.0});
    Spectrum high_gain_input;
    high_gain_input.frequencies = {1e9};
    high_gain_input.noise_total_W = {kT};
    engine.node().inputs[0] = &high_gain_input;
    engine.update(0.0);
    const double high_gain = std::pow(10.0, 200.0 / 10.0);
    const double high_gain_noise_factor = out.noise_total_W[0] / (high_gain * kT);
    CHECK(10.0 * std::log10(high_gain_noise_factor) == Approx(-200.0).margin(1e-8));
    CHECK(out.noise_total_W[0] == Approx(kT).margin(1e-30));
}

TEST_CASE("S21Profile loss stage adds kT(1-G) noise", "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    engine.setPoints({1e9}, {-3.0102999566398}); // G = 0.5

    Spectrum input = buildTestSpectrum();
    engine.node().inputs[0] = &input;
    engine.update(0.0);

    const auto &out = engine.node().outputs[0];
    const double g = 0.5;
    const double expected = 1e-21 * g + 1.3806e-23 * 290.0 * (1.0 - g);
    CHECK(out.noise_total_W[0] == Approx(expected).margin(1e-26));
}
TEST_CASE("S21Profile propagates passive noise on a one-bin grid", "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    engine.setPoints({1e9}, {-3.0102999566398}); // G = 0.5

    Spectrum input;
    input.frequencies = {1e9};
    input.noise_total_W = {1e-20};
    engine.node().inputs[0] = &input;
    engine.update(0.0);

    const auto &out = engine.node().outputs[0];
    REQUIRE(out.noise_W.size() == 1);
    REQUIRE(out.noise_added_W.size() == 1);
    REQUIRE(out.noise_total_W.size() == 1);
    const double input_noise_out = 0.5e-20;
    const double passive_noise = 1.3806e-23 * 290.0 * 0.5;
    CHECK(out.noise_W[0] == Approx(input_noise_out).margin(1e-32));
    CHECK(out.noise_added_W[0] == Approx(passive_noise).margin(1e-30));
    CHECK(out.noise_total_W[0] == Approx(input_noise_out + passive_noise).margin(1e-30));
}

TEST_CASE("S21Profile noise figure tracks gain and insertion loss across frequency",
          "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    engine.deserialize({
        {"points", {{{"freq_Hz", 1e9}, {"gain_dB", 20.0}}, {{"freq_Hz", 2e9}, {"gain_dB", -6.0}}}},
        {"nf_dB", 10.0}, // Legacy configured NF must not override the S21-derived factor.
    });
    CHECK_FALSE(engine.serialize().contains("nf_dB"));

    Spectrum input;
    input.frequencies = {1e9, 1.5e9, 2e9};
    const double kT = 1.3806e-23 * 290.0;
    input.noise_total_W.assign(input.frequencies.size(), kT);
    engine.node().inputs[0] = &input;
    engine.update(0.0);

    const auto &out = engine.node().outputs[0];
    REQUIRE(out.noise_added_W.size() == input.frequencies.size());
    for (size_t i = 0; i < input.frequencies.size(); ++i) {
        const double magnitude = 10.0 + 0.5 * (std::pow(10.0, -6.0 / 20.0) - 10.0) * i;
        const double gain = magnitude * magnitude;
        const double expected_nf_dB = -10.0 * std::log10(gain);
        const double noise_factor = out.noise_total_W[i] / (gain * kT);
        CHECK(10.0 * std::log10(noise_factor) == Approx(expected_nf_dB).margin(1e-10));
        CHECK(out.noise_added_W[i] == Approx(kT * (1.0 - gain)).margin(1e-28));
        CHECK(out.noise_total_W[i] == Approx(kT).margin(1e-28));
    }
}

TEST_CASE("S21Profile setPoints sorts, dedups and caps", "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    engine.setPoints({3e9, 1e9, 2e9, 2e9}, {0.0, -1.0, -2.0, -9.0});
    REQUIRE(engine.pointsFreqs_Hz().size() == 3);
    CHECK(engine.pointsFreqs_Hz() == std::vector<double>{1e9, 2e9, 3e9});
    // Duplicate frequency keeps the last gain written (stable order).
    CHECK(engine.pointsGain_dB()[1] == Approx(-9.0));

    // Over the cap: refused, previous table kept.
    std::vector<double> fs(S21ProfileEngine::kMaxPoints + 1, 1e9), gs(fs.size(), 0.0);
    fs.back() = 2e9;
    engine.setPoints(fs, gs);
    CHECK(engine.pointsFreqs_Hz().size() == 3);

    // Mismatched sizes refused.
    engine.setPoints({1e9}, {});
    CHECK(engine.pointsFreqs_Hz().size() == 3);
}

TEST_CASE("S21Profile serialize round trip", "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine a(1, graph);
    setPcbProfile(a);
    const auto j = a.serialize();

    S21ProfileEngine b(2, graph);
    b.deserialize(j);
    REQUIRE(b.pointsFreqs_Hz().size() == 3);
    CHECK(b.pointsFreqs_Hz()[1] == Approx(5e9));
    CHECK(b.pointsGain_dB()[2] == Approx(-0.25));
    CHECK(b.hasTable());
    CHECK(b.gainAt_Hz(5e9) == Approx(-0.10).margin(1e-9));
}

TEST_CASE("S21Profile dirty flag recomputes on table change", "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    setPcbProfile(engine);
    Spectrum input = buildTestSpectrum();
    engine.node().inputs[0] = &input;
    engine.update(0.0);
    REQUIRE(engine.node().outputs[0].tones[0].power_dBm == Approx(-10.02).margin(1e-9));

    // Same input (same address, same generation): clean skip must keep output,
    // then a table change must recompute despite no input change.
    engine.setPoints({1e9}, {-6.0});
    engine.update(0.0);
    CHECK(engine.node().outputs[0].tones[0].power_dBm == Approx(-16.0).margin(1e-9));

    engine.update(0.0);
    CHECK(engine.node().outputs[0].tones[0].power_dBm == Approx(-16.0).margin(1e-9));
}

TEST_CASE("S21Profile propagates domain and sample rate", "[s21_profile][engine]") {
    NodeGraphEngine graph;
    S21ProfileEngine engine(1, graph);
    setPcbProfile(engine);

    Spectrum input = buildTestSpectrum();
    input.is_complex_baseband = true;
    input.fs_Hz = 2e9;
    input.phase_deg = {10.0, 20.0, 30.0};
    engine.node().inputs[0] = &input;
    engine.update(0.0);

    const auto &out = engine.node().outputs[0];
    CHECK(out.is_complex_baseband);
    CHECK(out.fs_Hz == 2e9);
    // In-band points apply gain; phase gains the S21 argument (0) on top.
    CHECK(out.phase_deg[0] == Approx(10.0).margin(1e-9));
}
