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

// 5-port file: flat, with S(out, in_i) = amplitude[i] on port 4 (row-major pair index 4*5 + i).
std::filesystem::path write5PortS(const double amplitude[4]) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("combiner4_" + test_temp_paths::processTag() + ".s5p");
    std::ofstream file(path);
    file << "# Hz S RI R 50\n";
    for (const char *freq : {"5e8", "5e9"}) {
        file << freq;
        for (int pair = 0; pair < 25; ++pair) {
            const bool drive = pair >= 20 && pair < 24;
            file << (drive ? ' ' + std::to_string(amplitude[pair - 20]) : std::string(" 0"))
                 << " 0";
        }
        file << '\n';
    }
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
