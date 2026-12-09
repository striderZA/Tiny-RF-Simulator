#include "amplifier_engine.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "test_temp_paths.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>

using Catch::Approx;

static std::string s2p_path() {
    return std::string(PROJECT_SOURCE_DIR) + "/component_data/amplifiers/adm-3844psm/"
                                             "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}

TEST_CASE("Amplifier ideal mode unchanged after S-param refactor", "[amp][sparam]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(15.0);

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(100e6, -20.0);
    gen.update(0.0);

    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    REQUIRE(amp.node().outputs[0].tones.size() == 1);
    REQUIRE(amp.node().outputs[0].tones[0].power_dBm == Approx(-5.0).margin(0.01));
}

TEST_CASE("Amplifier S-param mode loads .s2p and applies S21 gain", "[amp][sparam]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(s2p_path());

    REQUIRE(amp.sparamLoaded());
    REQUIRE(amp.sparamMode());
    REQUIRE(amp.sparamData().numPorts() == 2);
    REQUIRE(amp.sparamData().freqs().size() > 10);

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -20.0);
    gen.update(0.0);

    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() == 1);

    // S21 at 1 GHz on this amp gives ~19.6 dB gain
    auto S21 = amp.sparamData().interpolate(1e9, 2);
    double expected_gain = 20.0 * std::log10(std::abs(S21));
    REQUIRE(out.tones[0].power_dBm == Approx(-20.0 + expected_gain).margin(0.5));
    REQUIRE(out.tones[0].phase_deg == Approx(std::arg(S21) * 180.0 / std::numbers::pi).margin(1.0));
}

TEST_CASE("Amplifier S-param applies phase rotation", "[amp][sparam]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(s2p_path());
    REQUIRE(amp.sparamLoaded());

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -20.0);
    gen.update(0.0);

    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    auto S21 = amp.sparamData().interpolate(1e9, 2);
    double expected_phase = std::arg(S21) * 180.0 / std::numbers::pi;
    REQUIRE(out.tones[0].phase_deg == Approx(expected_phase).margin(1.0));
}

TEST_CASE("Amplifier S-param interpolates between data points", "[amp][sparam]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(s2p_path());
    REQUIRE(amp.sparamLoaded());

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1.005e9, -20.0);
    gen.update(0.0);

    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    auto S21 = amp.sparamData().interpolate(1.005e9, 2);
    double expected_gain = 20.0 * std::log10(std::abs(S21));
    REQUIRE(out.tones[0].power_dBm == Approx(-20.0 + expected_gain).margin(0.5));
}

TEST_CASE("Amplifier S-param flags out-of-band tones and sweep points", "[amp][sparam]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(s2p_path());
    REQUIRE(amp.sparamLoaded());

    const auto &sp = amp.sparamData();
    const double f_lo = sp.freqs().front();
    const double f_hi = sp.freqs().back();
    const double f_mid = 0.5 * (f_lo + f_hi);
    const double f_below = 0.5 * f_lo;
    const double f_above = f_hi + 10e9;

    Spectrum in;
    in.frequencies = {f_below, f_mid, f_above};
    in.tones = {{f_mid, -20.0, 0.0}, {f_above, -20.0, 0.0}};
    amp.node().inputs[0] = &in;
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() == 2);
    CHECK_FALSE(out.tones[0].out_of_band);
    CHECK(out.tones[1].out_of_band);
    REQUIRE(out.out_of_band.size() == 3);
    CHECK(out.out_of_band[0]);
    CHECK_FALSE(out.out_of_band[1]);
    CHECK(out.out_of_band[2]);
}

TEST_CASE("Amplifier S-param noise figure follows insertion loss per frequency",
          "[amp][sparam][nf]") {
    const auto path = test_temp_paths::kProcessTempRoot.root() / "passive-sparam-nf.s2p";
    {
        std::ofstream file(path);
        REQUIRE(file.good());
        file << "# Hz S RI R 50\n"
                "1e9 0 0 1 0 0 0 0 0\n"
                "2e9 0 0 0.5 0 0 0 0 0\n"
                "3e9 0 0 0.25 0 0 0 0 0\n";
    }

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(path.string());
    amp.setNF_dB(10.0); // Ideal-mode NF must not override passive S-parameter noise.
    REQUIRE(amp.sparamLoaded());

    Spectrum input;
    input.frequencies = {1e9, 2e9, 3e9};
    input.noise_total_W.assign(3, 1.3806e-23 * 290.0);
    amp.node().inputs[0] = &input;
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.noise_total_W.size() == input.frequencies.size());
    for (size_t i = 0; i < input.frequencies.size(); ++i) {
        const double gain = std::norm(amp.sparamData().interpolate(input.frequencies[i], 2));
        const double expected_nf_dB = -10.0 * std::log10(gain);
        const double noise_factor = out.noise_total_W[i] / (gain * input.noise_total_W[i]);
        CHECK(10.0 * std::log10(noise_factor) == Approx(expected_nf_dB).margin(1e-10));
        CHECK(out.noise_added_W[i] == Approx(input.noise_total_W[i] * (1.0 - gain)).margin(1e-28));
    }
}

TEST_CASE("Amplifier S-param nonlinear creates harmonics", "[amp][sparam][nonlinear]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(s2p_path());
    REQUIRE(amp.sparamLoaded());

    SignalGeneratorEngine gen(1, graph);
    gen.addTone(100e6, -40.0);
    gen.update(0.0);

    amp.setOIP2_dBm(40.0);
    amp.setOIP3_dBm(30.0);
    amp.setEnableNonlinear(true);
    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() >= 3);

    bool found_h2 = false, found_h3 = false;
    for (const auto &t : out.tones) {
        if (std::abs(t.freq_Hz - 200e6) < 1.0)
            found_h2 = true;
        if (std::abs(t.freq_Hz - 300e6) < 1.0)
            found_h3 = true;
    }
    REQUIRE(found_h2);
    REQUIRE(found_h3);
}

TEST_CASE("Amplifier S-param handles bad file gracefully", "[amp][sparam]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath("/nonexistent/file.s2p");
    REQUIRE(!amp.sparamLoaded());
    REQUIRE(!amp.sparamMode());
    amp.update(0.0); // should not crash
}

TEST_CASE("Amplifier clamps negative noise figure to 0 dB", "[amp][nf]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);

    amp.setNF_dB(-5.0);
    REQUIRE(amp.nf_dB() == Approx(0.0));

    amp.setNF_dB(-100.0);
    REQUIRE(amp.nf_dB() == Approx(0.0));

    // Positive values still work
    amp.setNF_dB(3.0);
    REQUIRE(amp.nf_dB() == Approx(3.0));
}

TEST_CASE("Amplifier clamps OIP2 and OIP3 to >= -30 dBm", "[amp][nonlinear]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);

    // Extreme negative values should be clamped
    amp.setOIP2_dBm(-100.0);
    REQUIRE(amp.oip2_dBm() == Approx(-30.0));

    amp.setOIP3_dBm(-100.0);
    REQUIRE(amp.oip3_dBm() == Approx(-30.0));

    // Boundary value
    amp.setOIP2_dBm(-30.0);
    REQUIRE(amp.oip2_dBm() == Approx(-30.0));

    amp.setOIP3_dBm(-30.0);
    REQUIRE(amp.oip3_dBm() == Approx(-30.0));

    // Normal positive values still work
    amp.setOIP2_dBm(40.0);
    REQUIRE(amp.oip2_dBm() == Approx(40.0));

    amp.setOIP3_dBm(30.0);
    REQUIRE(amp.oip3_dBm() == Approx(30.0));
}

TEST_CASE("Amplifier S-param uses per-bin passive noise over a wide sweep", "[amp][sparam][nf]") {
    // Two-point steep device: S21 = +20 dB at 1 GHz, -20 dB at 10 GHz. The edge value is
    // held above 10 GHz, so each bin must use its own S21 power gain, not a grid-wide mean.
    const auto path = test_temp_paths::kProcessTempRoot.root() / "steep_amp_nf.s2p";
    {
        std::ofstream f(path);
        f << "# Hz S RI R 50\n"
          << "1000000000 0 0 10 0 0 0 0 0\n"
          << "10000000000 0 0 0.1 0 0 0 0 0\n";
    }

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(path.string());
    REQUIRE(amp.sparamMode());
    std::filesystem::remove(path);
    amp.setNF_dB(3.0);

    Spectrum in;
    in.frequencies = {1e9, 5e9, 10e9, 19.99e9};
    in.noise_total_W.assign(in.frequencies.size(), k * T);
    amp.node().inputs[0] = &in;
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.noise_added_W.size() == in.frequencies.size());
    for (size_t i = 0; i < in.frequencies.size(); ++i) {
        const double gain = std::norm(amp.sparamData().interpolate(in.frequencies[i], 2));
        const double expected_W_per_Hz = k * T * (1.0 - gain);
        const double noise_factor = out.noise_total_W[i] / (gain * k * T);
        CHECK(10.0 * std::log10(noise_factor) == Approx(-10.0 * std::log10(gain)).margin(1e-10));
        CHECK(out.noise_added_W[i] == Approx(expected_W_per_Hz).margin(1e-30));
    }
    Spectrum zero_input;
    zero_input.frequencies = in.frequencies;
    zero_input.noise_total_W.assign(zero_input.frequencies.size(), 0.0);
    amp.node().inputs[0] = &zero_input;
    amp.update(0.0);
    for (size_t i = 0; i < zero_input.frequencies.size(); ++i) {
        CHECK(out.noise_total_W[i] >= 0.0);
        if (i < 2) {
            CHECK(out.noise_W[i] == 0.0);
            CHECK(out.noise_added_W[i] == 0.0);
            CHECK(out.noise_total_W[i] == 0.0);
        }
    }
    {
        std::ofstream f(path);
        f << "# Hz S RI R 50\n1e9 0 0 1e10 0 0 0 0 0\n";
    }
    amp.setSParamFilepath(path.string());
    std::filesystem::remove(path);
    Spectrum high_gain_input;
    high_gain_input.frequencies = {1e9, 2e9};
    high_gain_input.noise_total_W = {k * T, k * T};
    amp.node().inputs[0] = &high_gain_input;
    amp.update(0.0);
    const double high_gain = std::norm(amp.sparamData().interpolate(1e9, 2));
    const double high_gain_noise_factor = out.noise_total_W[0] / (high_gain * k * T);
    CHECK(10.0 * std::log10(high_gain_noise_factor) == Approx(-200.0).margin(1e-8));
    CHECK(out.noise_total_W[0] == Approx(k * T).margin(1e-30));
}
