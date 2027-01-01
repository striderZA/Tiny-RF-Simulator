#include "coupler_engine.h"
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

double isolationDb(const DirectionalCouplerEngine &coupler) {
    return coupler.coupling_dB() + coupler.directivity_dB();
}

} // namespace

TEST_CASE("Directional coupler: pin shape and port labels", "[coupler]") {
    NodeGraphEngine graph;
    DirectionalCouplerEngine coupler(1, graph);
    REQUIRE(coupler.numInputPins() == 4);
    REQUIRE(coupler.numOutputPins() == 4);
    for (int port = 0; port < 4; ++port) {
        REQUIRE(coupler.inputPinId(port) != -1);
        REQUIRE(coupler.outputPinId(port) != -1);
    }
    REQUIRE(coupler.inputPinId(4) == -1);
    REQUIRE(coupler.outputPinId(4) == -1);
    const GraphNode &node = graph.nodes().front();
    REQUIRE(node.input_labels == std::vector<std::string>{"1", "2", "3", "4"});
    REQUIRE(node.output_labels == std::vector<std::string>{"1", "2", "3", "4"});
}

TEST_CASE("Directional coupler: input 1 drives through, coupled, and isolated outputs",
          "[coupler]") {
    NodeGraphEngine graph;
    DirectionalCouplerEngine coupler(1, graph);
    coupler.setInsertionLoss_dB(0.5);
    coupler.setCoupling_dB(20.0);
    coupler.setDirectivity_dB(25.0);
    REQUIRE(isolationDb(coupler) == 45.0);

    Spectrum in = buildTestSpectrum(1e9, -10.0, 25.0);
    coupler.node().inputs[0] = &in;
    coupler.update(0.016);

    REQUIRE(coupler.node().outputs[1].tones.size() == 1);
    CHECK_THAT(coupler.node().outputs[1].tones[0].power_dBm, WithinAbs(-10.5, 1e-9));
    REQUIRE(coupler.node().outputs[2].tones.size() == 1);
    CHECK_THAT(coupler.node().outputs[2].tones[0].power_dBm, WithinAbs(-30.0, 1e-9));
    REQUIRE(coupler.node().outputs[3].tones.size() == 1);
    CHECK_THAT(coupler.node().outputs[3].tones[0].power_dBm, WithinAbs(-55.0, 1e-9));
    CHECK(coupler.node().outputs[0].tones.empty());
    for (int port = 1; port <= 3; ++port)
        CHECK_THAT(coupler.node().outputs[port].tones[0].phase_deg, WithinAbs(25.0, 1e-9));
}

TEST_CASE("Directional coupler: reverse and coupled-line directions swap the coupled port",
          "[coupler]") {
    NodeGraphEngine graph;
    DirectionalCouplerEngine coupler(1, graph);
    coupler.setInsertionLoss_dB(0.5);
    coupler.setCoupling_dB(20.0);
    coupler.setDirectivity_dB(25.0);
    Spectrum in = buildTestSpectrum(1e9, -10.0, 0.0);

    // Input at port 2: through to port 1, coupled to port 4, isolated at port 3.
    coupler.node().inputs[1] = &in;
    coupler.update(0.016);
    CHECK_THAT(coupler.node().outputs[0].tones.at(0).power_dBm, WithinAbs(-10.5, 1e-9));
    CHECK_THAT(coupler.node().outputs[3].tones.at(0).power_dBm, WithinAbs(-30.0, 1e-9));
    CHECK_THAT(coupler.node().outputs[2].tones.at(0).power_dBm, WithinAbs(-55.0, 1e-9));
    CHECK(coupler.node().outputs[1].tones.empty());

    // Input at port 3: through to port 4, coupled to port 1, isolated at port 2.
    coupler.node().inputs[1] = nullptr;
    coupler.node().inputs[2] = &in;
    coupler.update(0.016);
    CHECK_THAT(coupler.node().outputs[3].tones.at(0).power_dBm, WithinAbs(-10.5, 1e-9));
    CHECK_THAT(coupler.node().outputs[0].tones.at(0).power_dBm, WithinAbs(-30.0, 1e-9));
    CHECK_THAT(coupler.node().outputs[1].tones.at(0).power_dBm, WithinAbs(-55.0, 1e-9));
    CHECK(coupler.node().outputs[2].tones.empty());
}

TEST_CASE("Directional coupler: passive noise adds kT at every output", "[coupler][noise]") {
    NodeGraphEngine graph;
    DirectionalCouplerEngine coupler(1, graph);
    constexpr double insertion_loss_dB = 0.75;
    constexpr double coupling_dB = 20.0;
    constexpr double directivity_dB = 25.0;
    coupler.setInsertionLoss_dB(insertion_loss_dB);
    coupler.setCoupling_dB(coupling_dB);
    coupler.setDirectivity_dB(directivity_dB);
    const double through = std::pow(10.0, -insertion_loss_dB / 10.0);
    const double coupled = std::pow(10.0, -coupling_dB / 10.0);
    const double isolated = std::pow(10.0, -(coupling_dB + directivity_dB) / 10.0);

    Spectrum in = buildTestSpectrum(1e9, -10.0, 0.0);
    coupler.node().inputs[0] = &in;
    coupler.update(0.016);

    for (std::size_t bin = 0; bin < 3; ++bin) {
        const auto &through_out = coupler.node().outputs[1];
        CHECK(through_out.noise_W[bin] == Catch::Approx(through * kT).epsilon(1e-9));
        CHECK(through_out.noise_added_W[bin] == Catch::Approx(kT * (1.0 - through)).epsilon(1e-9));
        CHECK(through_out.noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));

        const auto &coupled_out = coupler.node().outputs[2];
        CHECK(coupled_out.noise_W[bin] == Catch::Approx(coupled * kT).epsilon(1e-9));
        CHECK(coupled_out.noise_added_W[bin] == Catch::Approx(kT * (1.0 - coupled)).epsilon(1e-9));
        CHECK(coupled_out.noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));

        const auto &isolated_out = coupler.node().outputs[3];
        CHECK(isolated_out.noise_W[bin] == Catch::Approx(isolated * kT).epsilon(1e-9));
        CHECK(isolated_out.noise_added_W[bin] ==
              Catch::Approx(kT * (1.0 - isolated)).epsilon(1e-9));
        CHECK(isolated_out.noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));

        const auto &input_port_out = coupler.node().outputs[0];
        CHECK(input_port_out.noise_W[bin] == 0.0);
        CHECK(input_port_out.noise_total_W[bin] == Catch::Approx(kT).epsilon(1e-9));
    }
}

TEST_CASE("Directional coupler: directivity sets the isolated-port leakage", "[coupler]") {
    NodeGraphEngine graph;
    DirectionalCouplerEngine coupler(1, graph);
    coupler.setInsertionLoss_dB(0.0);
    coupler.setCoupling_dB(10.0);
    Spectrum in = buildTestSpectrum(1e9, -10.0, 0.0);
    coupler.node().inputs[0] = &in;

    coupler.setDirectivity_dB(0.0);
    coupler.update(0.016);
    CHECK_THAT(coupler.node().outputs[3].tones.at(0).power_dBm, WithinAbs(-20.0, 1e-9));

    coupler.setDirectivity_dB(30.0);
    coupler.update(0.016);
    CHECK_THAT(coupler.node().outputs[3].tones.at(0).power_dBm, WithinAbs(-50.0, 1e-9));
    CHECK_THAT(coupler.node().outputs[2].tones.at(0).power_dBm, WithinAbs(-20.0, 1e-9));
}

TEST_CASE("Directional coupler: propagates metadata and skips unchanged updates", "[coupler]") {
    NodeGraphEngine graph;
    DirectionalCouplerEngine coupler(1, graph);
    Spectrum in = buildTestSpectrum(1e9, -10.0, 12.0);
    in.is_complex_baseband = true;
    coupler.node().inputs[0] = &in;

    coupler.update(0.016);
    const auto &coupled = coupler.node().outputs[2];
    const uint64_t generation = coupled.generation;
    CHECK(coupled.phase_deg == in.phase_deg);
    CHECK(coupled.out_of_band == in.out_of_band);
    CHECK(coupled.fs_Hz == in.fs_Hz);
    CHECK(coupled.is_complex_baseband);

    coupler.update(0.016);
    CHECK(coupler.node().outputs[2].generation == generation);
    coupler.setCoupling_dB(10.0);
    coupler.update(0.016);
    CHECK(coupler.node().outputs[2].generation != generation);
    REQUIRE(coupler.node().outputs[2].tones.size() == 1);
    CHECK_THAT(coupler.node().outputs[2].tones[0].power_dBm, WithinAbs(-20.0, 1e-9));
}

TEST_CASE("Directional coupler: refuses incompatible inputs", "[coupler]") {
    NodeGraphEngine graph;
    DirectionalCouplerEngine coupler(1, graph);
    Spectrum a = buildTestSpectrum(1e9, -10.0, 0.0);
    Spectrum b = buildTestSpectrum(1e9, -20.0, 0.0);
    b.is_complex_baseband = true;
    coupler.node().inputs[0] = &a;
    coupler.node().inputs[2] = &b;

    coupler.update(0.016);
    for (const auto &out : coupler.node().outputs) {
        CHECK(out.tones.empty());
        CHECK(out.noise_total_W == std::vector<double>(3, 0.0));
    }
    CHECK(coupler.hoverSummary().find("REFUSED") != std::string::npos);
}

TEST_CASE("Directional coupler: serialization, clamping, and hover summary", "[coupler]") {
    NodeGraphEngine graph;
    DirectionalCouplerEngine coupler(1, graph);
    const auto defaults = coupler.serialize();
    CHECK(defaults.at("insertion_loss_dB") == 0.5);
    CHECK(defaults.at("coupling_dB") == 20.0);
    CHECK(defaults.at("directivity_dB") == 25.0);

    coupler.deserialize(
        {{"insertion_loss_dB", 1.25}, {"coupling_dB", 12.0}, {"directivity_dB", 30.0}});
    CHECK(coupler.insertionLoss_dB() == 1.25);
    CHECK(coupler.coupling_dB() == 12.0);
    CHECK(coupler.directivity_dB() == 30.0);
    CHECK(coupler.isolation_dB() == 42.0);
    const auto round_trip = coupler.serialize();
    coupler.deserialize(round_trip);
    CHECK(coupler.serialize() == round_trip);

    coupler.setInsertionLoss_dB(999.0);
    CHECK(coupler.insertionLoss_dB() == DirectionalCouplerEngine::MAX_INSERTION_LOSS_DB);
    coupler.setCoupling_dB(-1.0);
    CHECK(coupler.coupling_dB() == 0.0);
    coupler.setDirectivity_dB(999.0);
    CHECK(coupler.directivity_dB() == DirectionalCouplerEngine::MAX_DIRECTIVITY_DB);
    coupler.deserialize(
        {{"insertion_loss_dB", 0.5}, {"coupling_dB", 20.0}, {"directivity_dB", 25.0}});
    coupler.update(0.016);
    CHECK(coupler.hoverSummary().find("IL 0.50 dB") != std::string::npos);
    CHECK(coupler.hoverSummary().find("C 20.0 dB") != std::string::npos);
    CHECK(coupler.hoverSummary().find("D 25.0 dB") != std::string::npos);
}
