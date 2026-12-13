#include "digital_step_attenuator_engine.h"
#include "node_graph_engine.h"
#include "spectrum.h"
#include "test_temp_paths.h"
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

// Per-state measured responses (sparam_states). The files are written under the
// process temp root. Codes 6 and 12 are 3 dB and 6 dB nominal at the 0.5 dB step; their
// S21 values differ in both level and frequency slope, so either state's answer is distinct.
namespace {

std::filesystem::path writeS2p(const std::string &name,
                               const std::vector<std::pair<double, double>> &freq_GHz_s21_dB) {
    const auto dir = std::filesystem::temp_directory_path() / "dsa_sparam_states";
    std::filesystem::create_directories(dir);
    const auto path = dir / name;
    std::ofstream out(path);
    out << "# GHz S DB R 50\n";
    for (const auto &[f, s21] : freq_GHz_s21_dB)
        out << f << " -20 0 " << s21 << " 0 " << s21 << " 0 -20 0\n";
    return path;
}

struct StateFiles {
    std::string six = writeS2p("code6.s2p", {{1.0, -3.4}, {2.0, -3.1}, {3.0, -2.8}}).string();
    std::string twelve = writeS2p("code12.s2p", {{1.0, -6.3}, {2.0, -5.9}, {3.0, -5.6}}).string();
};

// Owns the input spectrum for one test, so the engine's input pointer stays valid across
// calls. Every change bumps the generation, which is what the engine's clean-cache check reads.
struct ToneDriver {
    Spectrum in;
    Spectrum operator()(DigitalStepAttenuatorEngine &att, double tone_Hz, double power_dBm,
                        double noise_W = 1e-21) {
        in = buildTestSpectrum(tone_Hz, power_dBm);
        in.noise_total_W.assign(3, noise_W);
        in.bumpGeneration();
        att.node().inputs[0] = &in;
        att.update(0.0);
        return att.node().outputs[0];
    }
};

} // namespace

TEST_CASE("Digital step attenuator: each state applies only its own measured S21",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}, {12, files.twelve}});

    // Nominal 6 dB would give -4.4 dB at code 6 on top of the file; the file alone is applied.
    att.setCode(6);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Active);
    const Spectrum six_1 = runTone(att, 1e9, 0.0);
    REQUIRE(six_1.tones.size() == 1);
    CHECK(six_1.tones[0].power_dBm == Catch::Approx(-3.4).margin(1e-6));
    const Spectrum six_3 = runTone(att, 3e9, 0.0);
    CHECK(six_3.tones[0].power_dBm == Catch::Approx(-2.8).margin(1e-6));

    // A code change recomputes on the next update with the other file.
    att.setCode(12);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Active);
    const Spectrum twelve_1 = runTone(att, 1e9, 0.0);
    CHECK(twelve_1.tones[0].power_dBm == Catch::Approx(-6.3).margin(1e-6));
    const Spectrum twelve_3 = runTone(att, 3e9, 0.0);
    CHECK(twelve_3.tones[0].power_dBm == Catch::Approx(-5.6).margin(1e-6));
}

TEST_CASE("Digital step attenuator: measured state noise follows |S21|^2",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{12, files.twelve}});
    att.setCode(12);

    // The file gains differ per bin (-6.3, -5.9, -5.6 dB at 1, 2, 3 GHz), so each bin
    // checks its own |S21|^2.
    const Spectrum out = runTone(att, 2e9, -10.0, 1e-21);
    const double s21_dB[3] = {-6.3, -5.9, -5.6};
    REQUIRE(out.noise_total_W.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        const double mag_sq = std::pow(10.0, s21_dB[i] / 10.0);
        CHECK(out.noise_W[i] == Catch::Approx(1e-21 * mag_sq).epsilon(1e-9));
        CHECK(out.noise_added_W[i] ==
              Catch::Approx(TEST_K * TEST_T * (1.0 - mag_sq)).epsilon(1e-9));
        CHECK(out.noise_total_W[i] ==
              Catch::Approx(1e-21 * mag_sq + TEST_K * TEST_T * (1.0 - mag_sq)).epsilon(1e-9));
    }
}

TEST_CASE("Digital step attenuator: an unmapped code fails closed, not to a neighbour",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}});

    att.setCode(12);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Unmapped);
    const Spectrum out = runTone(att, 1e9, 0.0);
    CHECK(out.tones.empty());
    for (double n : out.noise_total_W)
        CHECK(n == 0.0);
    CHECK(att.hoverSummary().find("no S-parameter state") != std::string::npos);
}

TEST_CASE("Digital step attenuator: invalid mapped files are reported and fail closed",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    const auto garbage = std::filesystem::temp_directory_path() / "dsa_sparam_states" / "bad.s2p";
    std::filesystem::create_directories(garbage.parent_path());
    std::ofstream(garbage) << "not touchstone data\n";

    att.setSParamStates({{6, garbage.string()}, {9, ""}});
    att.setCode(6);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Failed);
    CHECK(runTone(att, 1e9, 0.0).tones.empty());
    const auto errors = att.sparamStateErrors();
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].find("code 6") != std::string::npos);
    CHECK(errors[0].find("bad.s2p") != std::string::npos);
    CHECK(errors[1].find("code 9") != std::string::npos);

    // A mapped code with no file must not drop to the ideal model.
    att.setCode(9);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Failed);
    CHECK(runTone(att, 1e9, 0.0).tones.empty());
}

TEST_CASE("Digital step attenuator: duplicate state codes fail both entries",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}, {6, files.twelve}});

    att.setCode(6);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Failed);
    CHECK(runTone(att, 1e9, 0.0).tones.empty());
    CHECK(att.sparamStateErrors().size() == 2);
}

TEST_CASE("Digital step attenuator: empty mapping restores the ideal model",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setCode(6);
    att.setSParamStates({{6, files.six}});
    CHECK(runTone(att, 1e9, 0.0).tones[0].power_dBm == Catch::Approx(-3.4).margin(1e-6));

    att.setSParamStates({});
    CHECK(att.sparamStateStatus() == SparamStateStatus::Ideal);
    CHECK(att.sparamStateFiles().empty());
    CHECK(runTone(att, 1e9, 0.0).tones[0].power_dBm == Catch::Approx(-4.4).margin(1e-9));
    CHECK(att.serialize().contains("sparam_states") == false);
}

TEST_CASE("Digital step attenuator: sparam_states survive serialization",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}, {12, files.twelve}});
    const nlohmann::json saved = att.serialize();

    DigitalStepAttenuatorEngine loaded(2, graph);
    loaded.deserialize(saved);
    const auto files_out = loaded.sparamStateFiles();
    REQUIRE(files_out.size() == 2);
    CHECK(files_out[0] == std::pair<int, std::string>{6, files.six});
    CHECK(files_out[1] == std::pair<int, std::string>{12, files.twelve});

    loaded.setCode(12);
    CHECK(loaded.sparamStateStatus() == SparamStateStatus::Active);
    CHECK(runTone(loaded, 1e9, 0.0).tones[0].power_dBm == Catch::Approx(-6.3).margin(1e-6));
}

TEST_CASE("Digital step attenuator: malformed sparam_states entries keep the mapping present",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    nlohmann::json j = {
        {"code", 6}, {"sparam_states", nlohmann::json::array({{{"sparam_filepath", files.six}}})}};
    att.deserialize(j);
    att.setCode(6);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Unmapped);
    CHECK(runTone(att, 1e9, 0.0).tones.empty());
}

TEST_CASE("Digital step attenuator: a snapshot pins every state, not only the active one",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}, {12, files.twelve}});
    const auto snapshot = att.captureFileBackedState();

    // Rewrite the inactive file, then restore: the snapshot must keep the loaded response.
    writeS2p("code12.s2p", {{1.0, -0.5}, {2.0, -0.5}, {3.0, -0.5}});
    att.setSParamStates({});
    att.restoreFileBackedState(*snapshot);

    att.setCode(12);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Active);
    CHECK(runTone(att, 1e9, 0.0).tones[0].power_dBm == Catch::Approx(-6.3).margin(1e-6));
    att.setCode(6);
    CHECK(runTone(att, 1e9, 0.0).tones[0].power_dBm == Catch::Approx(-3.4).margin(1e-6));
}

TEST_CASE("Digital step attenuator: sparamStateData returns each state's loaded response",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}, {12, files.twelve}, {9, files.six + ".missing"}});

    const SParameterData *six = att.sparamStateData(6);
    const SParameterData *twelve = att.sparamStateData(12);
    REQUIRE(six != nullptr);
    REQUIRE(twelve != nullptr);
    CHECK(six != twelve);
    const auto s21_dB = [](const SParameterData *d) {
        return 20.0 * std::log10(std::abs(d->interpolate(1e9, 2)));
    };
    CHECK(s21_dB(six) == Catch::Approx(-3.4).margin(1e-6));
    CHECK(s21_dB(twelve) == Catch::Approx(-6.3).margin(1e-6));

    // Unmapped, negative, and failed entries have no response.
    CHECK(att.sparamStateData(7) == nullptr);
    CHECK(att.sparamStateData(-1) == nullptr);
    CHECK(att.sparamStateData(9) == nullptr);

    // The programmed-code accessor agrees with the per-code one.
    att.setCode(12);
    CHECK(att.sparamDataPtr() == twelve);
}

TEST_CASE("Digital step attenuator: sparamStateData keeps loaded responses after source change",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}, {12, files.twelve}});

    // Delete one source and overwrite the other; neither change may reach the loaded responses.
    std::filesystem::remove(files.six);
    writeS2p("code12.s2p", {{1.0, -0.5}, {2.0, -0.5}, {3.0, -0.5}});

    const SParameterData *six = att.sparamStateData(6);
    const SParameterData *twelve = att.sparamStateData(12);
    REQUIRE(six != nullptr);
    REQUIRE(twelve != nullptr);
    const auto s21_dB = [](const SParameterData *d) {
        return 20.0 * std::log10(std::abs(d->interpolate(1e9, 2)));
    };
    CHECK(s21_dB(six) == Catch::Approx(-3.4).margin(1e-6));
    CHECK(s21_dB(twelve) == Catch::Approx(-6.3).margin(1e-6));
}

TEST_CASE("Digital step attenuator: non-array sparam_states fails closed, not to ideal",
          "[digital_step_attenuator]") {
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.deserialize({{"code", 6}, {"sparam_states", "not a list"}});

    att.setCode(6);
    CHECK(att.sparamStateStatus() != SparamStateStatus::Ideal);
    CHECK(runTone(att, 1e9, 0.0).tones.empty());
    const auto errors = att.sparamStateErrors();
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("malformed") != std::string::npos);
}

TEST_CASE("Digital step attenuator: partial deserialize keeps the existing state mapping",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}, {12, files.twelve}});

    att.deserialize({{"code", 12}});
    CHECK(att.sparamStateFiles().size() == 2);
    att.setCode(12);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Active);
    CHECK(runTone(att, 1e9, 0.0).tones[0].power_dBm == Catch::Approx(-6.3).margin(1e-6));
}

TEST_CASE("Digital step attenuator: an explicit empty sparam_states list restores ideal",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    att.setSParamStates({{6, files.six}});

    att.deserialize({{"sparam_states", nlohmann::json::array()}});
    CHECK(att.sparamStateStatus() == SparamStateStatus::Ideal);
    CHECK(att.sparamStateFiles().empty());
}

TEST_CASE("Digital step attenuator: fractional sparam_states code fails closed, not rounded",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    // 5.5 must not round onto code 6 and map the six-code file there.
    att.deserialize({{"sparam_states",
                      nlohmann::json::array({{{"code", 5.5}, {"sparam_filepath", files.six}}})}});
    att.setCode(6);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Unmapped);
    CHECK(runTone(att, 1e9, 0.0).tones.empty());
    att.setCode(5);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Unmapped);
}

TEST_CASE("Digital step attenuator: integral float sparam_states code still maps",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    ToneDriver runTone;
    DigitalStepAttenuatorEngine att(1, graph);
    const nlohmann::json entry = {{"code", 6.0}, {"sparam_filepath", files.six}};
    att.deserialize({{"sparam_states", nlohmann::json::array({entry})}});
    att.setCode(6);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Active);
    CHECK(runTone(att, 1e9, 0.0).tones[0].power_dBm == Catch::Approx(-3.4).margin(1e-6));
}

TEST_CASE("Digital step attenuator: out-of-int-range sparam_states code fails closed, no wrap",
          "[digital_step_attenuator]") {
    StateFiles files;
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine att(1, graph);
    // 2^32 cast to int would wrap to 0; a huge value must never reach an integer cast.
    const nlohmann::json wrap = {{"code", 4294967296.0}, {"sparam_filepath", files.six}};
    const nlohmann::json huge = {{"code", 1e300}, {"sparam_filepath", files.twelve}};
    att.deserialize({{"sparam_states", nlohmann::json::array({wrap, huge})}});
    att.setCode(0);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Unmapped);
    att.setCode(6);
    CHECK(att.sparamStateStatus() == SparamStateStatus::Unmapped);
}
