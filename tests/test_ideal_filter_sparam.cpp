#include "amplifier_engine.h"
#include "attenuator_engine.h"
#include "combiner_engine.h"
#include "equalizer_engine.h"
#include "ideal_filter_engine.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "spectrum.h"
#include "splitter_engine.h"
#include "test_temp_paths.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>

using Catch::Approx;

static std::filesystem::path write_sparam_file(const std::string &name, int ports) {
    auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream file(path);
    file << "# GHz S RI R 50\n";
    for (double frequency : {0.1, 2.0}) {
        double magnitude = frequency == 0.1 ? 0.2 : 0.8;
        double real = magnitude * std::cos(std::numbers::pi / 6.0);
        double imag = magnitude * std::sin(std::numbers::pi / 6.0);
        file << frequency;
        const int pairs = ports * ports;
        for (int pair = 0; pair < pairs; ++pair) {
            // 2-port is column-major (S21 at pair 1); 3-port is row-major (S31, S32 at pairs 6, 7).
            const bool transfer = ports == 2 ? pair == 1 : (pair == 6 || pair == 7);
            file << (transfer ? " " + std::to_string(real) + " " + std::to_string(imag) : " 0 0");
        }
        file << '\n';
    }
    return path;
}

static Spectrum symmetric_spectrum() {
    Spectrum input;
    input.frequencies = {-1e9, 1e9};
    input.tones = {{-1e9, -10.0, 0.0}, {1e9, -10.0, 0.0}};
    input.noise_W = {1e-20, 1e-20};
    input.noise_added_W = {0.0, 0.0};
    input.noise_total_W = {1e-20, 1e-20};
    input.phase_deg = {0.0, 0.0};
    return input;
}

static std::string s2p_path() {
    return std::string(PROJECT_SOURCE_DIR) + "/component_data/library/amplifiers/marki/"
                                             "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}

TEST_CASE("IdealFilter ideal mode unchanged after S-param refactor", "[filter][sparam]") {
    NodeGraphEngine graph;
    IdealFilterEngine flt(0, graph);
    flt.setFilterType(FilterType::LPF);
    flt.setCutoff_Hz(200e6);

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(100e6, -10.0); // in passband
    gen.addTone(300e6, -10.0); // in stopband
    gen.update(0.0);

    flt.node().inputs[0] = &gen.node().outputs[0];
    flt.update(0.0);

    const auto &out = flt.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == Approx(100e6));
}

TEST_CASE("IdealFilter S-param mode loads file and applies S21", "[filter][sparam]") {
    NodeGraphEngine graph;
    IdealFilterEngine flt(0, graph);
    flt.setSParamFilepath(s2p_path());

    REQUIRE(flt.sparamLoaded());
    REQUIRE(flt.sparamMode());

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -20.0);
    gen.update(0.0);

    flt.node().inputs[0] = &gen.node().outputs[0];
    flt.update(0.0);

    const auto &out = flt.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    auto S21 = flt.sparamData().interpolate(1e9, 2);
    double expected_gain = 20.0 * std::log10(std::abs(S21));
    REQUIRE(out.tones[0].power_dBm == Approx(-20.0 + expected_gain).margin(0.5));
}

TEST_CASE("IdealFilter S-param mode carries the input signal domain", "[filter][sparam][domain]") {
    NodeGraphEngine graph;
    IdealFilterEngine flt(0, graph);
    flt.setSParamFilepath(s2p_path());
    REQUIRE(flt.sparamMode());

    Spectrum input;
    input.frequencies = {1e9, 2e9};
    input.tones = {{1e9, -10.0, 0.0}};
    input.noise_total_W.assign(2, 1e-21);
    input.is_complex_baseband = true;

    flt.node().inputs[0] = &input;
    flt.update(0.0);
    REQUIRE(flt.node().outputs[0].is_complex_baseband == true);

    input.is_complex_baseband = false;
    input.bumpGeneration();
    flt.update(0.0);
    REQUIRE(flt.node().outputs[0].is_complex_baseband == false);
}

// Flat -3 dB through path: S21 = S12 = 10^(-3/20), S11 = S22 = 0.
static std::filesystem::path writeFlatMinus3dBS2p() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("flat_minus3db_filter_" + test_temp_paths::processTag() + ".s2p");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "# HZ S RI R 50\n"
           "1000000 0 0 0.707946 0 0.707946 0 0 0\n"
           "10000000000 0 0 0.707946 0 0.707946 0 0 0\n";
    return path;
}

TEST_CASE("IdealFilter S-param noise keeps the passive thermal term", "[filter][sparam][noise]") {
    // Passive model: noise_total = |S21|^2 * noise_in + kT * (1 - |S21|^2).
    // A flat -3 dB file on a kT input must return kT, as the attenuator does.
    const auto path = writeFlatMinus3dBS2p();
    NodeGraphEngine graph;
    IdealFilterEngine flt(0, graph);
    flt.setSParamFilepath(path.string());
    std::filesystem::remove(path);
    REQUIRE(flt.sparamMode());

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -30.0); // a tone makes the generator dirty; noise is kT regardless
    gen.update(0.0);
    const auto &in = gen.node().outputs[0];
    constexpr double kT = 1.3806e-23 * 290.0;
    REQUIRE(in.noise_total_W[0] == Approx(kT).epsilon(1e-6));

    flt.node().inputs[0] = &in;
    flt.update(0.0);

    const auto &out = flt.node().outputs[0];
    REQUIRE(!out.noise_total_W.empty());
    REQUIRE(out.noise_total_W.size() == in.noise_total_W.size());
    for (size_t i = 0; i < out.noise_total_W.size(); ++i)
        REQUIRE(out.noise_total_W[i] == Approx(in.noise_total_W[i]).epsilon(1e-6));
}

TEST_CASE("S-parameter engines use conjugate responses on symmetric frequencies",
          "[sparam][issue266]") {
    const auto s2p = write_sparam_file("issue266_slope.s2p", 2);
    const auto s3p = write_sparam_file("issue266_slope.s3p", 3);
    const auto input = symmetric_spectrum();

    auto check_response = [](const char *engine, const Spectrum &output, size_t offset = 0) {
        INFO(engine);
        REQUIRE(output.tones.size() >= offset + 2);
        REQUIRE(output.tones[offset].power_dBm == Approx(output.tones[offset + 1].power_dBm));
        REQUIRE(output.tones[offset].phase_deg == Approx(-output.tones[offset + 1].phase_deg));
        const double expected_magnitude = 0.2 + 0.6 * 0.9 / 1.9;
        REQUIRE(output.tones[offset + 1].power_dBm ==
                Approx(-10.0 + 20.0 * std::log10(expected_magnitude)).margin(0.01));
        REQUIRE(output.tones[offset].phase_deg == Approx(-30.0).margin(0.01));
        REQUIRE(output.tones[offset + 1].phase_deg == Approx(30.0).margin(0.01));
        REQUIRE(output.noise_total_W.size() == 2);
        REQUIRE(output.noise_total_W[0] == Approx(output.noise_total_W[1]));
    };

    NodeGraphEngine filter_graph;
    IdealFilterEngine filter(0, filter_graph);
    filter.setSParamFilepath(s2p.string());
    filter.node().inputs[0] = &input;
    filter.update(0.0);
    check_response("filter", filter.node().outputs[0]);

    NodeGraphEngine equalizer_graph;
    EqualizerEngine equalizer(0, equalizer_graph);
    equalizer.setSParamFilepath(s2p.string());
    equalizer.node().inputs[0] = &input;
    equalizer.update(0.0);
    check_response("equalizer", equalizer.node().outputs[0]);

    NodeGraphEngine attenuator_graph;
    AttenuatorEngine attenuator(0, attenuator_graph);
    attenuator.setSParamFilepath(s2p.string());
    attenuator.node().inputs[0] = &input;
    attenuator.update(0.0);
    check_response("attenuator", attenuator.node().outputs[0]);

    NodeGraphEngine combiner_graph;
    CombinerEngine combiner(0, combiner_graph);
    combiner.setSParamFilepath(s3p.string());
    combiner.setSParamMode(true);
    combiner.node().inputs[0] = &input;
    combiner.node().inputs[1] = &input;
    combiner.update(0.0);
    check_response("combiner0", combiner.node().outputs[0], 0);
    check_response("combiner2", combiner.node().outputs[0], 2);
}

// A 3-port file whose every coefficient is the same ideal delay line. One file therefore drives
// all six S-parameter engines, and their phase transfer must agree.
static std::filesystem::path writeDelayLineS3p(double delay_s) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("delay_line_" + test_temp_paths::processTag() + ".s3p");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "# HZ S RI R 50\n";
    for (double frequency : {1.0e9, 1.2e9, 1.4e9, 2.0e9}) {
        const double phase = -2.0 * std::numbers::pi * frequency * delay_s;
        const double real = std::cos(phase);
        const double imag = std::sin(phase);
        out << frequency;
        for (int pair = 0; pair < 9; ++pair)
            out << ' ' << real << ' ' << imag;
        out << '\n';
    }
    return path;
}

static Spectrum two_tone_spectrum(double frequency_0_Hz, double frequency_1_Hz, double phase_deg) {
    Spectrum input;
    input.frequencies = {frequency_0_Hz, frequency_1_Hz};
    input.tones = {{frequency_0_Hz, -10.0, phase_deg}, {frequency_1_Hz, -10.0, phase_deg}};
    input.noise_W = {1e-20, 1e-20};
    input.noise_added_W = {0.0, 0.0};
    input.noise_total_W = {1e-20, 1e-20};
    input.phase_deg = {phase_deg, phase_deg};
    return input;
}

TEST_CASE("all six S-parameter engines apply the same forward phase to tones and bins",
          "[sparam][phase]") {
    constexpr double kDelay_s = 1e-9;
    constexpr double kLow_Hz = 1.0e9;
    constexpr double kHigh_Hz = 1.2e9;
    constexpr double kInputPhase_deg = 5.0;
    const auto s3p = writeDelayLineS3p(kDelay_s);
    const auto input = two_tone_spectrum(kLow_Hz, kHigh_Hz, kInputPhase_deg);

    // Principal value of the delay line's phase at a tone.
    const auto expected_phase = [&](double frequency_Hz) {
        return kInputPhase_deg + std::remainder(-360.0 * frequency_Hz * kDelay_s, 360.0);
    };

    // `tone_offset` picks the first of this output's two tones; the combiner emits input 0's
    // two tones before input 1's.
    const auto check = [&](const char *engine, const Spectrum &output,
                           std::size_t tone_offset = 0) {
        INFO(engine);
        REQUIRE(output.tones.size() >= tone_offset + 2);
        REQUIRE(output.phase_deg.size() == 2);
        CHECK(output.tones[tone_offset + 0].phase_deg ==
              Approx(expected_phase(kLow_Hz)).margin(1e-6));
        CHECK(output.tones[tone_offset + 1].phase_deg ==
              Approx(expected_phase(kHigh_Hz)).margin(1e-6));
        CHECK(output.phase_deg[0] == Approx(expected_phase(kLow_Hz)).margin(1e-6));
        CHECK(output.phase_deg[1] == Approx(expected_phase(kHigh_Hz)).margin(1e-6));
    };

    NodeGraphEngine amp_graph;
    AmplifierEngine amp(0, amp_graph);
    amp.setSParamFilepath(s3p.string());
    amp.node().inputs[0] = &input;
    amp.update(0.0);
    check("amplifier", amp.node().outputs[0]);

    NodeGraphEngine filter_graph;
    IdealFilterEngine filter(0, filter_graph);
    filter.setSParamFilepath(s3p.string());
    filter.node().inputs[0] = &input;
    filter.update(0.0);
    check("filter", filter.node().outputs[0]);

    NodeGraphEngine equalizer_graph;
    EqualizerEngine equalizer(0, equalizer_graph);
    equalizer.setSParamFilepath(s3p.string());
    equalizer.node().inputs[0] = &input;
    equalizer.update(0.0);
    check("equalizer", equalizer.node().outputs[0]);

    NodeGraphEngine attenuator_graph;
    AttenuatorEngine attenuator(0, attenuator_graph);
    attenuator.setSParamFilepath(s3p.string());
    attenuator.node().inputs[0] = &input;
    attenuator.update(0.0);
    check("attenuator", attenuator.node().outputs[0]);

    NodeGraphEngine splitter_graph;
    SplitterEngine splitter(0, splitter_graph);
    splitter.setSParamFilepath(s3p.string());
    splitter.node().inputs[0] = &input;
    splitter.update(0.0);
    check("splitter output 1", splitter.node().outputs[0]);
    check("splitter output 2", splitter.node().outputs[1]);

    NodeGraphEngine combiner_graph;
    CombinerEngine combiner(0, combiner_graph);
    combiner.setSParamFilepath(s3p.string());
    combiner.setSParamMode(true);
    combiner.node().inputs[0] = &input;
    combiner.node().inputs[1] = &input;
    combiner.update(0.0);
    // Each input contributes its two tones; both carry the same phase.
    check("combiner input 1", combiner.node().outputs[0], 0);
    check("combiner input 2", combiner.node().outputs[0], 2);

    std::filesystem::remove(s3p);
}

TEST_CASE("IdealFilter S-param flags out-of-band tones and sweep points",
          "[filter][sparam][issue285]") {
    NodeGraphEngine graph;
    IdealFilterEngine flt(0, graph);
    flt.setSParamFilepath(s2p_path());
    REQUIRE(flt.sparamLoaded());

    const auto &sp = flt.sparamData();
    const double f_lo = sp.freqs().front();
    const double f_hi = sp.freqs().back();
    const double f_mid = 0.5 * (f_lo + f_hi);
    const double f_above = f_hi + 10e9;

    Spectrum in;
    in.frequencies = {0.5 * f_lo, f_mid, f_above};
    in.tones = {{f_mid, -20.0, 0.0}, {f_above, -20.0, 0.0}};
    flt.node().inputs[0] = &in;
    flt.update(0.0);

    const auto &out = flt.node().outputs[0];
    REQUIRE(out.tones.size() == 2);
    CHECK_FALSE(out.tones[0].out_of_band);
    CHECK(out.tones[1].out_of_band);
    REQUIRE(out.out_of_band.size() == 3);
    CHECK(out.out_of_band[0]);
    CHECK_FALSE(out.out_of_band[1]);
    CHECK(out.out_of_band[2]);
}
