#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <cmath>
#include <vector>

#include "node_graph_engine.h"
#include "pfb_channelizer_engine.h"

using Catch::Approx;

namespace {
Spectrum makeInput(double fs_Hz) {
    Spectrum input;
    input.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        input.frequencies[i] = -fs_Hz / 2.0 + static_cast<double>(i) * fs_Hz / 400.0;
    input.noise_total_W.assign(input.frequencies.size(), 1e-20);
    input.fs_Hz = fs_Hz;
    return input;
}
} // namespace

TEST_CASE("PFB defaults to critically sampled output", "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    auto input = makeInput(400e6);
    pfb.node().inputs[0] = &input;
    pfb.update(0.0);

    REQUIRE(pfb.samplingRatio() == 1);
    REQUIRE(pfb.outputFs_Hz() == Approx(12.5e6));
    REQUIRE(pfb.activeChannelBandwidth_Hz() == Approx(12.5e6));
    REQUIRE(pfb.node().outputs[0].fs_Hz == Approx(12.5e6));
    REQUIRE(pfb.node().outputs[1].fs_Hz == Approx(400e6));
}

TEST_CASE("PFB ratio two doubles channel output rate only", "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    auto input = makeInput(400e6);
    pfb.node().inputs[0] = &input;
    pfb.update(0.0);

    pfb.setSamplingRatio(2);
    pfb.update(0.0);

    REQUIRE(pfb.samplingRatio() == 2);
    REQUIRE(pfb.outputFs_Hz() == Approx(25e6));
    REQUIRE(pfb.activeChannelBandwidth_Hz() == Approx(12.5e6));
    REQUIRE(pfb.channels()[16].center_freq_Hz == Approx(6.25e6).margin(1.0));
    REQUIRE(pfb.channels()[17].center_freq_Hz - pfb.channels()[16].center_freq_Hz ==
            Approx(12.5e6).margin(1e-6));
    REQUIRE(pfb.node().outputs[0].fs_Hz == Approx(25e6));
}

TEST_CASE("PFB oversampling leaves channel geometry and ENBW unchanged", "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    auto input = makeInput(400e6);
    pfb.node().inputs[0] = &input;
    pfb.update(0.0);

    const PFBChannel before = pfb.channels().at(16);
    const double centre = before.center_freq_Hz;
    const double bandwidth = before.bandwidth_Hz;
    const double enbw = before.enbw_Hz;
    const std::vector<int> bins = before.bin_indices;
    const std::vector<double> weights = before.bin_weights;

    pfb.setSamplingRatio(2);
    pfb.update(0.0);

    const auto &after = pfb.channels().at(16);
    REQUIRE(after.center_freq_Hz == Approx(centre));
    REQUIRE(after.bandwidth_Hz == Approx(bandwidth));
    REQUIRE(after.enbw_Hz == Approx(enbw));
    REQUIRE(after.bin_indices == bins);
    REQUIRE(after.bin_weights == weights);
    REQUIRE(after.bandwidth_Hz == Approx(12.5e6));
    REQUIRE(pfb.outputFs_Hz() == Approx(25e6));
}

TEST_CASE("PFB oversampling leaves per-channel noise power unchanged", "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    auto input = makeInput(400e6);
    pfb.node().inputs[0] = &input;
    pfb.update(0.0);

    const double critical_noise = pfb.channels().at(16).noise_W;
    const double critical_full_band = pfb.node().outputs[1].noise_total_W.at(200);
    REQUIRE(critical_noise > 0.0);

    pfb.setSamplingRatio(2);
    pfb.update(0.0);

    REQUIRE(pfb.channels().at(16).noise_W == Approx(critical_noise));
    REQUIRE(pfb.node().outputs[1].noise_total_W.at(200) == Approx(critical_full_band));
}

TEST_CASE("PFB oversampling keeps a centre tone out of the adjacent channels",
          "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    auto input = makeInput(400e6);
    input.tones.push_back({6.25e6, -30.0, 0.0}); // channel 16 centre
    pfb.node().inputs[0] = &input;

    pfb.update(0.0);
    const double critical_centre = pfb.channels().at(16).tones.at(0).power_dBm;
    const double critical_adjacent = pfb.channels().at(17).tones.at(0).power_dBm;
    REQUIRE(critical_centre == Approx(-30.0).margin(1e-9));
    REQUIRE(critical_adjacent < -100.0); // H(1.0) at K=8, beta=8 is about -83 dB

    pfb.setSamplingRatio(2);
    pfb.update(0.0);

    REQUIRE(pfb.channels().at(16).tones.at(0).power_dBm == Approx(critical_centre));
    REQUIRE(pfb.channels().at(17).tones.at(0).power_dBm == Approx(critical_adjacent).margin(1e-9));
    REQUIRE(pfb.channels().at(15).tones.at(0).power_dBm == Approx(critical_adjacent).margin(1e-9));
    REQUIRE(pfb.channels().at(17).tones.at(0).power_dBm < -100.0); // not -6.02 dB
}

TEST_CASE("PFB oversampling keeps the DC edge split", "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    auto input = makeInput(400e6);
    input.tones.push_back({0.0, -30.0, 0.0});
    pfb.node().inputs[0] = &input;

    const double h_half_db = 20.0 * std::log10(PfbFilterDesign(32, 8, 8.0).responseAt(0.5));
    const double expected_dBm = -30.0 + h_half_db;

    pfb.update(0.0);
    REQUIRE(pfb.channels().at(15).tones.at(0).power_dBm == Approx(expected_dBm).margin(1e-6));
    REQUIRE(pfb.channels().at(16).tones.at(0).power_dBm == Approx(expected_dBm).margin(1e-6));

    pfb.setSamplingRatio(2);
    pfb.update(0.0);
    REQUIRE(pfb.channels().at(15).tones.at(0).power_dBm == Approx(expected_dBm).margin(1e-6));
    REQUIRE(pfb.channels().at(16).tones.at(0).power_dBm == Approx(expected_dBm).margin(1e-6));
}

TEST_CASE("PFB sampling ratio accepts only one or two", "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    pfb.setSamplingRatio(0);
    REQUIRE(pfb.samplingRatio() == 1);
    pfb.setSamplingRatio(7);
    REQUIRE(pfb.samplingRatio() == 2);
}

TEST_CASE("PFB sampling ratio is persisted with legacy default", "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setSamplingRatio(2);
    const auto saved = pfb.serialize();
    REQUIRE(saved.at("sampling_ratio") == 2);

    PFBChannelizerEngine restored(1, graph);
    restored.deserialize(saved);
    REQUIRE(restored.samplingRatio() == 2);
    auto input = makeInput(400e6);
    restored.node().inputs[0] = &input;
    restored.update(0.0);
    REQUIRE(restored.channels().at(16).bandwidth_Hz == Approx(12.5e6));
    REQUIRE(restored.outputFs_Hz() == Approx(25e6));

    PFBChannelizerEngine legacy(2, graph);
    legacy.deserialize(nlohmann::json::object());
    REQUIRE(legacy.samplingRatio() == 1);

    PFBChannelizerEngine invalid(3, graph);
    invalid.deserialize({{"sampling_ratio", 99}});
    REQUIRE(invalid.samplingRatio() == 2);
}
