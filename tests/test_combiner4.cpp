#include "combiner4_engine.h"
#include "node_graph_engine.h"
#include "s_parameter_data.h"
#include "spectrum.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

using Catch::Matchers::WithinAbs;

namespace {

constexpr double kT = 1.3806e-23 * 290.0;
constexpr double kLossDb = 6.020599913279624;

Spectrum buildTone(double freq_Hz, double power_dBm, double phase_deg) {
    Spectrum s;
    s.frequencies = {1e9, 2e9, 3e9};
    s.tones = {{freq_Hz, power_dBm, phase_deg}};
    s.noise_W.assign(3, 1e-21);
    s.noise_added_W.assign(3, 0.0);
    s.noise_total_W.assign(3, 1e-21);
    s.phase_deg.assign(3, 0.0);
    s.fs_Hz = 1e9;
    return s;
}

// Flat, non-reciprocal S51–S54: distinct magnitude and phase on each input path.
std::filesystem::path write5PortS() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("combiner4_" + test_temp_paths::processTag() + ".s5p");
    std::ofstream file(path);
    file << "# Hz S RI R 50\n";
    constexpr const char *flat[] = {" 0 0.5", " -0.25 0", " 0 -0.125", " 0.0625 0"};
    constexpr const char *near_unity[] = {" 0.8 0", " 0.5999999999999999 0", " 0 0", " 0 0"};
    constexpr const char *above_unity[] = {" 0.8 0", " 0.61 0", " 0 0", " 0 0"};
    const auto row = [&](const char *frequency, const char *const(&forward)[4]) {
        file << frequency;
        for (int pair = 0; pair < 25; ++pair)
            file << (pair >= 20 && pair < 24 ? forward[pair - 20] : " 0 0");
        file << '\n';
    };
    row("5e8", flat);
    row("5e9", flat);
    row("6e9", near_unity);
    row("7e9", above_unity);
    return path;
}

} // namespace

TEST_CASE("Combiner4: identity and pins", "[combiner4]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);
    REQUIRE(combiner.type_name() == "combiner_4to1");
    REQUIRE(combiner.numInputPins() == 4);
    REQUIRE(combiner.numOutputPins() == 1);
    REQUIRE(combiner.hoverSummary().find("Combiner 4:1") != std::string::npos);
}

TEST_CASE("Combiner4: four inputs each lose 6.02 dB and all tones are kept", "[combiner4]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);

    Spectrum a = buildTone(1e9, -10.0, 0.0);
    Spectrum b = buildTone(2e9, -20.0, 0.0);
    Spectrum c = buildTone(3e9, -30.0, 0.0);
    Spectrum d = buildTone(1.5e9, -40.0, 0.0);
    combiner.node().inputs[0] = &a;
    combiner.node().inputs[1] = &b;
    combiner.node().inputs[2] = &c;
    combiner.node().inputs[3] = &d;
    combiner.update(0.0);

    const auto &out = combiner.node().outputs[0];
    REQUIRE(out.tones.size() == 4);
    REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-10.0 - kLossDb, 1e-9));
    REQUIRE_THAT(out.tones[1].power_dBm, WithinAbs(-20.0 - kLossDb, 1e-9));
    REQUIRE_THAT(out.tones[2].power_dBm, WithinAbs(-30.0 - kLossDb, 1e-9));
    REQUIRE_THAT(out.tones[3].power_dBm, WithinAbs(-40.0 - kLossDb, 1e-9));
    REQUIRE(out.frequencies == a.frequencies);
}

TEST_CASE("Combiner4: the fourth input reaches the output", "[combiner4]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);

    Spectrum d = buildTone(2e9, -10.0, 0.0);
    combiner.node().inputs[3] = &d;
    combiner.update(0.0);

    const auto &out = combiner.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-10.0 - kLossDb, 1e-9));
}

TEST_CASE("Combiner4: in-phase copies add coherently, opposite copies cancel",
          "[combiner4][phase]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);

    Spectrum a = buildTone(1e9, -10.0, 0.0);
    Spectrum b = buildTone(1e9, -10.0, 180.0);
    Spectrum c = buildTone(1e9, -10.0, 0.0);
    Spectrum d = buildTone(1e9, -10.0, 180.0);
    combiner.node().inputs[0] = &a;
    combiner.node().inputs[1] = &b;
    combiner.node().inputs[2] = &c;
    combiner.node().inputs[3] = &d;
    combiner.update(0.0);

    // Two in-phase and two opposite copies at one frequency: the coherent sum cancels.
    const auto &out = combiner.node().outputs[0];
    REQUIRE(out.tones.size() == 4);
    REQUIRE(coherentToneWatts(out.tones).front().second == Catch::Approx(0.0).margin(1e-30));

    // Drop the opposite-phase input: the remaining two in-phase copies add to +6.02 dB.
    combiner.node().inputs[1] = nullptr;
    combiner.node().inputs[3] = nullptr;
    combiner.update(0.0);
    const auto &pair = combiner.node().outputs[0];
    REQUIRE(pair.tones.size() == 2);
    const double single_W = std::pow(10.0, (-10.0 - kLossDb - 30.0) / 10.0);
    REQUIRE_THAT(coherentToneWatts(pair.tones).front().second / single_W,
                 WithinAbs(2.0 * 2.0, 1e-9)); // amplitudes add: (2*sqrt(P))^2 = 4P
}

TEST_CASE("Combiner4: missing inputs are passive terminations", "[combiner4][noise]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);

    Spectrum a = buildTone(1e9, -10.0, 0.0);
    a.noise_total_W.assign(3, kT);
    combiner.node().inputs[0] = &a;
    combiner.update(0.0);

    // One kT input at 1/4 plus three absent 290 K terminations at 1/4 each: kT in total.
    const auto &out = combiner.node().outputs[0];
    REQUIRE(out.noise_total_W.size() == 3);
    for (double density : out.noise_total_W)
        REQUIRE(density / kT == Catch::Approx(1.0).epsilon(1e-9));
}

TEST_CASE("Combiner4: an empty wired input is not a thermal termination", "[combiner4][noise]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);
    Spectrum source = buildTone(1e9, -10.0, 0.0);
    source.noise_total_W.assign(3, kT);
    Spectrum empty;
    empty.is_complex_baseband = true;
    combiner.node().inputs[0] = &empty;
    combiner.node().inputs[3] = &source;
    combiner.update(0.0);

    const auto &out = combiner.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    CHECK(out.frequencies == source.frequencies);
    CHECK_FALSE(out.is_complex_baseband);
    CHECK(out.fs_Hz == source.fs_Hz);
    CHECK_THAT(out.noise_total_W.at(0), WithinAbs(0.75 * kT, 1e-33));

    const auto generation = out.generation;
    source.noise_total_W[0] = 2.0 * kT;
    source.bumpGeneration();
    combiner.update(0.0);
    const auto recomputed = out.generation;
    CHECK(recomputed > generation);
    CHECK_THAT(out.noise_total_W.at(0), WithinAbs(kT, 1e-33));
    combiner.update(0.0);
    CHECK(out.generation == recomputed);
}

TEST_CASE("Combiner4: all four inputs present leave no thermal add", "[combiner4][noise]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);

    Spectrum in[4];
    for (int i = 0; i < 4; ++i) {
        in[i] = buildTone(1e9, -10.0, 0.0);
        in[i].noise_total_W.assign(3, kT);
        combiner.node().inputs[i] = &in[i];
    }
    combiner.update(0.0);

    const auto &out = combiner.node().outputs[0];
    for (size_t bin = 0; bin < 3; ++bin) {
        REQUIRE_THAT(out.noise_added_W[bin], WithinAbs(0.0, 1e-30));
        REQUIRE(out.noise_total_W[bin] / kT == Catch::Approx(1.0).epsilon(1e-9));
    }
}

TEST_CASE("Combiner4: refuses inputs on different frequency grids", "[combiner4]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);

    Spectrum a = buildTone(1e9, -10.0, 0.0);
    Spectrum b;
    b.frequencies = {10e9, 11e9, 12e9};
    b.noise_W.assign(3, 0.0);
    b.noise_added_W.assign(3, 0.0);
    b.noise_total_W = {1e-20, 0.0, 0.0};
    b.phase_deg.assign(3, 0.0);
    b.fs_Hz = 1e9;
    combiner.node().inputs[0] = &a;
    combiner.node().inputs[2] = &b;
    combiner.update(0.0);

    const auto &out = combiner.node().outputs[0];
    REQUIRE(out.tones.empty());
    REQUIRE(combiner.hoverSummary().find("REFUSED") != std::string::npos);
    for (double n : out.noise_total_W)
        REQUIRE(n == 0.0);
}

TEST_CASE("Combiner4: refuses complex-baseband input combined with RF input", "[combiner4]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);

    Spectrum adc = buildTone(1e9, -10.0, 0.0);
    adc.is_complex_baseband = true;
    Spectrum rf = buildTone(1e9, -20.0, 0.0);
    combiner.node().inputs[1] = &adc;
    combiner.node().inputs[3] = &rf;
    combiner.update(0.0);

    REQUIRE(combiner.node().outputs[0].tones.empty());
    REQUIRE(combiner.node().outputs[0].is_complex_baseband);
}

TEST_CASE("Combiner4: S-param mode applies per-input 5-port gains", "[combiner4][sparam]") {
    const auto path = write5PortS();

    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);
    combiner.setSParamFilepath(path.string());
    REQUIRE(combiner.sparamMode());

    Spectrum in[4];
    for (int i = 0; i < 4; ++i) {
        in[i] = buildTone(1e9, -10.0, 10.0);
        in[i].frequencies.push_back(4e9);
        in[i].noise_total_W.assign(4, 0.0);
        in[i].noise_total_W[i] = 1e-21;
        combiner.node().inputs[i] = &in[i];
    }
    in[0].phase_deg[0] = 30.0;
    combiner.update(0.0);

    const auto &out = combiner.node().outputs[0];
    REQUIRE(out.tones.size() == 4);
    constexpr double phases[] = {100.0, 190.0, -80.0, 10.0};
    constexpr double gains[] = {0.25, 0.0625, 0.015625, 0.00390625};
    for (int i = 0; i < 4; ++i) {
        CAPTURE(i);
        CHECK_THAT(out.tones[i].power_dBm, WithinAbs(-10.0 - (i + 1) * kLossDb, 1e-9));
        CHECK_THAT(out.tones[i].phase_deg, WithinAbs(phases[i], 1e-9));
        CHECK_THAT(out.noise_W.at(i), WithinAbs(gains[i] * 1e-21, 1e-33));
        CHECK_THAT(out.noise_added_W.at(i), WithinAbs((171.0 / 256.0) * kT, 1e-33));
    }
    CHECK_THAT(out.phase_deg.at(0), WithinAbs(120.0, 1e-9));

    for (auto &input : in) {
        input.frequencies = {6e9, 7e9};
        input.bumpGeneration();
    }
    combiner.update(0.0);
    // Four-way sums gains first: the 6 GHz sum rounds to unity, and 7 GHz is above unity.
    CHECK(out.noise_added_W == std::vector<double>{0.0, 0.0});
    std::filesystem::remove(path);
}

TEST_CASE("Combiner4: S-param mode refuses a 3-port file", "[combiner4][sparam]") {
    NodeGraphEngine graph;
    Combiner4Engine combiner(1, graph);
    combiner.setSParamFilepath(std::string(PROJECT_SOURCE_DIR) +
                               "/component_data/splitters/mpd-0226ch/MPD-0226CH_CH_25C_F.s3p");
    REQUIRE_FALSE(combiner.sparamMode());
}
