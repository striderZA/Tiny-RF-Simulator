#include "node_graph_engine.h"
#include "s_parameter_data.h"
#include "spectrum.h"
#include "splitter4_engine.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>

using Catch::Matchers::WithinAbs;

namespace {

constexpr double kT = 1.3806e-23 * 290.0;
constexpr double kQuarterDb = 6.020599913279624;

Spectrum buildTestSpectrum(double freq_Hz, double power_dBm, double phase_deg) {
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

// Row-major Touchstone file. Pair index = row * ports + col, (row, col) = (output, input).
// Column 0 is the input; row k+1 is output k. `couplings[k]` is {mag, phase_deg} for output k.
std::filesystem::path writeSplitterS5p(const std::string &tag,
                                       const std::vector<std::pair<double, double>> &couplings) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("split4_s5p_" + tag + "_" + test_temp_paths::processTag() + ".s5p");
    std::ofstream file(path);
    file << "# Hz S MA R 50\n";
    for (const char *freq : {"5e8", "5e9"}) {
        file << freq;
        for (int pair = 0; pair < 25; ++pair) {
            double mag = 0.0, ph = 0.0;
            const int row = pair / 5;
            const int col = pair % 5;
            if (col == 0 && row >= 1 && row <= 4) {
                mag = couplings[row - 1].first;
                ph = couplings[row - 1].second;
            }
            file << ' ' << mag << ' ' << ph;
        }
        file << '\n';
    }
    return path;
}

std::filesystem::path writeSplitterS3p(const std::string &tag) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("split4_s3p_" + tag + "_" + test_temp_paths::processTag() + ".s3p");
    std::ofstream file(path);
    file << "# Hz S MA R 50\n";
    for (const char *freq : {"5e8", "5e9"})
        file << freq << " 0 0 0 0 0 0 0.7071 0 0 0 0 0 0.7071 0 0 0 0 0\n";
    return path;
}

} // namespace

TEST_CASE("Splitter4: manual mode gives every output a quarter of input power", "[splitter4]") {
    NodeGraphEngine graph;
    Splitter4Engine splitter(1, graph);
    REQUIRE(splitter.numOutputPins() == 4);
    REQUIRE(splitter.node().outputs.size() == 4);

    Spectrum in = buildTestSpectrum(1e9, -10.0, 30.0);
    in.noise_total_W.assign(3, kT);
    splitter.node().inputs[0] = &in;
    splitter.update(0.016);

    for (size_t o = 0; o < 4; ++o) {
        const auto &out = splitter.node().outputs[o];
        REQUIRE(out.tones.size() == 1);
        REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-10.0 - kQuarterDb, 1e-6));
        REQUIRE_THAT(out.tones[0].phase_deg, WithinAbs(30.0, 1e-9));
        REQUIRE(out.frequencies == in.frequencies);
        REQUIRE(out.fs_Hz == in.fs_Hz);
        REQUIRE(out.noise_total_W.size() == 3);
        for (size_t i = 0; i < 3; ++i) {
            REQUIRE(out.noise_W[i] == Catch::Approx(0.25 * kT).margin(1e-30));
            REQUIRE(out.noise_added_W[i] == Catch::Approx(0.75 * kT).margin(1e-30));
            REQUIRE(out.noise_total_W[i] == Catch::Approx(kT).margin(1e-30));
        }
    }
}

TEST_CASE("Splitter4: manual mode preserves input phase per bin on every output",
          "[splitter4][phase]") {
    NodeGraphEngine graph;
    Splitter4Engine splitter(1, graph);

    Spectrum in = buildTestSpectrum(1e9, -10.0, 0.0);
    in.phase_deg = {10.0, -20.0, 45.0};
    splitter.node().inputs[0] = &in;
    splitter.update(0.016);

    for (size_t o = 0; o < 4; ++o) {
        const auto &out = splitter.node().outputs[o];
        REQUIRE(out.phase_deg.size() == 3);
        REQUIRE_THAT(out.phase_deg[0], WithinAbs(10.0, 1e-9));
        REQUIRE_THAT(out.phase_deg[1], WithinAbs(-20.0, 1e-9));
        REQUIRE_THAT(out.phase_deg[2], WithinAbs(45.0, 1e-9));
    }
}

TEST_CASE("Splitter4: S-param mode routes each output through its own 5-port coupling",
          "[splitter4][sparam]") {
    // Outputs 0..3: |S| = 0.5 at 0, 90, -45, 135 degrees. Each branch sees the same
    // magnitude for the constant-gain file, but its own phase.
    const std::vector<std::pair<double, double>> couplings = {
        {0.5, 0.0}, {0.5, 90.0}, {0.5, -45.0}, {0.5, 135.0}};
    const auto path = writeSplitterS5p("per_output", couplings);

    NodeGraphEngine graph;
    Splitter4Engine splitter(1, graph);
    splitter.setSParamFilepath(path.string());
    REQUIRE(splitter.sparamMode());
    REQUIRE(splitter.sparamLoaded());
    REQUIRE(splitter.sparamData().numPorts() == 5);

    Spectrum in = buildTestSpectrum(1e9, -10.0, 30.0);
    in.noise_total_W.assign(3, kT);
    in.phase_deg.assign(3, 30.0);
    splitter.node().inputs[0] = &in;
    splitter.update(0.016);

    const double expected_phase[] = {30.0, 120.0, -15.0, 165.0};
    for (size_t o = 0; o < 4; ++o) {
        const auto &out = splitter.node().outputs[o];
        REQUIRE(out.tones.size() == 1);
        REQUIRE_THAT(out.tones[0].power_dBm, WithinAbs(-10.0 - 6.0206, 1e-3));
        REQUIRE_THAT(out.tones[0].phase_deg, WithinAbs(expected_phase[o], 1e-6));
        REQUIRE_THAT(out.phase_deg[0], WithinAbs(expected_phase[o], 1e-6));
        for (size_t i = 0; i < 3; ++i) {
            REQUIRE(out.noise_W[i] == Catch::Approx(0.25 * kT).margin(1e-30));
            REQUIRE(out.noise_added_W[i] == Catch::Approx(0.75 * kT).margin(1e-30));
        }
    }
}

TEST_CASE("Splitter4: S-param mode reads distinct magnitudes for distinct outputs",
          "[splitter4][sparam]") {
    const std::vector<std::pair<double, double>> couplings = {
        {1.0, 0.0}, {0.5, 0.0}, {0.25, 0.0}, {0.125, 0.0}};
    const auto path = writeSplitterS5p("per_mag", couplings);

    NodeGraphEngine graph;
    Splitter4Engine splitter(1, graph);
    splitter.setSParamFilepath(path.string());

    Spectrum in = buildTestSpectrum(1e9, -10.0, 0.0);
    splitter.node().inputs[0] = &in;
    splitter.update(0.016);

    REQUIRE_THAT(splitter.node().outputs[0].tones[0].power_dBm, WithinAbs(-10.0, 1e-3));
    REQUIRE_THAT(splitter.node().outputs[1].tones[0].power_dBm, WithinAbs(-16.0206, 1e-3));
    REQUIRE_THAT(splitter.node().outputs[2].tones[0].power_dBm, WithinAbs(-22.0412, 1e-3));
    REQUIRE_THAT(splitter.node().outputs[3].tones[0].power_dBm, WithinAbs(-28.0618, 1e-3));
}

TEST_CASE("Splitter4: a 3-port file is refused and manual mode is used", "[splitter4][sparam]") {
    const auto path = writeSplitterS3p("reject");

    NodeGraphEngine graph;
    Splitter4Engine splitter(1, graph);
    splitter.setSParamFilepath(path.string());
    REQUIRE_FALSE(splitter.sparamMode());

    Spectrum in = buildTestSpectrum(1e9, -10.0, 0.0);
    splitter.node().inputs[0] = &in;
    splitter.update(0.016);

    for (size_t o = 0; o < 4; ++o)
        REQUIRE_THAT(splitter.node().outputs[o].tones[0].power_dBm,
                     WithinAbs(-10.0 - kQuarterDb, 1e-6));
}

TEST_CASE("Splitter4: S-param mode and file path survive serialization", "[splitter4][persist]") {
    const std::vector<std::pair<double, double>> couplings = {
        {0.5, 0.0}, {0.5, 0.0}, {0.5, 0.0}, {0.5, 0.0}};
    const auto path = writeSplitterS5p("persist", couplings);

    NodeGraphEngine graph;
    Splitter4Engine original(1, graph);
    original.setSParamFilepath(path.string());
    const auto saved = original.serialize();

    Splitter4Engine restored(2, graph);
    restored.deserialize(saved);
    REQUIRE(restored.sparamMode());
    REQUIRE(restored.sparamLoaded());
    REQUIRE(restored.sparamFilepath() == path.string());
    REQUIRE(restored.serialize() == saved);
}
