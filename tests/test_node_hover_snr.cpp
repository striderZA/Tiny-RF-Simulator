// App-level coverage for the node-hover SNR row.
//
// The graph widget knows nothing about the analyzer: it only hands the app a
// node id and renders whatever the app's onNodeHover callback returns. Ordinary
// components use the analyzer SNR for their first output; PFB nodes use the
// strongest tone in their active channel relative to integrated channel noise.
// Nodes without a measurable tone/noise pair report unavailable.
#include "antenna_engine.h"
#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "output_snr.h"
#include "pfb_channelizer_engine.h"
#include "splitter_engine.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <optional>
#include <string>

namespace {

struct ImGuiFixture_test_node_hover_snr {
    ImGuiFixture_test_node_hover_snr() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        // Headless frames need a display size and a built font atlas (no renderer backend).
        ImGui::GetIO().DisplaySize = ImVec2(1920, 1080);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0, atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_node_hover_snr() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

constexpr size_t kBins = 11; // 0 .. 10 MHz
constexpr double kBinWidth_Hz = 1e6;
constexpr double kToneFreq_Hz = 5e6;
constexpr double kNoiseDensity_W_per_Hz = 1e-18;
constexpr double kRbw_Hz = 4e6;

// Uniform 1 MHz grid over 0..10 MHz carrying a flat noise density and one 5 MHz
// tone — the shape the analyzer's strongest-tone measurement is defined on.
Spectrum makeOutputSpectrum(double tone_power_dBm) {
    Spectrum spec;
    spec.frequencies.resize(kBins);
    for (size_t i = 0; i < kBins; ++i)
        spec.frequencies[i] = static_cast<double>(i) * kBinWidth_Hz;
    spec.noise_total_W.assign(kBins, kNoiseDensity_W_per_Hz);
    spec.tones = {{kToneFreq_Hz, tone_power_dBm, 0.0}};
    return spec;
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "Node hover carries the analyzer SNR of the first output", "[app][snr]") {
    RfSimulatorApp app;

    auto &splitter = static_cast<SplitterEngine &>(*app.testCreateComponent("splitter", 10001));
    REQUIRE(splitter.node().outputs.size() == 2);

    // Output 0 is the stronger of the two so that reading the wrong port is
    // visible as a ~20 dB error, not a rounding difference.
    splitter.node().outputs[0] = makeOutputSpectrum(-20.0);
    splitter.node().outputs[1] = makeOutputSpectrum(-40.0);

    app.testSpectrumAnalyzerEngine().setResBw(kRbw_Hz);

    REQUIRE(app.testGraphWidget().onNodeHover);

    const int node_id = splitter.graphNodeId();
    const NodeHoverInfo info = app.testGraphWidget().onNodeHover(node_id);

    // The registry summary still forms the tooltip body.
    REQUIRE_FALSE(info.summary.empty());
    REQUIRE(info.summary == app.testComponents().hoverSummary(node_id));

    // The reported SNR is the value returned by the shared output policy.
    const OutputSnr expected = computeOutputSnr(splitter, 0, app.testSpectrumAnalyzerEngine());
    REQUIRE(expected.snr_dB.has_value());
    REQUIRE(info.snr_dB.has_value());
    REQUIRE(*info.snr_dB == Catch::Approx(*expected.snr_dB).margin(0.25));

    // -20 dBm (1e-5 W) against a 4 MHz-wide slice of 1e-18 W/Hz (4e-12 W).
    REQUIRE(*info.snr_dB == Catch::Approx(64.0).margin(0.25));

    // Output 1 measured instead would read ~20 dB lower: pin the first-output choice.
    const std::optional<double> weaker =
        app.testSpectrumAnalyzerEngine().computeStrongestToneSNRdB(splitter.node().outputs[1]);
    REQUIRE(weaker.has_value());
    REQUIRE(*info.snr_dB - *weaker == Catch::Approx(20.0).margin(0.25));

    // With no tone left on the first output the summary survives and the SNR row
    // falls back to its unavailable form.
    splitter.node().outputs[0].tones.clear();
    const NodeHoverInfo no_tone = app.testGraphWidget().onNodeHover(node_id);
    REQUIRE_FALSE(no_tone.summary.empty());
    REQUIRE_FALSE(no_tone.snr_dB.has_value());
}

TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "PFB node hover SNR uses integrated channel noise", "[app][snr][pfb]") {
    RfSimulatorApp app;
    auto &pfb = static_cast<PFBChannelizerEngine &>(*app.testCreateComponent("pfb", 10002));

    Spectrum input;
    input.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        input.frequencies[i] = -200e6 + i * 1e6;
    input.noise_total_W.assign(input.frequencies.size(), 1e-20);
    input.tones.push_back({6.25e6, -20.0, 0.0});
    input.fs_Hz = 400e6;

    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &input;
    pfb.update(0.0);

    const auto &active = pfb.channels().at(pfb.activeChannel());
    REQUIRE(active.tones.size() == 1);
    REQUIRE(active.noise_W > 0.0);
    const double expected_dB =
        active.tones[0].power_dBm - (10.0 * std::log10(active.noise_W) + 30.0);
    const OutputSnr expected = computeOutputSnr(pfb, 0, app.testSpectrumAnalyzerEngine());
    REQUIRE(expected.snr_dB.has_value());

    app.testSpectrumAnalyzerEngine().setResBw(4e6);
    const NodeHoverInfo first = app.testGraphWidget().onNodeHover(pfb.graphNodeId());
    REQUIRE(first.snr_dB.has_value());
    REQUIRE(*first.snr_dB == Catch::Approx(expected_dB).margin(0.25));
    REQUIRE(*first.snr_dB == Catch::Approx(*expected.snr_dB).margin(0.25));
    const auto analyzer_snr =
        app.testSpectrumAnalyzerEngine().computeStrongestToneSNRdB(pfb.node().outputs[0]);
    REQUIRE(analyzer_snr.has_value());
    REQUIRE(std::abs(*first.snr_dB - *analyzer_snr) > 1.0);

    app.testSpectrumAnalyzerEngine().setResBw(8e6);
    const NodeHoverInfo second = app.testGraphWidget().onNodeHover(pfb.graphNodeId());
    REQUIRE(second.snr_dB.has_value());
    REQUIRE(*second.snr_dB == Catch::Approx(*first.snr_dB).margin(1e-12));

    input.tones.clear();
    input.bumpGeneration();
    pfb.update(0.0);
    const NodeHoverInfo no_tone = app.testGraphWidget().onNodeHover(pfb.graphNodeId());
    REQUIRE_FALSE(no_tone.snr_dB.has_value());
}

TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "PFB SNR is unavailable for an empty channel beside a strong tone",
                 "[app][snr][pfb]") {
    RfSimulatorApp app;
    auto &pfb = static_cast<PFBChannelizerEngine &>(*app.testCreateComponent("pfb", 10006));

    Spectrum input;
    input.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        input.frequencies[i] = -200e6 + i * 1e6;
    input.noise_total_W.assign(input.frequencies.size(), 1e-20);
    input.tones.push_back({6.25e6, -20.0, 0.0}); // ch16 centre
    input.fs_Hz = 400e6;
    pfb.node().inputs[0] = &input;
    app.testSpectrumAnalyzerEngine().setResBw(4e6);

    // Channel 15 holds only the tone's stopband leak (about -113 dBm), no passband tone.
    pfb.setActiveChannel(15);
    pfb.update(0.0);
    REQUIRE(pfb.channels()[15].tones.size() == 1);
    REQUIRE(pfb.channels()[15].noise_W > 0.0);
    REQUIRE_FALSE(pfb.computeActiveChannelSNRdB().has_value());
    REQUIRE_FALSE(computeOutputSnr(pfb, 0, app.testSpectrumAnalyzerEngine()).snr_dB.has_value());
    REQUIRE_FALSE(app.testGraphWidget().onNodeHover(pfb.graphNodeId()).snr_dB.has_value());

    // The channel that holds the tone still reports a finite SNR.
    pfb.setActiveChannel(16);
    pfb.update(0.0);
    REQUIRE(pfb.computeActiveChannelSNRdB().has_value());
    const NodeHoverInfo labelled = app.testGraphWidget().onNodeHover(pfb.graphNodeId());
    REQUIRE(labelled.snr_dB.has_value());
    REQUIRE(labelled.snr_note.find("passband") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "Output SNR uses the analyzer RBW for ordinary ports", "[app][snr]") {
    RfSimulatorApp app;
    auto &splitter = static_cast<SplitterEngine &>(*app.testCreateComponent("splitter", 10003));
    splitter.node().outputs[0] = makeOutputSpectrum(-20.0);

    auto &analyzer = app.testSpectrumAnalyzerEngine();
    analyzer.setResBw(kRbw_Hz);

    const OutputSnr result = computeOutputSnr(splitter, 0, analyzer);
    const auto expected = analyzer.computeStrongestToneSNRdB(splitter.node().outputs[0]);

    REQUIRE(expected.has_value());
    REQUIRE(result.snr_dB.has_value());
    REQUIRE(*result.snr_dB == Catch::Approx(*expected).margin(1e-12));
    REQUIRE(result.basis == SnrBasis::Rbw);
    REQUIRE(result.rbw_Hz == Catch::Approx(analyzer.rbw()));
    REQUIRE(result.enbw_Hz == 0.0);
    REQUIRE_FALSE(result.channel_noise_dBm.has_value());
}

TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "PFB output zero SNR reports channel metadata and ignores RBW",
                 "[app][snr][pfb]") {
    RfSimulatorApp app;
    auto &pfb = static_cast<PFBChannelizerEngine &>(*app.testCreateComponent("pfb", 10004));

    Spectrum input;
    input.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        input.frequencies[i] = -200e6 + i * 1e6;
    input.noise_total_W.assign(input.frequencies.size(), 1e-20);
    input.tones.push_back({6.25e6, -20.0, 0.0});
    input.fs_Hz = 400e6;

    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &input;
    pfb.update(0.0);

    const auto &active = pfb.channels().at(pfb.activeChannel());
    REQUIRE(active.noise_W > 0.0);
    REQUIRE(active.enbw_Hz > 0.0);
    const auto expected_snr = pfb.computeActiveChannelSNRdB();
    const double expected_noise_dBm = 10.0 * std::log10(active.noise_W) + 30.0;
    auto &analyzer = app.testSpectrumAnalyzerEngine();
    analyzer.setResBw(4e6);

    const OutputSnr first = computeOutputSnr(pfb, 0, analyzer);
    REQUIRE(expected_snr.has_value());
    REQUIRE(first.snr_dB.has_value());
    REQUIRE(*first.snr_dB == Catch::Approx(*expected_snr).margin(1e-12));
    REQUIRE(first.basis == SnrBasis::PfbChannel);
    REQUIRE(first.enbw_Hz == Catch::Approx(active.enbw_Hz));
    REQUIRE(first.channel_noise_dBm.has_value());
    REQUIRE(*first.channel_noise_dBm == Catch::Approx(expected_noise_dBm).margin(1e-12));

    analyzer.setResBw(8e6);
    const OutputSnr second = computeOutputSnr(pfb, 0, analyzer);
    REQUIRE(second.snr_dB.has_value());
    REQUIRE(*second.snr_dB == Catch::Approx(*first.snr_dB).margin(1e-12));
    REQUIRE(second.channel_noise_dBm.has_value());
    REQUIRE(*second.channel_noise_dBm == Catch::Approx(*first.channel_noise_dBm).margin(1e-12));
}

TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "Other PFB output ports use RBW and missing ports are unavailable",
                 "[app][snr][pfb]") {
    RfSimulatorApp app;
    auto &pfb = static_cast<PFBChannelizerEngine &>(*app.testCreateComponent("pfb", 10005));

    Spectrum input;
    input.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        input.frequencies[i] = -200e6 + i * 1e6;
    input.noise_total_W.assign(input.frequencies.size(), 1e-20);
    input.tones.push_back({6.25e6, -20.0, 0.0});
    input.fs_Hz = 400e6;

    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &input;
    pfb.update(0.0);

    REQUIRE(pfb.node().outputs.size() > 1);
    auto &analyzer = app.testSpectrumAnalyzerEngine();
    analyzer.setResBw(kRbw_Hz);
    const OutputSnr other_port = computeOutputSnr(pfb, 1, analyzer);
    const auto expected = analyzer.computeStrongestToneSNRdB(pfb.node().outputs[1]);

    REQUIRE(expected.has_value());
    REQUIRE(other_port.snr_dB.has_value());
    REQUIRE(*other_port.snr_dB == Catch::Approx(*expected).margin(1e-12));
    REQUIRE(other_port.basis == SnrBasis::Rbw);
    REQUIRE(other_port.rbw_Hz == Catch::Approx(analyzer.rbw()));
    REQUIRE_FALSE(computeOutputSnr(pfb, 7, analyzer).snr_dB.has_value());
}

TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "A probed antenna output carries the radiated legend suffix and readout line",
                 "[app][snr][antenna]") {
    RfSimulatorApp app;
    auto &generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 11001));
    auto &antenna = static_cast<AntennaEngine &>(*app.testCreateComponent("antenna", 11002));
    generator.addTone(100e6, -10.0);
    antenna.setGain_dBi(12.0);
    antenna.setFeedLoss_dB(2.0); // G_eff = 10 dB
    REQUIRE(app.testConnectLink(generator.outputPinId(), antenna.inputPinId()).has_value());
    REQUIRE(app.testAddProbePin(antenna.outputPinId()));

    app.update_dsp();

    // One headless frame: the legend and the antenna readout lines are the widget's
    // last-draw state, fed by update_dsp()'s labels/readouts.
    ImGui::GetIO().DisplaySize = ImVec2(1280, 800);
    ImGui::NewFrame();
    app.testSpectrumWidget().draw("Spectrum Analyzer");
    ImGui::Render();

    // The legend label appends the engine's output-pin wording; the readout line reports
    // P_in, EIRP, and the boresight density at the reference distance (100 m default).
    // The app builds the readout with default ostream formatting, so -10 and 0 print bare.
    const auto &entries = app.testSpectrumWidget().legendEntries();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].label.find(" - radiated (isotropic-equiv.)") != std::string::npos);

    const auto &lines = app.testSpectrumWidget().antennaReadoutLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("radiated (isotropic-equiv.)") != std::string::npos);
    CHECK(lines[0].find("P_in -10 dBm") != std::string::npos);
    CHECK(lines[0].find("EIRP 0 dBm") != std::string::npos);
    CHECK(lines[0].find("S_boresight(100 m)") != std::string::npos);
    CHECK(lines[0].find("W/m²") != std::string::npos);

    // With no tone on the port the readout line stays off (the app emits an empty slot).
    generator.removeTone(0);
    antenna.update(0.0);
    app.update_dsp();
    ImGui::NewFrame();
    app.testSpectrumWidget().draw("Spectrum Analyzer");
    ImGui::Render();
    CHECK(app.testSpectrumWidget().antennaReadoutLines().empty());
}
TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "A probed RX antenna reports received level, not radiated EIRP",
                 "[app][snr][antenna]") {
    RfSimulatorApp app;
    auto &generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 11011));
    auto &antenna = static_cast<AntennaEngine &>(*app.testCreateComponent("antenna", 11012));
    generator.addTone(100e6, -10.0);
    generator.addTone(1e9, -5.0);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::FreeSpace));
    REQUIRE(antenna.setDistance_m(1.0));
    antenna.setGain_dBi(10.0);
    REQUIRE(app.testConnectLink(generator.outputPinId(), antenna.inputPinId()).has_value());
    REQUIRE(app.testAddProbePin(antenna.outputPinId()));
    app.update_dsp();

    ImGui::GetIO().DisplaySize = ImVec2(1280, 800);
    ImGui::NewFrame();
    app.testSpectrumWidget().draw("Spectrum Analyzer");
    ImGui::Render();
    const auto &entries = app.testSpectrumWidget().legendEntries();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].label.find(" - received (circuit-side)") != std::string::npos);
    const auto &lines = app.testSpectrumWidget().antennaReadoutLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("EIRP input -5 dBm") != std::string::npos);
    CHECK(lines[0].find("G_eff 10 dB") != std::string::npos);
    CHECK(lines[0].find("L_path 32.4478 dB at 1e+09 Hz") != std::string::npos);
    CHECK(lines[0].find("P_received at input peak -27.4478 dBm") != std::string::npos);
    CHECK(lines[0].find("T_ant 0 K") != std::string::npos);
    CHECK(lines[0].find("G/T unavailable") != std::string::npos);
    CHECK(lines[0].find("S_boresight") == std::string::npos);
    CHECK(lines[0].find("EIRP -") == std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_node_hover_snr,
                 "A probed RX antenna reports noise temperature, mismatch, and G/T",
                 "[app][snr][antenna]") {
    RfSimulatorApp app;
    auto &generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 11021));
    auto &antenna = static_cast<AntennaEngine &>(*app.testCreateComponent("antenna", 11022));
    generator.addTone(1e9, -5.0);
    REQUIRE(antenna.setRole(AntennaEngine::Role::Rx));
    REQUIRE(antenna.setPathLossMode(AntennaEngine::PathLossMode::FreeSpace));
    REQUIRE(antenna.setDistance_m(1.0));
    antenna.setGain_dBi(10.0);
    REQUIRE(antenna.setPolarizationMismatch_dB(2.0));
    REQUIRE(antenna.setNoiseTemperatureK(290.0));
    REQUIRE(app.testConnectLink(generator.outputPinId(), antenna.inputPinId()).has_value());
    REQUIRE(app.testAddProbePin(antenna.outputPinId()));
    app.update_dsp();

    ImGui::GetIO().DisplaySize = ImVec2(1280, 800);
    ImGui::NewFrame();
    app.testSpectrumWidget().draw("Spectrum Analyzer");
    ImGui::Render();
    const auto &lines = app.testSpectrumWidget().antennaReadoutLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("T_ant 290 K") != std::string::npos);
    CHECK(lines[0].find("G/T -16.624 dB/K") != std::string::npos);
    CHECK(lines[0].find("P_received at input peak -29.4478 dBm") != std::string::npos);
}
