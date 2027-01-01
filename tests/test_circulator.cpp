#include "circulator_engine.h"
#include "isolator_engine.h"
#include "node_graph_engine.h"
#include "spectrum.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {

constexpr double kT = 1.3806e-23 * 290.0;

Spectrum buildTestSpectrum(double freq_Hz, double power_dBm, double phase_deg) {
    Spectrum s;
    s.frequencies = {1e9, 2e9, 3e9};
    s.tones = {{freq_Hz, power_dBm, phase_deg}};
    s.noise_W.assign(3, kT);
    s.noise_added_W.assign(3, 0.0);
    s.noise_total_W.assign(3, kT);
    s.phase_deg = {10.0, 20.0, 30.0};
    s.out_of_band = {false, true, false};
    s.fs_Hz = 2e9;
    return s;
}

} // namespace

TEST_CASE("Circulator: pin shape and port labels", "[circulator]") {
    NodeGraphEngine graph;
    CirculatorEngine circulator(1, graph);

    REQUIRE(circulator.numInputPins() == 3);
    REQUIRE(circulator.numOutputPins() == 3);
    for (int port = 0; port < 3; ++port) {
        REQUIRE(circulator.inputPinId(port) != -1);
        REQUIRE(circulator.outputPinId(port) != -1);
    }
    REQUIRE(circulator.inputPinId(3) == -1);
    REQUIRE(circulator.outputPinId(3) == -1);
    REQUIRE(circulator.inputPinId(0) != circulator.inputPinId(1));
    REQUIRE(circulator.inputPinId(1) != circulator.inputPinId(2));
    REQUIRE(circulator.outputPinId(0) != circulator.outputPinId(1));
    REQUIRE(circulator.outputPinId(1) != circulator.outputPinId(2));

    const GraphNode &node = graph.nodes().front();
    REQUIRE(node.input_labels == std::vector<std::string>{"1", "2", "3"});
    REQUIRE(node.output_labels == std::vector<std::string>{"1", "2", "3"});
}

TEST_CASE("Circulator: routes each port to the next with insertion loss and reverse isolation",
          "[circulator]") {
    NodeGraphEngine graph;
    CirculatorEngine circulator(1, graph);
    circulator.setInsertionLoss_dB(0.7);
    circulator.setIsolation_dB(30.0);

    Spectrum in = buildTestSpectrum(1e9, -10.0, 25.0);
    for (int port = 0; port < 3; ++port) {
        for (auto &input : circulator.node().inputs)
            input = nullptr;
        circulator.node().inputs[port] = &in;
        circulator.update(0.016);

        const int forward = (port + 1) % 3;
        const int reverse = (port + 2) % 3;
        const auto &out_forward = circulator.node().outputs[forward];
        const auto &out_reverse = circulator.node().outputs[reverse];
        REQUIRE(out_forward.tones.size() == 1);
        REQUIRE(out_reverse.tones.size() == 1);
        CHECK_THAT(out_forward.tones[0].power_dBm, WithinAbs(-10.7, 1e-9));
        CHECK_THAT(out_reverse.tones[0].power_dBm, WithinAbs(-40.0, 1e-9));
        CHECK_THAT(out_forward.tones[0].phase_deg, WithinAbs(25.0, 1e-9));
        CHECK_THAT(out_reverse.tones[0].phase_deg, WithinAbs(25.0, 1e-9));
        CHECK(circulator.node().outputs[port].tones.empty());
    }
}

TEST_CASE("Circulator: passive noise adds kT and reports the insertion loss",
          "[circulator][noise]") {
    NodeGraphEngine graph;
    CirculatorEngine circulator(1, graph);
    constexpr double insertion_loss_dB = 1.0;
    constexpr double isolation_dB = 30.0;
    circulator.setInsertionLoss_dB(insertion_loss_dB);
    circulator.setIsolation_dB(isolation_dB);
    const double forward_gain = std::pow(10.0, -insertion_loss_dB / 10.0);
    const double reverse_gain = std::pow(10.0, -isolation_dB / 10.0);

    Spectrum in = buildTestSpectrum(1e9, -10.0, 0.0);
    circulator.node().inputs[0] = &in;
    circulator.update(0.016);

    for (std::size_t bin = 0; bin < 3; ++bin) {
        const auto &forward = circulator.node().outputs[1];
        CHECK(forward.noise_W[bin] == Catch::Approx(forward_gain * kT).epsilon(1e-9));
        CHECK(forward.noise_added_W[bin] == Catch::Approx(kT * (1.0 - forward_gain)).epsilon(1e-9));
        CHECK(forward.noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));

        const auto &reverse = circulator.node().outputs[2];
        CHECK(reverse.noise_W[bin] == Catch::Approx(reverse_gain * kT).epsilon(1e-9));
        CHECK(reverse.noise_added_W[bin] == Catch::Approx(kT * (1.0 - reverse_gain)).epsilon(1e-9));
        CHECK(reverse.noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));

        const auto &diagonal = circulator.node().outputs[0];
        CHECK(diagonal.noise_W[bin] == 0.0);
        CHECK(diagonal.noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));
    }
}

TEST_CASE("Circulator: propagates metadata and skips unchanged updates", "[circulator]") {
    NodeGraphEngine graph;
    CirculatorEngine circulator(1, graph);
    Spectrum in = buildTestSpectrum(1e9, -10.0, 12.0);
    in.is_complex_baseband = true;
    circulator.node().inputs[0] = &in;

    circulator.update(0.016);
    const auto &forward = circulator.node().outputs[1];
    const uint64_t generation = forward.generation;
    CHECK(forward.phase_deg == in.phase_deg);
    CHECK(forward.out_of_band == in.out_of_band);
    CHECK(forward.fs_Hz == in.fs_Hz);
    CHECK(forward.is_complex_baseband);

    circulator.update(0.016);
    CHECK(circulator.node().outputs[1].generation == generation);

    circulator.setInsertionLoss_dB(2.0);
    circulator.update(0.016);
    CHECK(circulator.node().outputs[1].generation != generation);
    REQUIRE(circulator.node().outputs[1].tones.size() == 1);
    CHECK_THAT(circulator.node().outputs[1].tones[0].power_dBm, WithinAbs(-12.0, 1e-9));
}

TEST_CASE("Circulator: refuses only outputs that combine mismatched grids", "[circulator]") {
    NodeGraphEngine graph;
    CirculatorEngine circulator(1, graph);
    circulator.setInsertionLoss_dB(0.5);
    circulator.setIsolation_dB(30.0);
    Spectrum a = buildTestSpectrum(1e9, -10.0, 0.0);
    Spectrum b = buildTestSpectrum(1e9, -20.0, 0.0);
    b.frequencies = {2e9, 3e9, 4e9};
    circulator.node().inputs[0] = &a;
    circulator.node().inputs[1] = &b;

    circulator.update(0.016);
    // Output 0 receives only input 1 (reverse), output 1 only input 0 (forward),
    // while output 2 combines inputs 0 and 1 and is refused.
    const auto &out0 = circulator.node().outputs[0];
    REQUIRE(out0.tones.size() == 1);
    CHECK_THAT(out0.tones[0].power_dBm, WithinAbs(-50.0, 1e-9));
    CHECK(out0.frequencies == b.frequencies);
    const auto &out1 = circulator.node().outputs[1];
    REQUIRE(out1.tones.size() == 1);
    CHECK_THAT(out1.tones[0].power_dBm, WithinAbs(-10.5, 1e-9));
    CHECK(out1.frequencies == a.frequencies);
    const auto &out2 = circulator.node().outputs[2];
    CHECK(out2.tones.empty());
    CHECK(out2.noise_total_W == std::vector<double>(3, 0.0));
    CHECK(circulator.hoverSummary().find("REFUSED") != std::string::npos);

    circulator.node().inputs[1] = nullptr;
    circulator.update(0.016);
    REQUIRE(circulator.node().outputs[1].tones.size() == 1);
    CHECK(circulator.hoverSummary().find("REFUSED") == std::string::npos);
}

TEST_CASE("Circulator: serialization, clamping, and hover summary", "[circulator]") {
    NodeGraphEngine graph;
    CirculatorEngine circulator(1, graph);
    const auto defaults = circulator.serialize();
    CHECK(defaults.at("insertion_loss_dB") == 0.5);
    CHECK(defaults.at("isolation_dB") == 40.0);

    circulator.deserialize({{"insertion_loss_dB", 1.25}, {"isolation_dB", 27.0}});
    CHECK(circulator.insertionLoss_dB() == 1.25);
    CHECK(circulator.isolation_dB() == 27.0);
    const auto serialized = circulator.serialize();
    CHECK(serialized.at("insertion_loss_dB") == 1.25);
    CHECK(serialized.at("isolation_dB") == 27.0);

    circulator.setInsertionLoss_dB(999.0);
    CHECK(circulator.insertionLoss_dB() == CirculatorEngine::MAX_INSERTION_LOSS_DB);
    circulator.setIsolation_dB(-5.0);
    CHECK(circulator.isolation_dB() == 0.0);
    circulator.deserialize({{"insertion_loss_dB", -1.0}, {"isolation_dB", 999.0}});
    CHECK(circulator.insertionLoss_dB() == 0.0);
    CHECK(circulator.isolation_dB() == CirculatorEngine::MAX_ISOLATION_DB);

    circulator.setInsertionLoss_dB(0.7);
    circulator.setIsolation_dB(30.0);
    circulator.update(0.016);
    CHECK(circulator.hoverSummary().find("IL 0.70 dB") != std::string::npos);
    CHECK(circulator.hoverSummary().find("ISO 30.0 dB") != std::string::npos);
}

TEST_CASE("Isolator: two-port forward path and reverse isolation", "[isolator]") {
    NodeGraphEngine graph;
    IsolatorEngine isolator(1, graph);
    REQUIRE(isolator.numInputPins() == 2);
    REQUIRE(isolator.numOutputPins() == 2);
    const GraphNode &node = graph.nodes().front();
    REQUIRE(node.input_labels == std::vector<std::string>{"1", "2"});
    REQUIRE(node.output_labels == std::vector<std::string>{"1", "2"});

    isolator.setInsertionLoss_dB(0.5);
    isolator.setIsolation_dB(25.0);
    Spectrum in = buildTestSpectrum(1e9, -10.0, 0.0);

    isolator.node().inputs[0] = &in;
    isolator.update(0.016);
    REQUIRE(isolator.node().outputs[1].tones.size() == 1);
    CHECK_THAT(isolator.node().outputs[1].tones[0].power_dBm, WithinAbs(-10.5, 1e-9));
    CHECK(isolator.node().outputs[0].tones.empty());
    for (std::size_t bin = 0; bin < 3; ++bin) {
        CHECK(isolator.node().outputs[1].noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));
        CHECK(isolator.node().outputs[0].noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));
    }

    isolator.node().inputs[0] = nullptr;
    isolator.node().inputs[1] = &in;
    isolator.update(0.016);
    REQUIRE(isolator.node().outputs[0].tones.size() == 1);
    CHECK_THAT(isolator.node().outputs[0].tones[0].power_dBm, WithinAbs(-35.0, 1e-9));
    CHECK(isolator.node().outputs[1].tones.empty());
}

TEST_CASE("Isolator: mismatched input grids keep independent outputs", "[isolator]") {
    NodeGraphEngine graph;
    IsolatorEngine isolator(1, graph);
    isolator.setInsertionLoss_dB(0.5);
    isolator.setIsolation_dB(25.0);
    Spectrum a = buildTestSpectrum(1e9, -10.0, 0.0);
    Spectrum b = buildTestSpectrum(4e9, -20.0, 0.0);
    b.frequencies = {4e9, 5e9, 6e9};
    b.fs_Hz = 3e9;
    isolator.node().inputs[0] = &a;
    isolator.node().inputs[1] = &b;

    isolator.update(0.016);
    const auto &out1 = isolator.node().outputs[1];
    REQUIRE(out1.tones.size() == 1);
    CHECK_THAT(out1.tones[0].power_dBm, WithinAbs(-10.5, 1e-9));
    CHECK(out1.frequencies == a.frequencies);
    CHECK(out1.fs_Hz == a.fs_Hz);
    const auto &out0 = isolator.node().outputs[0];
    REQUIRE(out0.tones.size() == 1);
    CHECK_THAT(out0.tones[0].power_dBm, WithinAbs(-45.0, 1e-9));
    CHECK(out0.frequencies == b.frequencies);
    CHECK(out0.fs_Hz == b.fs_Hz);
    CHECK(isolator.hoverSummary().find("REFUSED") == std::string::npos);
}

TEST_CASE("Isolator: serialization and clamping", "[isolator]") {
    NodeGraphEngine graph;
    IsolatorEngine isolator(1, graph);
    const auto defaults = isolator.serialize();
    CHECK(defaults.at("insertion_loss_dB") == 0.5);
    CHECK(defaults.at("isolation_dB") == 40.0);

    isolator.deserialize({{"insertion_loss_dB", 0.9}, {"isolation_dB", 20.0}});
    CHECK(isolator.insertionLoss_dB() == 0.9);
    CHECK(isolator.isolation_dB() == 20.0);
    isolator.setInsertionLoss_dB(-1.0);
    CHECK(isolator.insertionLoss_dB() == 0.0);
    isolator.setIsolation_dB(999.0);
    CHECK(isolator.isolation_dB() == IsolatorEngine::MAX_ISOLATION_DB);
    const auto round_trip = isolator.serialize();
    isolator.deserialize(round_trip);
    CHECK(isolator.serialize() == round_trip);
}
