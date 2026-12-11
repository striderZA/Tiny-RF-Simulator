#include "adc_engine.h"
#include "amplifier_engine.h"
#include "attenuator_engine.h"
#include "coax_cable_engine.h"
#include "combiner_engine.h"
#include "equalizer_engine.h"
#include "ideal_filter_engine.h"
#include "mixer_engine.h"
#include "node_graph_engine.h"
#include "pfb_channelizer_engine.h"
#include "s_parameter_data.h"
#include "signal_generator_engine.h"
#include "spectrum.h"
#include "spectrum_analyzer_engine.h"
#include "splitter_engine.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <initializer_list>
#include <map>
#include <vector>

using Catch::Approx;
using Catch::Matchers::WithinAbs;

TEST_CASE("Spectrum: is_complex_baseband defaults to false", "[spectrum][domain]") {
    Spectrum s;
    REQUIRE(s.is_complex_baseband == false);
}

TEST_CASE("conjugateSymmetricExpand: splits a real tone into +-fc half-power pair",
          "[spectrum][euler]") {
    std::vector<Spectrum::Tone> in = {{250e6, -20.0, 45.0}};
    auto out = conjugateSymmetricExpand(in);

    REQUIRE(out.size() == 2);

    const double expected_power = -20.0 - 10.0 * std::log10(2.0); // -23.0103 dBm

    bool found_pos = false, found_neg = false;
    for (const auto &t : out) {
        if (t.freq_Hz > 0.0) {
            found_pos = true;
            REQUIRE_THAT(t.freq_Hz, WithinAbs(250e6, 1e-6));
            REQUIRE_THAT(t.power_dBm, WithinAbs(expected_power, 1e-9));
            REQUIRE_THAT(t.phase_deg, WithinAbs(45.0, 1e-9));
        } else {
            found_neg = true;
            REQUIRE_THAT(t.freq_Hz, WithinAbs(-250e6, 1e-6));
            REQUIRE_THAT(t.power_dBm, WithinAbs(expected_power, 1e-9));
            REQUIRE_THAT(t.phase_deg, WithinAbs(-45.0, 1e-9));
        }
    }
    REQUIRE(found_pos);
    REQUIRE(found_neg);
}

TEST_CASE("conjugateSymmetricExpand: DC tone is not mirrored or split", "[spectrum][euler]") {
    std::vector<Spectrum::Tone> in = {{0.0, -10.0, 0.0}};
    auto out = conjugateSymmetricExpand(in);

    REQUIRE(out.size() == 1);
    REQUIRE(out[0].freq_Hz == 0.0);
    REQUIRE_THAT(out[0].power_dBm, WithinAbs(-10.0, 1e-9));
}

TEST_CASE("conjugateSymmetricExpand: multiple tones each expand independently",
          "[spectrum][euler]") {
    std::vector<Spectrum::Tone> in = {{100e6, -10.0, 0.0}, {0.0, -5.0, 0.0}, {200e6, -30.0, 90.0}};
    auto out = conjugateSymmetricExpand(in);

    // Two real tones (2 mirrors each) + one DC tone (unmirrored) = 5 entries
    REQUIRE(out.size() == 5);
}

TEST_CASE("conjugateSymmetricExpand: empty input produces empty output", "[spectrum][euler]") {
    std::vector<Spectrum::Tone> in;
    auto out = conjugateSymmetricExpand(in);
    REQUIRE(out.empty());
}

namespace {
std::string amplifierS2pPath() {
    return std::string(PROJECT_SOURCE_DIR) + "/component_data/amplifiers/adm-3844psm/"
                                             "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}
std::string attenuatorS2pPath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/fixed_attenuators/atn01-0040psm/ATN01-0040PSM_SM_25C_De.s2p";
}
} // namespace

TEST_CASE("SignalGenerator: output is_complex_baseband is always false", "[domain][generator]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.update(0.0);
    REQUIRE(gen.node().outputs[0].is_complex_baseband == false);
}

TEST_CASE("Amplifier: propagates is_complex_baseband (ideal mode)", "[domain][amplifier]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_W.assign(2, 1e-21);
    in.noise_added_W.assign(2, 0.0);
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    amp.node().inputs[0] = &in;
    amp.update(0.0);

    REQUIRE(amp.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("Amplifier: propagates is_complex_baseband (S-param mode)", "[domain][amplifier]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(amplifierS2pPath());
    REQUIRE(amp.sparamMode());

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_W.assign(2, 1e-21);
    in.noise_added_W.assign(2, 0.0);
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    amp.node().inputs[0] = &in;
    amp.update(0.0);

    REQUIRE(amp.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("Attenuator: propagates is_complex_baseband (manual mode)", "[domain][attenuator]") {
    NodeGraphEngine graph;
    AttenuatorEngine atten(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_W.assign(2, 1e-21);
    in.noise_added_W.assign(2, 0.0);
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    atten.node().inputs[0] = &in;
    atten.update(0.0);

    REQUIRE(atten.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("Attenuator: propagates is_complex_baseband (S-param mode)", "[domain][attenuator]") {
    NodeGraphEngine graph;
    AttenuatorEngine atten(0, graph);
    atten.setSParamFilepath(attenuatorS2pPath());

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_W.assign(2, 1e-21);
    in.noise_added_W.assign(2, 0.0);
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    atten.node().inputs[0] = &in;
    atten.update(0.0);

    REQUIRE(atten.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("SignalGenerator+Amplifier: false flag also propagates", "[domain][amplifier]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);

    Spectrum in; // is_complex_baseband defaults false
    in.frequencies = {1e9, 2e9};
    in.noise_W.assign(2, 1e-21);
    in.noise_added_W.assign(2, 0.0);
    in.noise_total_W.assign(2, 1e-21);

    amp.node().inputs[0] = &in;
    amp.update(0.0);

    REQUIRE(amp.node().outputs[0].is_complex_baseband == false);
}

TEST_CASE("Combiner: propagates is_complex_baseband when both inputs are complex baseband",
          "[domain][combiner]") {
    NodeGraphEngine graph;
    CombinerEngine comb(0, graph);

    Spectrum in0, in1;
    in0.frequencies = {1e9, 2e9};
    in0.noise_total_W.assign(2, 1e-21);
    in0.is_complex_baseband = true;
    in1.frequencies = {1e9, 2e9};
    in1.noise_total_W.assign(2, 1e-21);
    in1.is_complex_baseband = true;

    comb.node().inputs[0] = &in0;
    comb.node().inputs[1] = &in1;
    comb.update(0.0);

    REQUIRE(comb.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("Equalizer: propagates is_complex_baseband (ideal mode)", "[domain][equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    eq.node().inputs[0] = &in;
    eq.update(0.0);

    REQUIRE(eq.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("IdealFilter: propagates is_complex_baseband", "[domain][ideal_filter]") {
    NodeGraphEngine graph;
    IdealFilterEngine flt(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    flt.node().inputs[0] = &in;
    flt.update(0.0);

    REQUIRE(flt.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("CoaxCable: propagates is_complex_baseband", "[domain][coax]") {
    NodeGraphEngine graph;
    CoaxCableEngine coax(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    coax.node().inputs[0] = &in;
    coax.update(0.0);

    REQUIRE(coax.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("Splitter: propagates is_complex_baseband to both outputs", "[domain][splitter]") {
    NodeGraphEngine graph;
    SplitterEngine splitter(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    splitter.node().inputs[0] = &in;
    splitter.update(0.0);

    REQUIRE(splitter.node().outputs[0].is_complex_baseband == true);
    REQUIRE(splitter.node().outputs[1].is_complex_baseband == true);
}

TEST_CASE("Mixer: propagates is_complex_baseband", "[domain][mixer]") {
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    mixer.node().inputs[0] = &in;
    mixer.update(0.0);

    REQUIRE(mixer.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("PFBChannelizer: propagates is_complex_baseband", "[domain][pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);
    in.is_complex_baseband = true;

    pfb.setFs_Hz(400e6);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    REQUIRE(pfb.node().outputs[0].is_complex_baseband == true);
}

TEST_CASE("SParameterData::applyToSpectrum propagates is_complex_baseband", "[domain][sparam]") {
    SParameterData sparam;
    bool loaded =
        sparam.load(std::string(PROJECT_SOURCE_DIR) + "/component_data/amplifiers/adm-3844psm/"
                                                      "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p");
    REQUIRE(loaded);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.is_complex_baseband = true;

    Spectrum out;
    sparam.applyToSpectrum(in, out, 0); // loaded() == true -> reaches the propagation line

    REQUIRE(out.is_complex_baseband == true);
}

TEST_CASE("SParameterData::applyToSpectrum defaults is_complex_baseband when not loaded",
          "[domain][sparam]") {
    SParameterData sparam; // not loaded()
    Spectrum in;
    in.is_complex_baseband = true;
    Spectrum out;
    sparam.applyToSpectrum(in, out, 0); // early-return path, never reaches the propagation line
    REQUIRE(out.is_complex_baseband == false);
}

TEST_CASE("AdcEngine: output is_complex_baseband is true (populated input)", "[domain][adc]") {
    NodeGraphEngine graph;
    AdcEngine adc(0, graph);
    adc.setFs_Hz(1e9);

    Spectrum in;
    in.frequencies.resize(101);
    for (int i = 0; i < 101; ++i)
        in.frequencies[i] = i * 5e6;
    in.noise_W.assign(101, 1e-20);
    in.noise_added_W.assign(101, 0.0);
    in.noise_total_W.assign(101, 1e-20);
    in.tones.push_back({250e6, -20.0, 45.0});

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    REQUIRE(adc.node().outputs[0].is_complex_baseband == true);
    // A real tone is split into conjugate half-power components at the ADC boundary; the
    // selected DDC component therefore carries the physical -3.0103 dB conversion loss.
    REQUIRE(adc.node().outputs[0].tones.size() == 1);
    REQUIRE(adc.node().outputs[0].tones[0].power_dBm == Approx(-20.0 - 10.0 * std::log10(2.0)));
    REQUIRE(adc.node().outputs[0].tones[0].phase_deg == Approx(45.0));
}

TEST_CASE("AdcEngine: output is_complex_baseband is true (empty input)", "[domain][adc]") {
    NodeGraphEngine graph;
    AdcEngine adc(1, graph);
    adc.setFs_Hz(1e9);

    adc.node().inputs[0] = nullptr;
    adc.update(0.0);

    REQUIRE(adc.node().outputs[0].is_complex_baseband == true);
    REQUIRE(adc.node().outputs[0].frequencies.empty());
}

TEST_CASE("SpectrumAnalyzer: real-domain tone renders as +-fc half-power pair",
          "[domain][spectrum_analyzer]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);

    Spectrum spec;
    spec.frequencies.resize(41);
    for (int i = 0; i < 41; ++i)
        spec.frequencies[i] = -100e6 + i * 5e6; // bin width 5 MHz, spans -100..+100 MHz
    spec.tones = {{50e6, -20.0, 0.0}};
    spec.noise_total_W.assign(41, 1e-21);
    spec.is_complex_baseband = false;
    spec.generation = 1;

    auto trace = sa.renderSpectrum(spec);

    // Bin for +50 MHz: index (50e6 - (-100e6)) / 5e6 = 30. Bin for -50 MHz: index 10.
    REQUIRE(trace.size() == 41);
    const double expected_power = -20.0 - 10.0 * std::log10(2.0); // ~-23.01 dBm
    REQUIRE_THAT(trace[30], WithinAbs(expected_power, 1.0));
    REQUIRE_THAT(trace[10], WithinAbs(expected_power, 1.0));
    // Neither half-power bin should read the full -20 dBm (that would mean no split happened).
    REQUIRE(trace[30] < -20.0 + 0.5);
}

TEST_CASE("SpectrumAnalyzer: complex-baseband tone renders unchanged (no mirroring)",
          "[domain][spectrum_analyzer]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);

    Spectrum spec;
    spec.frequencies.resize(41);
    for (int i = 0; i < 41; ++i)
        spec.frequencies[i] = -100e6 + i * 5e6;
    spec.tones = {{50e6, -20.0, 0.0}};
    spec.noise_total_W.assign(41, 1e-21);
    spec.is_complex_baseband = true;
    spec.generation = 1;

    auto trace = sa.renderSpectrum(spec);

    REQUIRE(trace.size() == 41);
    REQUIRE_THAT(trace[30], WithinAbs(-20.0, 1.0)); // full power at +50 MHz, unchanged
    // -50 MHz bin should show only the noise floor, not a mirrored tone (well below the tone's
    // own -20 dBm and below the would-be mirror power of ~-23 dBm).
    REQUIRE(trace[10] < -50.0);
}

// ---- fs_Hz propagation (issues #43/#54) ----

TEST_CASE("Mixer: propagates fs_Hz", "[domain][mixer]") {
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    mixer.node().inputs[0] = &in;
    mixer.update(0.0);

    REQUIRE(mixer.node().outputs[0].fs_Hz == Approx(500e6));
}

TEST_CASE("Splitter: propagates fs_Hz to both outputs", "[domain][splitter]") {
    NodeGraphEngine graph;
    SplitterEngine splitter(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    splitter.node().inputs[0] = &in;
    splitter.update(0.0);

    REQUIRE(splitter.node().outputs[0].fs_Hz == Approx(500e6));
    REQUIRE(splitter.node().outputs[1].fs_Hz == Approx(500e6));
}

TEST_CASE("CoaxCable: propagates fs_Hz", "[domain][coax]") {
    NodeGraphEngine graph;
    CoaxCableEngine coax(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    coax.node().inputs[0] = &in;
    coax.update(0.0);

    REQUIRE(coax.node().outputs[0].fs_Hz == Approx(500e6));
}

TEST_CASE("Amplifier: propagates fs_Hz (ideal gain mode)", "[domain][amplifier]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(10.0);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    amp.node().inputs[0] = &in;
    amp.update(0.0);

    REQUIRE(amp.node().outputs[0].fs_Hz == Approx(500e6));
}

TEST_CASE("Amplifier: propagates fs_Hz (S-param mode)", "[domain][amplifier]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(amplifierS2pPath());
    REQUIRE(amp.sparamLoaded());

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    amp.node().inputs[0] = &in;
    amp.update(0.0);

    REQUIRE(amp.node().outputs[0].fs_Hz == Approx(500e6));
}

TEST_CASE("Attenuator: propagates fs_Hz (S-param mode)", "[domain][attenuator]") {
    NodeGraphEngine graph;
    AttenuatorEngine atten(0, graph);
    atten.setSParamFilepath(attenuatorS2pPath());
    REQUIRE(atten.sparamMode());

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    atten.node().inputs[0] = &in;
    atten.update(0.0);

    REQUIRE(atten.node().outputs[0].fs_Hz == Approx(500e6));
}

TEST_CASE("Combiner: propagates fs_Hz", "[domain][combiner]") {
    NodeGraphEngine graph;
    CombinerEngine comb(0, graph);

    Spectrum in0, in1;
    in0.frequencies = {1e9, 2e9};
    in0.noise_total_W.assign(2, 1e-21);
    in0.fs_Hz = 500e6;
    in1.frequencies = {1e9, 2e9};
    in1.noise_total_W.assign(2, 1e-21);
    in1.fs_Hz = 500e6;

    comb.node().inputs[0] = &in0;
    comb.node().inputs[1] = &in1;
    comb.update(0.0);

    REQUIRE(comb.node().outputs[0].fs_Hz == Approx(500e6));
}

TEST_CASE("Attenuator: propagates fs_Hz (manual mode)", "[domain][attenuator]") {
    NodeGraphEngine graph;
    AttenuatorEngine atten(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    atten.node().inputs[0] = &in;
    atten.update(0.0);

    REQUIRE(atten.node().outputs[0].fs_Hz == Approx(500e6));
}

TEST_CASE("Equalizer: propagates fs_Hz", "[domain][equalizer]") {
    NodeGraphEngine graph;
    EqualizerEngine eq(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    eq.node().inputs[0] = &in;
    eq.update(0.0);

    REQUIRE(eq.node().outputs[0].fs_Hz == Approx(500e6));
}

TEST_CASE("IdealFilter: propagates fs_Hz", "[domain][ideal_filter]") {
    NodeGraphEngine graph;
    IdealFilterEngine flt(0, graph);

    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W.assign(2, 1e-21);
    in.fs_Hz = 500e6;

    flt.node().inputs[0] = &in;
    flt.update(0.0);

    REQUIRE(flt.node().outputs[0].fs_Hz == Approx(500e6));
}

// Real multi-engine post-ADC chains: fs_Hz must reach the PFB and channels must be populated
// without any manual setFs_Hz() (issues #43/#54 regression tests).

static bool anyChannelHasContent(const PFBChannelizerEngine &pfb) {
    for (const auto &ch : pfb.channels()) {
        if (!ch.tones.empty() || ch.noise_W > 0.0)
            return true;
    }
    return false;
}

TEST_CASE("ADC+Mixer: fs_Hz reaches PFB and channels are populated", "[domain][adc][mixer][pfb]") {
    NodeGraphEngine graph;
    AdcEngine adc(0, graph);
    adc.setFs_Hz(1e9);

    Spectrum in;
    in.frequencies.resize(101);
    for (int i = 0; i < 101; ++i)
        in.frequencies[i] = i * 5e6; // 0..500 MHz
    in.noise_W.assign(101, 1e-20);
    in.noise_added_W.assign(101, 0.0);
    in.noise_total_W.assign(101, 1e-20);
    in.tones.push_back({250e6, -20.0, 0.0}); // Fs/4 -> DDC maps to DC

    adc.node().inputs[0] = &in;
    adc.update(0.0);
    REQUIRE(adc.node().outputs[0].fs_Hz == Approx(500e6)); // Fs/2

    MixerEngine mix(1, graph);
    mix.setLoFreq_Hz(100e6);
    mix.node().inputs[0] = &adc.node().outputs[0];
    mix.update(0.0);
    REQUIRE(mix.node().outputs[0].fs_Hz == Approx(500e6));

    PFBChannelizerEngine pfb(2, graph);
    pfb.setChannelCount(32);
    pfb.node().inputs[0] = &mix.node().outputs[0];
    pfb.update(0.0);

    REQUIRE(pfb.fs_Hz() == Approx(500e6));
    REQUIRE(!pfb.node().outputs[0].frequencies.empty());
    REQUIRE(pfb.channels().size() == 32);
    REQUIRE(anyChannelHasContent(pfb));
}

TEST_CASE("ADC to PFB carries one selected complex tone", "[domain][adc][pfb]") {
    NodeGraphEngine graph;
    AdcEngine adc(3, graph);
    adc.setFs_Hz(1e9);

    Spectrum in;
    in.frequencies.resize(101);
    for (int i = 0; i < 101; ++i)
        in.frequencies[i] = i * 5e6;
    in.noise_total_W.assign(101, 0.0);
    in.tones.push_back({257.8125e6, -20.0, 30.0}); // DDC -> +7.8125 MHz, PFB channel 16

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    PFBChannelizerEngine pfb(4, graph);
    pfb.setActiveChannel(16); // center = +7.8125 MHz for M=32, Fs=500 MHz
    pfb.node().inputs[0] = &adc.node().outputs[0];
    pfb.update(0.0);

    REQUIRE(pfb.node().outputs[0].is_complex_baseband);
    REQUIRE(pfb.node().outputs[0].tones.size() == 1);
    // The channel output is channel-relative: the tone sat on channel 16's
    // centre, so it reads 0 Hz offset there (the full-band output keeps 7.8125 MHz).
    REQUIRE(pfb.node().outputs[0].tones[0].freq_Hz == Approx(0.0).margin(1e-6));
    REQUIRE(pfb.node().outputs[0].tones[0].power_dBm == Approx(-20.0 - 10.0 * std::log10(2.0)));
    REQUIRE(pfb.node().outputs[0].tones[0].phase_deg == Approx(30.0));

    const auto &full = pfb.node().outputs[1];
    REQUIRE(full.is_complex_baseband);
    REQUIRE(full.tones.size() == 1);
    REQUIRE(full.tones[0].freq_Hz == Approx(7.8125e6).margin(1.0));
    REQUIRE(full.tones[0].power_dBm == Approx(-20.0 - 10.0 * std::log10(2.0)));
    REQUIRE(full.tones[0].phase_deg == Approx(30.0));
}

TEST_CASE("ADC+Amplifier(gain): fs_Hz reaches PFB and channels are populated",
          "[domain][adc][amp][pfb]") {
    NodeGraphEngine graph;
    AdcEngine adc(0, graph);
    adc.setFs_Hz(1e9);

    Spectrum in;
    in.frequencies.resize(101);
    for (int i = 0; i < 101; ++i)
        in.frequencies[i] = i * 5e6; // 0..500 MHz
    in.noise_W.assign(101, 1e-20);
    in.noise_added_W.assign(101, 0.0);
    in.noise_total_W.assign(101, 1e-20);
    in.tones.push_back({250e6, -20.0, 0.0}); // Fs/4 -> DDC maps to DC

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    AmplifierEngine amp(1, graph);
    amp.setGain_dB(10.0);
    amp.node().inputs[0] = &adc.node().outputs[0];
    amp.update(0.0);
    REQUIRE(amp.node().outputs[0].fs_Hz == Approx(500e6));

    PFBChannelizerEngine pfb(2, graph);
    pfb.setChannelCount(32);
    pfb.node().inputs[0] = &amp.node().outputs[0];
    pfb.update(0.0);

    REQUIRE(pfb.fs_Hz() == Approx(500e6));
    REQUIRE(!pfb.node().outputs[0].frequencies.empty());
    REQUIRE(pfb.channels().size() == 32);
    REQUIRE(anyChannelHasContent(pfb));
}

TEST_CASE("ADC decimation: Fs/D output rate propagates to PFB", "[domain][adc][pfb]") {
    NodeGraphEngine graph;
    AdcEngine adc(0, graph);
    adc.setFs_Hz(1e9);
    adc.setDecimation(4);

    Spectrum in;
    in.frequencies.resize(101);
    for (int i = 0; i < 101; ++i)
        in.frequencies[i] = i * 5e6; // 0..500 MHz
    in.noise_W.assign(101, 1e-20);
    in.noise_added_W.assign(101, 0.0);
    in.noise_total_W.assign(101, 1e-20);
    in.tones.push_back({250e6, -20.0, 0.0}); // Fs/4 -> DDC maps to DC

    adc.node().inputs[0] = &in;
    adc.update(0.0);
    REQUIRE(adc.node().outputs[0].fs_Hz == Approx(250e6)); // Fs / decimation

    PFBChannelizerEngine pfb(1, graph);
    pfb.setChannelCount(32);
    pfb.node().inputs[0] = &adc.node().outputs[0];
    pfb.update(0.0);

    // PFB consumes the propagated 250e6 input rate without manual setFs_Hz().
    REQUIRE(pfb.fs_Hz() == Approx(250e6));
    REQUIRE(pfb.node().outputs[0].is_complex_baseband == true);
    REQUIRE(!pfb.node().outputs[0].frequencies.empty());
    REQUIRE(pfb.channels().size() == 32);
    REQUIRE(anyChannelHasContent(pfb));
}

namespace {
constexpr double kDensity_W_per_Hz = 1e-20;
const double kGS = dbToLinear(-6.0) * kDensity_W_per_Hz;
constexpr double kMargin_W_per_Hz = 1e-26;

std::vector<double> gridMHz(int start_MHz, int stop_MHz, int step_MHz) {
    std::vector<double> f;
    for (int m = start_MHz; m <= stop_MHz; m += step_MHz)
        f.push_back(static_cast<double>(m) * 1e6);
    return f;
}

std::vector<double> noiseAtMHz(const std::vector<double> &freqs, std::initializer_list<int> mhz) {
    std::vector<double> n(freqs.size(), 0.0);
    for (size_t i = 0; i < freqs.size(); ++i)
        for (int m : mhz)
            if (freqs[i] == static_cast<double>(m) * 1e6)
                n[i] = kDensity_W_per_Hz;
    return n;
}

struct MixerNoiseRun {
    std::vector<double> frequencies;
    std::vector<double> noise_W;
};

MixerNoiseRun runMixerNoise(const std::vector<double> &freqs, const std::vector<double> &noise,
                            double lo_Hz, bool complex = false) {
    NodeGraphEngine graph;
    Spectrum input;
    input.frequencies = freqs;
    input.noise_total_W = noise;
    input.is_complex_baseband = complex;

    MixerEngine mixer(0, graph);
    mixer.setLoFreq_Hz(lo_Hz);
    mixer.node().inputs[0] = &input;
    mixer.update(0.0);

    const auto &out = mixer.node().outputs[0];
    return {out.frequencies, out.noise_W};
}

void requireDeposits(const MixerNoiseRun &run, const std::map<double, double> &expected) {
    REQUIRE(run.frequencies.size() == run.noise_W.size());
    for (size_t i = 0; i < run.frequencies.size(); ++i) {
        const auto it = expected.find(run.frequencies[i]);
        const double want = it == expected.end() ? 0.0 : it->second;
        INFO("bin " << run.frequencies[i] << " Hz");
        REQUIRE(run.noise_W[i] == Approx(want).margin(kMargin_W_per_Hz));
    }
}

double depositAt(const MixerNoiseRun &run, double f_Hz) {
    for (size_t i = 0; i < run.frequencies.size(); ++i)
        if (run.frequencies[i] == f_Hz)
            return run.noise_W[i];
    FAIL("no output bin at " << f_Hz << " Hz");
    return 0.0;
}
} // namespace

TEST_CASE("Mixer real noise: symmetric input on two-sided grid lands on mirrored bins",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    const auto run = runMixerNoise(f, noiseAtMHz(f, {-20, 20}), 10e6);
    requireDeposits(run, {{-30e6, kGS}, {-10e6, kGS}, {10e6, kGS}, {30e6, kGS}});
}
TEST_CASE("Mixer real noise: midpoint ties on mirrored pair resolve away from zero",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    const auto run = runMixerNoise(f, noiseAtMHz(f, {-20, 20}), 5e6);
    requireDeposits(run, {{-30e6, kGS}, {-20e6, kGS}, {20e6, kGS}, {30e6, kGS}});
}
TEST_CASE("Mixer real noise: sign reversal of a single tone mirrors the output",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    const auto pos = runMixerNoise(f, noiseAtMHz(f, {20}), 5e6);
    const auto neg = runMixerNoise(f, noiseAtMHz(f, {-20}), 5e6);
    REQUIRE(depositAt(pos, 20e6) + depositAt(pos, 30e6) > 0.0);
    const size_t n = f.size();
    for (size_t i = 0; i < n; ++i)
        REQUIRE(neg.noise_W[n - 1 - i] == Approx(pos.noise_W[i]).margin(kMargin_W_per_Hz));
}
TEST_CASE("Mixer real noise: off-midpoint targets take the nearest bin",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    const auto run = runMixerNoise(f, noiseAtMHz(f, {20}), 5e6 + 1e3);
    requireDeposits(run, {{10e6, kGS}, {30e6, kGS}});
}
TEST_CASE("Mixer real noise: rounding-scale offset from a midpoint is still a tie",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    const auto run = runMixerNoise(f, noiseAtMHz(f, {20}), 5e6 + 1e-8);
    requireDeposits(run, {{20e6, kGS}, {30e6, kGS}});
}
TEST_CASE("Mixer real noise: one-sided input on two-sided grid deposits only its own targets",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    const auto run = runMixerNoise(f, noiseAtMHz(f, {20}), 5e6);
    requireDeposits(run, {{20e6, kGS}, {30e6, kGS}});
}
TEST_CASE("Mixer real noise: asymmetric grid keeps mirrored core bins equal",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-60, 40, 10);
    const std::vector<double> flat(f.size(), kDensity_W_per_Hz);
    const auto run = runMixerNoise(f, flat, 10e6);
    for (int m = -30; m <= 30; m += 10) {
        INFO("core bin " << m << " MHz");
        REQUIRE(depositAt(run, static_cast<double>(m) * 1e6) == Approx(2.0 * kGS));
    }
    for (int m = 10; m <= 30; m += 10)
        REQUIRE(depositAt(run, static_cast<double>(m) * 1e6) ==
                Approx(depositAt(run, -static_cast<double>(m) * 1e6)));
}
TEST_CASE("Mixer real noise: exact DC targets split between mirrored bins when no DC bin exists",
          "[mixer][domain][noise_symmetry]") {
    const std::vector<double> f{-15e6, -5e6, 5e6, 15e6};
    const auto run = runMixerNoise(f, {0.0, kDensity_W_per_Hz, kDensity_W_per_Hz, 0.0}, 5e6);
    requireDeposits(run, {{-15e6, kGS}, {-5e6, kGS}, {5e6, kGS}, {15e6, kGS}});
}

TEST_CASE("Mixer real noise: near-zero targets split only within the tolerance",
          "[mixer][domain][noise_symmetry]") {
    const std::vector<double> f{-15e6, -5e6, 5e6, 15e6};
    const std::vector<double> n{0.0, 0.0, kDensity_W_per_Hz, 0.0};
    SECTION("rounding-scale target") {
        requireDeposits(runMixerNoise(f, n, 5e6 + 1e-9),
                        {{-5e6, 0.5 * kGS}, {5e6, 0.5 * kGS}, {15e6, kGS}});
    }
    SECTION("outside the tolerance") {
        requireDeposits(runMixerNoise(f, n, 5e6 + 1e-6), {{-5e6, kGS}, {15e6, kGS}});
    }
}
TEST_CASE("Mixer real noise: exact DC targets deposit whole contribution at a DC bin",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-10, 10, 5);
    const auto run = runMixerNoise(f, noiseAtMHz(f, {-5, 5}), 5e6);
    requireDeposits(run, {{-10e6, kGS}, {0.0, 2.0 * kGS}, {10e6, kGS}});
}

// Widths are half the distance between neighbours (end bins use their adjacent spacing).
// Each 12.5 MHz-wide source bin moves to a 17.5 MHz-wide destination.
TEST_CASE("Mixer real noise: nonuniform translation conserves bin-width-weighted power",
          "[mixer][domain][noise_symmetry]") {
    const std::vector<double> f{-40e6, -20e6, -5e6, 5e6, 20e6, 40e6};
    const auto run =
        runMixerNoise(f, {0.0, 0.0, kDensity_W_per_Hz, kDensity_W_per_Hz, 0.0, 0.0}, 15e6);
    requireDeposits(
        run, {{-20e6, kGS * 12.5 / 17.5}, {-5e6, kGS}, {5e6, kGS}, {20e6, kGS * 12.5 / 17.5}});
}

TEST_CASE("Mixer real noise: DC split conserves power across unequal bin widths",
          "[mixer][domain][noise_symmetry]") {
    const std::vector<double> f{-30e6, -10e6, -5e6, 5e6, 20e6, 40e6};
    const auto run = runMixerNoise(f, {0.0, 0.0, 0.0, kDensity_W_per_Hz, 0.0, 0.0}, 5e6);
    requireDeposits(run, {{-5e6, kGS * 5.0 / 6.0}, {5e6, kGS * 1.5}});
}

TEST_CASE("Mixer real noise: negative-only grid retains signed products",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, -10, 10);
    requireDeposits(runMixerNoise(f, noiseAtMHz(f, {-20}), 5e6), {{-30e6, kGS}, {-20e6, kGS}});
}
TEST_CASE("Mixer real noise: targets outside the grid are dropped, not wrapped",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-20, 20, 10);
    requireDeposits(runMixerNoise(f, noiseAtMHz(f, {20}), 10e6), {{10e6, kGS}});
    requireDeposits(runMixerNoise(f, noiseAtMHz(f, {-20}), 10e6), {{-10e6, kGS}});
}
TEST_CASE("Mixer real noise: LO at 0 Hz keeps per-input deposits independent",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    const auto pos = runMixerNoise(f, noiseAtMHz(f, {20}), 0.0);
    const auto neg = runMixerNoise(f, noiseAtMHz(f, {-20}), 0.0);
    const auto both = runMixerNoise(f, noiseAtMHz(f, {-20, 20}), 0.0);
    requireDeposits(both, {{-20e6, 2.0 * kGS}, {20e6, 2.0 * kGS}});
    for (size_t i = 0; i < f.size(); ++i)
        REQUIRE(both.noise_W[i] ==
                Approx(pos.noise_W[i] + neg.noise_W[i]).margin(kMargin_W_per_Hz));
}
TEST_CASE("Mixer real noise: one-sided grid keeps |f-LO| and f+LO deposits",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(0, 500, 10);
    const std::vector<double> flat(f.size(), kDensity_W_per_Hz);
    const auto run = runMixerNoise(f, flat, 100e6);
    REQUIRE(depositAt(run, 50e6) == Approx(2.0 * kGS));
    REQUIRE(depositAt(run, 100e6) == Approx(3.0 * kGS));
    REQUIRE(depositAt(run, 300e6) == Approx(2.0 * kGS));
}
TEST_CASE("Mixer complex noise: translation stays signed and is not mirrored",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    const auto run = runMixerNoise(f, noiseAtMHz(f, {-20}), 10e6, true);
    requireDeposits(run, {{-30e6, kGS}, {-10e6, kGS}});
}

namespace {
// Mirrors the width definition documented in mixer_engine.cpp: half the distance to the neighbours,
// end bins use their adjacent spacing.
double binWidth(const std::vector<double> &f, size_t i) {
    if (i == 0)
        return f[1] - f[0];
    if (i + 1 == f.size())
        return f[i] - f[i - 1];
    return (f[i + 1] - f[i - 1]) * 0.5;
}

void requireBinsRelative(const MixerNoiseRun &run, const std::vector<double> &expected) {
    REQUIRE(run.noise_W.size() == expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        INFO("bin " << run.frequencies[i] << " Hz");
        REQUIRE(run.noise_W[i] == Approx(expected[i]).epsilon(1e-12));
    }
}
} // namespace

TEST_CASE("Mixer real noise: exact negative bin with 1-ULP neighbours keeps its own deposit",
          "[mixer][domain][noise_symmetry]") {
    const double c = -20e6;
    const double lo = std::nextafter(c, -INFINITY);
    const double hi = std::nextafter(c, INFINITY);
    const std::vector<double> f{-30e6, lo, c, hi, 30e6};
    const std::vector<double> n{0.0, kDensity_W_per_Hz, 2.0 * kDensity_W_per_Hz,
                                3.0 * kDensity_W_per_Hz, 0.0};
    // LO 0 deposits each input bin at its own frequency twice (f - LO and f + LO).
    const double G = dbToLinear(-6.0);
    const auto run = runMixerNoise(f, n, 0.0);
    requireBinsRelative(run, {0.0, 2.0 * G * n[1], 2.0 * G * n[2], 2.0 * G * n[3], 0.0});
}

TEST_CASE("Mixer real noise: DC selects nearest asymmetric tiny central bin",
          "[mixer][domain][noise_symmetry]") {
    const std::vector<double> f{-20e9, -1e-6, 1e-5, 1e6, 20e9};
    const double G = dbToLinear(-6.0);
    const double D = kDensity_W_per_Hz;
    const double P = G * D * binWidth(f, 3);
    const auto run = runMixerNoise(f, {0.0, 0.0, 0.0, D, 0.0}, 1e6);
    requireBinsRelative(run, {0.0, P / binWidth(f, 1), 0.0, G * D, 0.0});
}

TEST_CASE("Mixer real noise: DC from 1 MHz splits across mirrored tiny central bins by width",
          "[mixer][domain][noise_symmetry]") {
    const std::vector<double> f{-20e9, -1e-6, 1e-6, 1e6, 20e9};
    const double G = dbToLinear(-6.0);
    const double D = kDensity_W_per_Hz;
    const double P = G * D * binWidth(f, 3);
    const auto run = runMixerNoise(f, {0.0, 0.0, 0.0, D, 0.0}, 1e6);
    requireBinsRelative(run, {0.0, 0.5 * P / binWidth(f, 1), 0.5 * P / binWidth(f, 2), G * D, 0.0});
}

TEST_CASE("Mixer real noise: negative grid with 10/23 ULP spacing conserves weighted power under "
          "clipping",
          "[mixer][domain][noise_symmetry]") {
    const double f0 = -1e9;
    const double u = std::nextafter(f0, 0.0) - f0;
    const double x1 = f0 + 10.0 * u;
    const double x2 = x1 + 23.0 * u;
    const double x3 = x2 + 23.0 * u;
    const double x4 = x3 + 23.0 * u;
    const std::vector<double> f{f0, x1, x2, x3, x4};
    const double G = dbToLinear(-6.0);
    const double D = kDensity_W_per_Hz;
    // LO 20 ULP: f0+10u-20u falls below the grid and is clipped; f0+30u lands on x2 (no tie).
    const auto run = runMixerNoise(f, {0.0, D, 0.0, 0.0, 0.0}, 20.0 * u);
    const double P = G * D * binWidth(f, 1);
    requireBinsRelative(run, {0.0, 0.0, P / binWidth(f, 2), 0.0, 0.0});
    double weighted = 0.0;
    for (size_t i = 0; i < f.size(); ++i)
        weighted += run.noise_W[i] * binWidth(f, i);
    REQUIRE(weighted == Approx(P).epsilon(1e-12));
}

TEST_CASE("Mixer complex noise: half-bin ties resolve to the lower bin and clipped edges drop",
          "[mixer][domain][noise_symmetry]") {
    const auto f = gridMHz(-30, 30, 10);
    // LO 5 MHz is half a bin: -25 and -15 tie, 25 ties, and -35/35 fall outside the grid.
    const auto run = runMixerNoise(f, noiseAtMHz(f, {-30, -20, 30}), 5e6, true);
    requireDeposits(run, {{-30e6, 2.0 * kGS}, {-20e6, kGS}, {20e6, kGS}});
}
