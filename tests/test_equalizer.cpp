#include "equalizer_engine.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "test_temp_paths.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>

using Catch::Approx;

TEST_CASE("Equalizer ideal mode applies flat gain", "[equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setRefGain_dB(10.0);

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(100e6, -20.0);
    gen.update(0.0);

    eq.node().inputs[0] = &gen.node().outputs[0];
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].power_dBm == Approx(-10.0).margin(0.01));
}

TEST_CASE("Equalizer ideal mode applies slope", "[equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setRefGain_dB(0.0);
    eq.setRefFreq_Hz(1e9);
    eq.setSlope_dBPerDecade(10.0); // +10 dB per decade above ref, clamped at ref

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -20.0);   // at ref freq: gain = 0 dB
    gen.addTone(100e6, -20.0); // 1 decade down: gain = -10 dB
    gen.addTone(10e6, -20.0);  // 2 decades down: gain = -20 dB
    gen.update(0.0);

    eq.node().inputs[0] = &gen.node().outputs[0];
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 3);

    for (const auto &t : out.tones) {
        if (std::abs(t.freq_Hz - 1e9) < 1.0)
            REQUIRE(t.power_dBm == Approx(-20.0).margin(0.01));
        else if (std::abs(t.freq_Hz - 100e6) < 1.0)
            REQUIRE(t.power_dBm == Approx(-30.0).margin(0.01));
        else if (std::abs(t.freq_Hz - 10e6) < 1.0)
            REQUIRE(t.power_dBm == Approx(-40.0).margin(0.01));
    }
}

TEST_CASE("Equalizer ideal mode applies ref gain + slope combined", "[equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setRefGain_dB(5.0);
    eq.setRefFreq_Hz(50e6);
    eq.setSlope_dBPerDecade(-6.0); // -6 dB/decade (falling)

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(50e6, -30.0);  // ref: gain = +5 dB
    gen.addTone(500e6, -30.0); // 1 decade up: gain = +5 + (-6) = -1 dB
    gen.update(0.0);

    eq.node().inputs[0] = &gen.node().outputs[0];
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 2);

    for (const auto &t : out.tones) {
        if (std::abs(t.freq_Hz - 50e6) < 1.0)
            REQUIRE(t.power_dBm == Approx(-25.0).margin(0.01));
        else if (std::abs(t.freq_Hz - 500e6) < 1.0)
            REQUIRE(t.power_dBm == Approx(-31.0).margin(0.5));
    }
}

TEST_CASE("Equalizer clamps gain at the reference when slope is positive", "[equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setRefGain_dB(0.0);
    eq.setRefFreq_Hz(100e6);
    eq.setSlope_dBPerDecade(10.0); // +10 dB per decade

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(100e6, -20.0); // at ref freq: gain = 0 dB
    gen.addTone(1e9, -20.0);   // 1 decade up: raw gain +10 dB, clamped to ref (0 dB)
    gen.addTone(10e9, -20.0);  // 2 decades up: clamped to ref (0 dB)
    gen.addTone(10e6, -20.0);  // 1 decade below: gain = -10 dB (slope still visible)
    gen.update(0.0);

    eq.node().inputs[0] = &gen.node().outputs[0];
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 4);

    for (const auto &t : out.tones) {
        if (std::abs(t.freq_Hz - 100e6) < 1.0)
            REQUIRE(t.power_dBm == Approx(-20.0).margin(0.01));
        else if (std::abs(t.freq_Hz - 1e9) < 1.0)
            REQUIRE(t.power_dBm == Approx(-20.0).margin(0.01));
        else if (std::abs(t.freq_Hz - 10e9) < 1.0)
            REQUIRE(t.power_dBm == Approx(-20.0).margin(0.01));
        else if (std::abs(t.freq_Hz - 10e6) < 1.0)
            REQUIRE(t.power_dBm == Approx(-30.0).margin(0.01));
    }
}

static std::string s2p_path() {
    return std::string(PROJECT_SOURCE_DIR) + "/component_data/library/amplifiers/marki/"
                                             "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}

TEST_CASE("Equalizer S-param mode applies S21 gain", "[equalizer][sparam]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setSParamFilepath(s2p_path());

    REQUIRE(eq.sparamLoaded());
    REQUIRE(eq.sparamMode());

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -20.0);
    gen.update(0.0);

    eq.node().inputs[0] = &gen.node().outputs[0];
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    auto S21 = eq.sparamData().interpolate(1e9, 2);
    double expected = 20.0 * std::log10(std::abs(S21));
    REQUIRE(out.tones[0].power_dBm == Approx(-20.0 + expected).margin(0.5));
}

TEST_CASE("Equalizer handles zero frequency tone without NaN", "[equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setRefGain_dB(10.0);
    eq.setSlope_dBPerDecade(5.0);

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(0.0, -20.0); // zero frequency
    gen.update(0.0);

    eq.node().inputs[0] = &gen.node().outputs[0];
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(std::isfinite(out.tones[0].power_dBm));
    REQUIRE_FALSE(std::isnan(out.tones[0].power_dBm));
}

TEST_CASE("Equalizer setRefFreq_Hz clamps to minimum 1 Hz", "[equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);

    eq.setRefFreq_Hz(0.0);
    REQUIRE(eq.refFreq_Hz() == Approx(1.0));

    eq.setRefFreq_Hz(-100.0);
    REQUIRE(eq.refFreq_Hz() == Approx(1.0));

    eq.setRefFreq_Hz(1e6);
    REQUIRE(eq.refFreq_Hz() == Approx(1e6));
}

// Runs -20 dBm tones at 100 MHz and 1 GHz through eq; returns their output powers in dBm.
static std::pair<double, double> equalizedTonePowers(EqualizerEngine &eq,
                                                     SignalGeneratorEngine &gen) {
    gen.addTone(100e6, -20.0);
    gen.addTone(1e9, -20.0);
    gen.update(0.0);

    eq.node().inputs[0] = &gen.node().outputs[0];
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 2);
    std::pair<double, double> powers{NAN, NAN};
    for (const auto &t : out.tones) {
        if (std::abs(t.freq_Hz - 100e6) < 1.0)
            powers.first = t.power_dBm;
        else if (std::abs(t.freq_Hz - 1e9) < 1.0)
            powers.second = t.power_dBm;
    }
    return powers;
}

TEST_CASE("Equalizer deserialize floors ref_freq_Hz at 1 Hz like setRefFreq_Hz", "[equalizer]") {
    for (const double ref_Hz : {0.0, -1e9}) {
        for (const double slope : {-12.0, 0.0, 10.0}) {
            INFO("ref_freq_Hz " << ref_Hz << ", slope " << slope << " dB/decade");

            NodeGraphEngine setter_graph;
            EqualizerEngine by_setter(0, setter_graph);
            by_setter.setRefGain_dB(0.0);
            by_setter.setRefFreq_Hz(ref_Hz);
            by_setter.setSlope_dBPerDecade(slope);
            SignalGeneratorEngine setter_gen(1, setter_graph);
            const auto expected = equalizedTonePowers(by_setter, setter_gen);

            NodeGraphEngine json_graph;
            EqualizerEngine by_json(0, json_graph);
            by_json.deserialize(
                {{"ref_gain_dB", 0.0}, {"ref_freq_Hz", ref_Hz}, {"slope_dB_per_decade", slope}});
            REQUIRE(by_json.refFreq_Hz() == Approx(1.0));
            SignalGeneratorEngine json_gen(1, json_graph);
            const auto actual = equalizedTonePowers(by_json, json_gen);

            REQUIRE(std::isfinite(actual.first));
            REQUIRE(std::isfinite(actual.second));
            REQUIRE(actual.first == Approx(expected.first).margin(0.01));
            REQUIRE(actual.second == Approx(expected.second).margin(0.01));
        }
    }
}

TEST_CASE("Equalizer handles negative frequency tone without NaN", "[equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setRefGain_dB(10.0);
    eq.setSlope_dBPerDecade(5.0);

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(-1e9, -20.0); // negative frequency
    gen.update(0.0);

    eq.node().inputs[0] = &gen.node().outputs[0];
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(std::isfinite(out.tones[0].power_dBm));
    REQUIRE_FALSE(std::isnan(out.tones[0].power_dBm));
}

// Flat -3 dB through path: S21 = S12 = 10^(-3/20), S11 = S22 = 0.
static std::filesystem::path writeFlatMinus3dBS2p() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("flat_minus3db_equalizer_" + test_temp_paths::processTag() + ".s2p");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "# HZ S RI R 50\n"
           "1000000 0 0 0.707946 0 0.707946 0 0 0\n"
           "10000000000 0 0 0.707946 0 0.707946 0 0 0\n";
    return path;
}

TEST_CASE("Equalizer S-param noise keeps the passive thermal term", "[equalizer][sparam][noise]") {
    // Passive model: noise_total = |S21|^2 * noise_in + kT * (1 - |S21|^2).
    // A flat -3 dB file on a kT input must return kT, as the attenuator does.
    const auto path = writeFlatMinus3dBS2p();
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setSParamFilepath(path.string());
    std::filesystem::remove(path);
    REQUIRE(eq.sparamMode());

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -30.0); // a tone makes the generator dirty; noise is kT regardless
    gen.update(0.0);
    const auto &in = gen.node().outputs[0];
    constexpr double kT = 1.3806e-23 * 290.0;
    REQUIRE(in.noise_total_W[0] == Approx(kT).epsilon(1e-6));

    eq.node().inputs[0] = &in;
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(!out.noise_total_W.empty());
    REQUIRE(out.noise_total_W.size() == in.noise_total_W.size());
    for (size_t i = 0; i < out.noise_total_W.size(); ++i)
        REQUIRE(out.noise_total_W[i] == Approx(in.noise_total_W[i]).epsilon(1e-6));
}

TEST_CASE("Equalizer ideal noise keeps the passive thermal term", "[equalizer][noise]") {
    // Ideal -10 dB flat gain on a kT input: G*kT + kT*(1-G) = kT, matching the attenuator at 10 dB.
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setRefGain_dB(-10.0);
    eq.setSlope_dBPerDecade(0.0);

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -30.0); // a tone makes the generator dirty; noise is kT regardless
    gen.update(0.0);
    const auto &in = gen.node().outputs[0];
    constexpr double kT = 1.3806e-23 * 290.0;
    REQUIRE(in.noise_total_W[0] == Approx(kT).epsilon(1e-6));

    eq.node().inputs[0] = &in;
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.noise_total_W.size() == in.noise_total_W.size());
    for (size_t i = 0; i < out.noise_total_W.size(); ++i)
        REQUIRE(out.noise_total_W[i] == Approx(kT).epsilon(1e-6));
}

TEST_CASE("Equalizer S-param flags out-of-band tones and sweep points",
          "[equalizer][sparam][issue285]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);
    eq.setSParamFilepath(std::string(PROJECT_SOURCE_DIR) +
                         "/component_data/library/amplifiers/marki/"
                         "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p");
    REQUIRE(eq.sparamLoaded());

    const auto &sp = eq.sparamData();
    const double f_lo = sp.freqs().front();
    const double f_hi = sp.freqs().back();
    const double f_mid = 0.5 * (f_lo + f_hi);
    const double f_above = f_hi + 10e9;

    Spectrum in;
    in.frequencies = {0.5 * f_lo, f_mid, f_above};
    in.tones = {{f_mid, -20.0, 0.0}, {f_above, -20.0, 0.0}};
    eq.node().inputs[0] = &in;
    eq.update(0.0);

    const auto &out = eq.node().outputs[0];
    REQUIRE(out.tones.size() == 2);
    CHECK_FALSE(out.tones[0].out_of_band);
    CHECK(out.tones[1].out_of_band);
    REQUIRE(out.out_of_band.size() == 3);
    CHECK(out.out_of_band[0]);
    CHECK_FALSE(out.out_of_band[1]);
    CHECK(out.out_of_band[2]);
}
