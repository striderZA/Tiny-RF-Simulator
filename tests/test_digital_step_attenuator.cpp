#include "digital_step_attenuator_engine.h"
#include "node_graph_engine.h"
#include "spectrum.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace {

Spectrum buildTestSpectrum(double freq_Hz, double power_dBm) {
    Spectrum s;
    s.frequencies = {1e9, 2e9, 3e9};
    s.tones = {{freq_Hz, power_dBm, 0.0}};
    s.noise_W.assign(3, 1e-21);
    s.noise_added_W.assign(3, 0.0);
    s.noise_total_W.assign(3, 1e-21);
    s.phase_deg.assign(3, 0.0);
    s.fs_Hz = 0.0;
    return s;
}

constexpr double TEST_K = 1.3806e-23;
constexpr double TEST_T = 290.0;

// Independent oracle for the power conversion — not the engine's helpers.
double dbToLin(double dB) { return std::pow(10.0, -dB / 10.0); }

} // namespace

// ZX76-31R5A-PN+ datasheet defaults (Mini-Circuits): 6-bit parallel control,
// 0.5 dB step, 0-31.5 dB range, 1.4 dB typ insertion loss at zero code
// (DC-1 GHz, 2.0 dB max).
TEST_CASE("Digital step attenuator: defaults match the ZX76-31R5A-PN+",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);

    CHECK(att.type_name() == std::string_view("digital_step_attenuator"));
    CHECK(att.bitDepth() == 6);
    CHECK(att.stepSize_dB() == Catch::Approx(0.5));
    CHECK(att.refInsertionLoss_dB() == Catch::Approx(1.4));
    CHECK(att.code() == 0);
    CHECK(att.maxCode() == 63);
    CHECK(att.attenuation() == Catch::Approx(1.4));
    CHECK(att.numInputPins() == 1);
    REQUIRE(att.node().outputs.size() == 1);
    CHECK(att.inputPinId() != -1);

    // The graph label must start with the registry label_prefix so the canvas
    // resolves NodeKind::DigitalStepAttenuator, not the Attenuator glyph.
    const GraphNode &node = graph.nodes()[0];
    CHECK(node.label.rfind("Digital Step Attenuator", 0) == 0);
}

TEST_CASE("Digital step attenuator: attenuation is ref loss plus code times step",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);

    att.setRefInsertionLoss(2.0);
    att.setStepSize(1.0);
    att.setCode(11);
    CHECK(att.totalAttenuation_dB() == Catch::Approx(13.0));
    CHECK(att.attenuation() == Catch::Approx(13.0));

    // Zero code keeps only the reference insertion loss.
    att.setCode(0);
    CHECK(att.totalAttenuation_dB() == Catch::Approx(2.0));
}

TEST_CASE("Digital step attenuator: tones get the total attenuation", "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setRefInsertionLoss(1.4);
    att.setStepSize(0.5);
    att.setCode(63); // ZX76 maximum: 31.5 dB of programmed attenuation.

    Spectrum in = buildTestSpectrum(1e9, 0.0);
    att.node().inputs[0] = &in;
    att.update(0.0);

    const Spectrum &out = att.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    CHECK(out.tones[0].freq_Hz == Catch::Approx(1e9));
    CHECK(out.tones[0].power_dBm == Catch::Approx(-32.9).margin(1e-9));
}

TEST_CASE("Digital step attenuator: passive thermal noise is kT(1-G)",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setRefInsertionLoss(1.4);
    att.setStepSize(0.5);
    att.setCode(31);

    Spectrum in = buildTestSpectrum(1e9, -10.0);
    att.node().inputs[0] = &in;
    att.update(0.0);

    const double atten = 1.4 + 31 * 0.5;
    const double g = dbToLin(atten);
    const Spectrum &out = att.node().outputs[0];
    for (size_t i = 0; i < out.noise_total_W.size(); ++i) {
        CHECK(out.noise_W[i] == Catch::Approx(g * 1e-21).epsilon(1e-12));
        CHECK(out.noise_added_W[i] == Catch::Approx(TEST_K * TEST_T * (1.0 - g)).epsilon(1e-12));
        CHECK(out.noise_total_W[i] ==
              Catch::Approx(g * 1e-21 + TEST_K * TEST_T * (1.0 - g)).epsilon(1e-12));
    }
}

TEST_CASE("Digital step attenuator: code change recomputes on the next update",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setCode(0);

    Spectrum in = buildTestSpectrum(1e9, 0.0);
    att.node().inputs[0] = &in;
    att.update(0.0);
    CHECK(att.node().outputs[0].tones[0].power_dBm == Catch::Approx(-1.4).margin(1e-9));

    att.setCode(4);
    att.update(0.0);
    CHECK(att.node().outputs[0].tones[0].power_dBm == Catch::Approx(-3.4).margin(1e-9));
}

TEST_CASE("Digital step attenuator: clean engine skips recomputation",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);

    Spectrum in = buildTestSpectrum(1e9, 0.0);
    att.node().inputs[0] = &in;

    att.update(0.016);
    const uint64_t gen1 = att.node().outputs[0].generation;
    att.update(0.016);
    const uint64_t gen2 = att.node().outputs[0].generation;
    REQUIRE(gen1 == gen2);
}

TEST_CASE("Digital step attenuator: code and bit depth clamp to their ranges",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);

    att.setCode(63);
    CHECK(att.code() == 63);
    att.setCode(64);
    CHECK(att.code() == 63);
    att.setCode(-5);
    CHECK(att.code() == 0);

    // Shrinking the bit depth re-clamps the stored code.
    att.setCode(40);
    att.setBitDepth(3);
    CHECK(att.bitDepth() == 3);
    CHECK(att.maxCode() == 7);
    CHECK(att.code() == 7);

    // Bit depth itself is bounded 1..16.
    att.setBitDepth(0);
    CHECK(att.bitDepth() == 1);
    att.setBitDepth(17);
    CHECK(att.bitDepth() == 16);
    CHECK(att.maxCode() == 65535);

    // Step and reference loss clamp to non-negative ranges.
    att.setStepSize(-1.0);
    CHECK(att.stepSize_dB() == Catch::Approx(0.0));
    att.setRefInsertionLoss(-2.0);
    CHECK(att.refInsertionLoss_dB() == Catch::Approx(0.0));
}

TEST_CASE("Digital step attenuator: serialize and deserialize round-trip state",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setBitDepth(4);
    att.setStepSize(2.5);
    att.setRefInsertionLoss(0.8);
    att.setCode(9);

    const nlohmann::json state = att.serialize();
    CHECK(state.at("bit_depth").get<int>() == 4);
    CHECK(state.at("step_dB").get<double>() == Catch::Approx(2.5));
    CHECK(state.at("ref_loss_dB").get<double>() == Catch::Approx(0.8));
    CHECK(state.at("code").get<int>() == 9);

    DigitalStepAttenuatorEngine restored(2, graph);
    restored.deserialize(state);
    CHECK(restored.bitDepth() == 4);
    CHECK(restored.stepSize_dB() == Catch::Approx(2.5));
    CHECK(restored.refInsertionLoss_dB() == Catch::Approx(0.8));
    CHECK(restored.code() == 9);
    CHECK(restored.attenuation() == Catch::Approx(0.8 + 9 * 2.5));

    // Missing keys keep the engine's current state.
    restored.deserialize({{"code", 3}});
    CHECK(restored.bitDepth() == 4);
    CHECK(restored.code() == 3);

    // Out-of-range values clamp like the setters do (code 999999 exceeds the
    // 16-bit range; a value below maxCode stays as-is).
    restored.deserialize(
        {{"bit_depth", 99}, {"code", 999999}, {"step_dB", -1.0}, {"ref_loss_dB", -1.0}});
    CHECK(restored.bitDepth() == 16);
    CHECK(restored.code() == 65535);
    CHECK(restored.stepSize_dB() == Catch::Approx(0.0));
    CHECK(restored.refInsertionLoss_dB() == Catch::Approx(0.0));
}

TEST_CASE("Digital step attenuator: hover summary names the code and attenuation",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setCode(21);
    const std::string summary(att.hoverSummary());
    CHECK(summary.find("11.9") != std::string::npos); // 1.4 + 21*0.5
    CHECK(summary.find("21") != std::string::npos);
}

TEST_CASE("DSA nonlinearity uses the active step's output power",
          "[digital_step_attenuator][dsa_nonlinear]") {
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    Spectrum input = buildTestSpectrum(1e9, 4.0);
    input.tones.push_back({1.2e9, 4.0, 0.0});
    att.node().inputs[0] = &input;

    const auto &out = att.node().outputs[0];
    const auto check_im3 = [&](double frequency, double power) {
        const auto product =
            std::find_if(out.tones.begin(), out.tones.end(), [&](const auto &tone) {
                return tone.is_distortion && std::abs(tone.freq_Hz - frequency) < 1.0;
            });
        REQUIRE(product != out.tones.end());
        CHECK(product->power_dBm == Catch::Approx(power).margin(1e-8));
    };

    SECTION("Ideal code loss precedes P1dB compression and IM3") {
        att.deserialize({{"ref_loss_dB", 2.0}, {"code", 4}});
        att.update(0);
        REQUIRE(out.tones.size() == 2);
        CHECK(out.tones[0].power_dBm == Catch::Approx(0.0));
        const auto noise = out.noise_total_W;

        att.deserialize({{"enable_nonlinear", true}, {"p1db_dBm", 0.0}});
        att.update(0);
        REQUIRE(out.tones.size() == 8);
        CHECK(out.tones[0].power_dBm == Catch::Approx(-1.0).margin(0.03));
        CHECK(out.noise_total_W == noise);
        check_im3(0.8e9, -19.2);
        check_im3(1.4e9, -19.2);

        const auto generation = out.generation;
        att.update(0);
        CHECK(out.generation == generation);
        CHECK(out.tones[0].power_dBm == Catch::Approx(-1.0).margin(0.03));
        REQUIRE(out.tones.size() == 8);

        att.setCode(12);
        att.update(0);
        REQUIRE(out.tones.size() == 8);
        CHECK(out.tones[0].power_dBm == Catch::Approx(-4.39).margin(0.02));
        check_im3(0.8e9, -31.2);
    }

    SECTION("Measured code uses each fundamental's S21, not nominal loss") {
        const auto six = test_temp_paths::kProcessTempRoot.root() / "nonlinear-code-6.s2p";
        const auto twelve = test_temp_paths::kProcessTempRoot.root() / "nonlinear-code-12.s2p";
        std::ofstream(six) << "# GHz S DB R 50\n1 -100 0 -3 30 -100 0 -100 0\n"
                              "1.2 -100 0 -6 45 -100 0 -100 0\n";
        std::ofstream(twelve) << "# GHz S DB R 50\n1 -100 0 -8 -30 -100 0 -100 0\n"
                                 "1.2 -100 0 -10 -45 -100 0 -100 0\n";
        const auto recipe = nlohmann::json::array(
            {{{"code", 6}, {"file", six.string()}}, {{"code", 12}, {"file", twelve.string()}}});
        REQUIRE(att.importMeasuredStates(recipe).empty());
        input.tones[0].power_dBm = 3.0;
        input.tones[1].power_dBm = 6.0;
        att.deserialize(
            {{"code", 6}, {"enable_nonlinear", true}, {"oip3_dBm", 10.0}, {"p1db_dBm", -10.0}});
        att.update(0);
        REQUIRE(out.tones.size() == 8);
        CHECK(out.tones[0].power_dBm == Catch::Approx(-0.91515));
        CHECK(out.tones[1].power_dBm == Catch::Approx(-0.91515));
        CHECK(out.tones[0].phase_deg == Catch::Approx(30.0));
        check_im3(0.8e9, -20.0);
        check_im3(1.4e9, -20.0);

        att.setCode(12);
        att.update(0);
        REQUIRE(out.tones.size() == 8);
        CHECK(out.tones[0].power_dBm == Catch::Approx(-5.279).margin(0.002));
        CHECK(out.tones[1].power_dBm == Catch::Approx(-4.353).margin(0.002));
        CHECK(out.tones[0].phase_deg == Catch::Approx(-30.0));
        check_im3(0.8e9, -34.0);
        check_im3(1.4e9, -33.0);

        DigitalStepAttenuatorEngine restored(2, graph);
        restored.copyConfigurationFrom(att);
        restored.node().inputs[0] = &input;
        restored.update(0);
        REQUIRE(restored.node().outputs[0].tones.size() == 8);
        CHECK(restored.node().outputs[0].tones[0].power_dBm == Catch::Approx(-5.279).margin(0.002));
        CHECK(restored.serialize().at("p1db_dBm") == -10.0);

        att.setCode(7);
        att.update(0);
        CHECK(out.tones.empty());
    }
}

// Per tests/AGENTS.md Work Guidance: a dirty/clean benchmark, kept in this
// engine's test_passive_components group and skipped by the plain ctest run behind
// --skip-benchmarks; run with: build/bin/test_digital_step_attenuator [bench]
TEST_CASE("Benchmark: DigitalStepAttenuatorEngine update", "[bench][digital_step_attenuator]") {
    SECTION("code change (dirty)") {
        NodeGraphEngine graph;
        DigitalStepAttenuatorEngine att(1, graph);
        Spectrum in = buildTestSpectrum(1e9, -10.0);
        att.node().inputs[0] = &in;
        BENCHMARK("Step attenuator update dirty") {
            att.setCode((att.code() + 1) % (att.maxCode() + 1));
            att.update(0.0);
        };
    }

    SECTION("same input and code (dirty skip)") {
        NodeGraphEngine graph;
        DigitalStepAttenuatorEngine att(1, graph);
        Spectrum in = buildTestSpectrum(1e9, -10.0);
        att.node().inputs[0] = &in;
        att.update(0.0); // prime
        BENCHMARK("Step attenuator update clean (dirty skip)") { att.update(0.0); };
    }
}

TEST_CASE("Measured DSA pins unselected codes and refuses a failed replacement",
          "[digital_step_attenuator][measured_dsa]") {
    const auto root = std::filesystem::temp_directory_path();
    const auto six = root / "dsa-code-6.s2p";
    const auto twelve = root / "dsa-code-12.s2p";
    const auto write = [](const auto &path, double magnitude, double phase) {
        std::ofstream file(path, std::ios::binary);
        file << "# GHz S MA R 50\n1 0 0 " << magnitude << ' ' << phase << " 0 0 0 0\n2 0 0 "
             << magnitude << ' ' << phase << " 0 0 0 0\n";
    };
    write(six, 0.7, 30);
    write(twelve, 0.4, -30);
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine live(1, graph);
    const auto recipe = nlohmann::json::array(
        {{{"code", 6}, {"file", six.string()}}, {{"code", 12}, {"file", twelve.string()}}});
    REQUIRE(live.importMeasuredStates(recipe).empty());
    Spectrum input = buildTestSpectrum(1e9, 0.0);
    live.node().inputs[0] = &input;
    live.setCode(6);
    live.update(0);
    REQUIRE(live.node().outputs[0].tones.size() == 1);
    CHECK(live.node().outputs[0].tones[0].power_dBm == Catch::Approx(-3.0980392));
    CHECK(live.node().outputs[0].tones[0].phase_deg == Catch::Approx(30));
    CHECK(live.node().outputs[0].noise_added_W[0] / (TEST_K * TEST_T) == Catch::Approx(0.51));
    REQUIRE(live.node().outputs[0].out_of_band.size() == 3);
    CHECK(live.node().outputs[0].out_of_band[2]);

    write(twelve, 0.2, 0);
    live.setCode(12);
    live.update(0);
    REQUIRE(live.node().outputs[0].tones.size() == 1);
    CHECK(live.node().outputs[0].tones[0].power_dBm == Catch::Approx(-7.9588002));
    std::ofstream(twelve, std::ios::binary) << "# GHz S MA R 50\n";
    CHECK_FALSE(live.importMeasuredStates(recipe).empty());
    std::ofstream(twelve, std::ios::binary)
        << "[Version]\t2.0\n# GHz S MA R 50\n[Number of Ports] 3\n"
           "[Two-Port Data Order] 21_12\n[Network Data]\n1 0 0 0.4 0 0 0 0 0\n[End]\n";
    CHECK_FALSE(live.importMeasuredStates(recipe).empty());
    REQUIRE(std::filesystem::remove(twelve));
    CHECK_FALSE(live.importMeasuredStates(recipe).empty());
    live.setCode(7);
    live.update(0);
    CHECK(live.node().outputs[0].tones.empty());

    DigitalStepAttenuatorEngine scratch(2, graph);
    scratch.deserialize(live.serialize());
    scratch.restoreFileBackedState(*live.captureFileBackedState());
    scratch.node().inputs[0] = &input;
    scratch.setCode(12);
    scratch.update(0);
    REQUIRE(scratch.node().outputs[0].tones.size() == 1);
    CHECK(scratch.node().outputs[0].tones[0].power_dBm == Catch::Approx(-7.9588002));
}
