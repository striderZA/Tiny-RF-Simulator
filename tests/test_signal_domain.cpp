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
#include <stdexcept>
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
    return std::string(PROJECT_SOURCE_DIR) + "/component_data/library/amplifiers/marki/"
                                             "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}
std::string attenuatorS2pPath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/library/attenuators/marki/ATN01-0040PSM_SM_25C_De.s2p";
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

namespace {
Spectrum mixerOutputForTone(MixerEngine &mixer, double rf_Hz, double power_dBm = -10.0,
                            double phase_deg = 0.0) {
    Spectrum input;
    input.frequencies = {100e6, 1e9, 2e9};
    input.noise_total_W.assign(input.frequencies.size(), 0.0);
    input.tones = {{rf_Hz, power_dBm, phase_deg}};
    input.bumpGeneration();
    mixer.node().inputs[0] = &input;
    mixer.update(0.0);
    return mixer.node().outputs[0];
}

const Spectrum::Tone *findTone(const Spectrum &spectrum, double freq_Hz) {
    for (const auto &tone : spectrum.tones)
        if (std::abs(tone.freq_Hz - freq_Hz) <= 1.0)
            return &tone;
    return nullptr;
}
} // namespace

TEST_CASE("Mixer spur mode emits distortion-flagged order 3 products after the primary pair",
          "[mixer][domain][spur]") {
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);
    mixer.setLoFreq_Hz(2e9);
    mixer.setConversionGain_dB(-6.0);
    mixer.setSpurMode(true);
    mixer.setSpurOrderLimit(3);

    const Spectrum out = mixerOutputForTone(mixer, 1.2e9, -10.0, 20.0);
    REQUIRE(out.tones.size() == 6);
    CHECK(out.tones[0].freq_Hz == Approx(800e6).margin(1.0));
    CHECK(out.tones[0].power_dBm == Approx(-16.0).margin(1e-9));
    CHECK_FALSE(out.tones[0].is_distortion);
    CHECK(out.tones[1].freq_Hz == Approx(3.2e9).margin(1.0));
    CHECK(out.tones[1].power_dBm == Approx(-16.0).margin(1e-9));
    CHECK_FALSE(out.tones[1].is_distortion);

    const double expected_freqs[] = {400e6, 4.4e9, 2.8e9, 5.2e9};
    for (const double expected : expected_freqs) {
        const Spectrum::Tone *spur = findTone(out, expected);
        REQUIRE(spur != nullptr);
        CHECK(spur->is_distortion);
        CHECK(spur->power_dBm == Approx(-16.0).margin(1e-9));
    }
    // Phase follows the signed mixing product: m*LO - n*RF flips the difference product's phase
    // and each RF harmonic contributes n times the input phase.
    CHECK(findTone(out, 400e6)->phase_deg == Approx(40.0).margin(1e-9));
    CHECK(findTone(out, 4.4e9)->phase_deg == Approx(40.0).margin(1e-9));
    CHECK(findTone(out, 2.8e9)->phase_deg == Approx(-20.0).margin(1e-9));
    CHECK(findTone(out, 5.2e9)->phase_deg == Approx(20.0).margin(1e-9));
}

TEST_CASE("Mixer image rejection attenuates the image side of the LO", "[mixer][domain][spur]") {
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);
    mixer.setLoFreq_Hz(2e9);
    mixer.setConversionGain_dB(0.0);
    mixer.setImageRejection_dB(20.0);
    mixer.setSideband(0); // low side: wanted RF above the LO

    const Spectrum wanted = mixerOutputForTone(mixer, 2.5e9, -10.0);
    REQUIRE(wanted.tones.size() == 2);
    CHECK(wanted.tones[0].freq_Hz == Approx(500e6).margin(1.0));
    CHECK(wanted.tones[0].power_dBm == Approx(-10.0).margin(1e-9));
    CHECK(wanted.tones[1].freq_Hz == Approx(4.5e9).margin(1.0));
    CHECK(wanted.tones[1].power_dBm == Approx(-10.0).margin(1e-9));

    const Spectrum image = mixerOutputForTone(mixer, 1.5e9, -10.0);
    REQUIRE(image.tones.size() == 2);
    CHECK(image.tones[0].freq_Hz == Approx(500e6).margin(1.0));
    CHECK(image.tones[0].power_dBm == Approx(-30.0).margin(1e-9));
    CHECK(image.tones[1].freq_Hz == Approx(3.5e9).margin(1.0));
    CHECK(image.tones[1].power_dBm == Approx(-30.0).margin(1e-9));

    mixer.setSideband(1); // high side: wanted RF below the LO
    const Spectrum high_wanted = mixerOutputForTone(mixer, 1.5e9, -10.0);
    REQUIRE(high_wanted.tones.size() == 2);
    CHECK(high_wanted.tones[0].freq_Hz == Approx(500e6).margin(1.0));
    CHECK(high_wanted.tones[0].power_dBm == Approx(-10.0).margin(1e-9));
    const Spectrum high_image = mixerOutputForTone(mixer, 2.5e9, -10.0);
    REQUIRE(high_image.tones.size() == 2);
    CHECK(high_image.tones[0].freq_Hz == Approx(500e6).margin(1.0));
    CHECK(high_image.tones[0].power_dBm == Approx(-30.0).margin(1e-9));
}

TEST_CASE("Mixer LO/RF-to-IF leakage tones follow their isolation settings",
          "[mixer][domain][spur]") {
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);
    mixer.setLoFreq_Hz(2e9);
    mixer.setConversionGain_dB(-6.0);
    mixer.setLoIfIsolation_dB(30.0);
    mixer.setRfIfIsolation_dB(40.0);

    const Spectrum out = mixerOutputForTone(mixer, 2.4e9, -10.0, 25.0);
    REQUIRE(out.tones.size() == 4);
    CHECK(out.tones[0].freq_Hz == Approx(400e6).margin(1.0));
    CHECK_FALSE(out.tones[0].is_distortion);
    CHECK(out.tones[1].freq_Hz == Approx(4.4e9).margin(1.0));
    CHECK_FALSE(out.tones[1].is_distortion);

    const Spectrum::Tone *rf_leak = findTone(out, 2.4e9);
    REQUIRE(rf_leak != nullptr);
    CHECK(rf_leak->is_distortion);
    CHECK(rf_leak->power_dBm == Approx(-50.0).margin(1e-9));
    CHECK(rf_leak->phase_deg == Approx(25.0).margin(1e-9));

    const Spectrum::Tone *lo_leak = findTone(out, 2e9);
    REQUIRE(lo_leak != nullptr);
    CHECK(lo_leak->is_distortion);
    // LO-to-IF leakage is 30 dB below the strongest converted input tone: -10 - 6 - 30.
    CHECK(lo_leak->power_dBm == Approx(-46.0).margin(1e-9));
    CHECK(lo_leak->phase_deg == Approx(0.0).margin(1e-9));

    // The default 200 dB isolation emits no leakage tones.
    MixerEngine isolated(1, graph);
    const Spectrum clean = mixerOutputForTone(isolated, 2.4e9, -10.0, 25.0);
    REQUIRE(clean.tones.size() == 2);
    for (const auto &tone : clean.tones)
        CHECK_FALSE(tone.is_distortion);
}

TEST_CASE("Mixer spur order limit bounds products and the product cache follows the LO",
          "[mixer][domain][spur]") {
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);
    mixer.setLoFreq_Hz(2e9);
    mixer.setConversionGain_dB(0.0);
    mixer.setSpurMode(true);
    mixer.setSpurOrderLimit(99);
    CHECK(mixer.spurOrderLimit() == MixerEngine::kMaxSpurOrderLimit);
    mixer.setSpurOrderLimit(1);
    CHECK(mixer.spurOrderLimit() == MixerEngine::kMinSpurOrderLimit);
    mixer.setSpurOrderLimit(MixerEngine::kMaxSpurOrderLimit);

    Spectrum input;
    input.frequencies = {0.0, 1e9, 2e9};
    input.noise_total_W.assign(input.frequencies.size(), 0.0);
    input.tones = {{1.2e9, 0.0, 0.0}};
    input.bumpGeneration();
    mixer.node().inputs[0] = &input;
    mixer.update(0.0);
    const auto &out = mixer.node().outputs[0];
    // m + n <= 15 gives 105 (m, n) pairs, each with a difference and a sum product.
    REQUIRE(out.tones.size() == 210);
    CHECK(out.tones[0].freq_Hz == Approx(800e6).margin(1.0));
    CHECK(out.tones[1].freq_Hz == Approx(3.2e9).margin(1.0));
    for (std::size_t i = 2; i < out.tones.size(); ++i)
        CHECK(out.tones[i].is_distortion);

    // Changing the LO clears the cached products: the next update moves every product.
    mixer.setLoFreq_Hz(1e9);
    mixer.update(0.0);
    REQUIRE(out.tones.size() == 210);
    CHECK(out.tones[0].freq_Hz == Approx(200e6).margin(1.0));
    CHECK(out.tones[1].freq_Hz == Approx(2.2e9).margin(1.0));
}

TEST_CASE("Mixer image rejection scales image-side noise bins", "[mixer][domain][spur]") {
    NodeGraphEngine graph;
    Spectrum input;
    input.frequencies = gridMHz(0, 500, 50);
    input.noise_total_W.assign(input.frequencies.size(), 0.0);
    input.noise_total_W[1] = kDensity_W_per_Hz; // 50 MHz: image side of a 100 MHz LO
    input.noise_total_W[3] = kDensity_W_per_Hz; // 150 MHz: wanted side
    input.bumpGeneration();

    MixerEngine mixer(0, graph);
    mixer.setLoFreq_Hz(100e6);
    mixer.setImageRejection_dB(20.0);
    mixer.setSideband(0);
    mixer.node().inputs[0] = &input;
    mixer.update(0.0);

    const double G = dbToLinear(-6.0);
    const double D = kDensity_W_per_Hz;
    const double scale = std::pow(10.0, -20.0 / 10.0);
    const auto &out = mixer.node().outputs[0];
    const auto binValue = [&](double freq_Hz) {
        for (std::size_t i = 0; i < out.frequencies.size(); ++i)
            if (std::abs(out.frequencies[i] - freq_Hz) <= 1.0)
                return out.noise_W[i];
        return 0.0;
    };
    // 50 MHz IF receives the wanted bin at 150 MHz at full gain and the image bin at 50 MHz
    // scaled by IRR. 150 MHz IF is only the image bin's sum product; 250 MHz is the wanted sum.
    CHECK(binValue(50e6) == Approx(G * D * (1.0 + scale)).margin(1e-26));
    CHECK(binValue(150e6) == Approx(G * D * scale).margin(1e-26));
    CHECK(binValue(250e6) == Approx(G * D).margin(1e-26));
}

TEST_CASE("Mixer spur and leakage settings round-trip and default off", "[mixer][domain][spur]") {
    NodeGraphEngine graph;
    MixerEngine first(0, graph);
    first.setLoFreq_Hz(2.2e9);
    first.setConversionGain_dB(-4.5);
    first.setNF_dB(7.0);
    first.setSpurMode(true);
    first.setSpurOrderLimit(9);
    first.setImageRejection_dB(18.5);
    first.setSideband(1);
    first.setLoIfIsolation_dB(33.0);
    first.setRfIfIsolation_dB(44.0);
    const nlohmann::json saved = first.serialize();

    MixerEngine second(1, graph);
    second.deserialize(saved);
    CHECK(second.serialize() == saved);
    CHECK(second.spurMode());
    CHECK(second.spurOrderLimit() == 9);
    CHECK(second.imageRejection_dB() == Approx(18.5));
    CHECK(second.sideband() == 1);
    CHECK(second.loIfIsolation_dB() == Approx(33.0));
    CHECK(second.rfIfIsolation_dB() == Approx(44.0));

    // An older project without the new keys keeps the legacy behaviour.
    MixerEngine legacy(2, graph);
    legacy.deserialize(nlohmann::json{{"lo_freq_Hz", 1e9}, {"conv_gain_dB", -6.0}, {"nf_dB", 1.0}});
    CHECK_FALSE(legacy.spurMode());
    CHECK(legacy.spurOrderLimit() == 3);
    CHECK(legacy.imageRejection_dB() == 0.0);
    CHECK(legacy.sideband() == 0);
    CHECK(legacy.loIfIsolation_dB() == 200.0);
    CHECK(legacy.rfIfIsolation_dB() == 200.0);
}

TEST_CASE("Mixer LO phase-noise profile round-trips and rejects invalid profiles",
          "[mixer][domain][phase_noise]") {
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);
    CHECK_FALSE(mixer.hasPhaseNoiseProfile());
    CHECK(mixer.serialize().at("phase_noise_mask").empty());
    CHECK(mixer.phaseNoiseLow_Hz() == 1e3);
    CHECK(mixer.phaseNoiseHigh_Hz() == 1e6);

    phase_noise::Mask mask;
    mask.points = {{1e3, -100.0}, {1e6, -140.0}};
    REQUIRE(mixer.setPhaseNoiseProfile(mask, 1e3, 1e6));
    CHECK(mixer.hasPhaseNoiseProfile());
    REQUIRE(mixer.phaseNoiseMask().points.size() == 2);

    phase_noise::Mask duplicate;
    duplicate.points = {{1e3, -100.0}, {1e3, -120.0}};
    CHECK_FALSE(mixer.setPhaseNoiseProfile(duplicate, 1e3, 1e6));
    CHECK_FALSE(mixer.setPhaseNoiseProfile(mask, 1e6, 1e3));
    CHECK(mixer.phaseNoiseMask().points.size() == 2);

    const nlohmann::json saved = mixer.serialize();
    MixerEngine restored(1, graph);
    restored.deserialize(saved);
    CHECK(restored.serialize() == saved);
    CHECK(restored.hasPhaseNoiseProfile());
    REQUIRE(restored.phaseNoiseMask().points.size() == 2);
    CHECK(restored.phaseNoiseMask().points[1].offset_Hz == 1e6);
    CHECK(restored.phaseNoiseMask().points[1].level_dBcPerHz == -140.0);

    // Legacy projects without the keys keep an ideal LO.
    MixerEngine legacy(2, graph);
    legacy.deserialize(nlohmann::json{{"lo_freq_Hz", 1e9}, {"conv_gain_dB", -6.0}, {"nf_dB", 1.0}});
    CHECK_FALSE(legacy.hasPhaseNoiseProfile());

    // Invalid profile data throws before touching the engine.
    MixerEngine guarded(3, graph);
    guarded.setLoFreq_Hz(1.5e9);
    REQUIRE(guarded.setPhaseNoiseProfile(mask, 1e3, 1e6));
    CHECK_THROWS_AS(
        guarded.deserialize(nlohmann::json{
            {"lo_freq_Hz", 2e9},
            {"phase_noise_mask",
             nlohmann::json::array({{{"offset_Hz", 0.0}, {"level_dBcPerHz", -100.0}}})}}),
        std::invalid_argument);
    CHECK(guarded.loFreq_Hz() == 1.5e9);
    CHECK(guarded.hasPhaseNoiseProfile());

    REQUIRE(mixer.setPhaseNoiseProfile(phase_noise::Mask{}, 1e3, 1e6));
    CHECK_FALSE(mixer.hasPhaseNoiseProfile());

    // The profile is analytic: it does not change the live Spectrum output.
    MixerEngine ideal(4, graph);
    MixerEngine with_profile(5, graph);
    for (MixerEngine *engine : {&ideal, &with_profile}) {
        engine->setLoFreq_Hz(2e9);
        engine->setConversionGain_dB(-6.0);
    }
    REQUIRE(with_profile.setPhaseNoiseProfile(mask, 1e3, 1e6));
    const Spectrum ideal_out = mixerOutputForTone(ideal, 2.5e9, -10.0);
    const Spectrum profile_out = mixerOutputForTone(with_profile, 2.5e9, -10.0);
    CHECK(profile_out.tones.size() == ideal_out.tones.size());
    REQUIRE(profile_out.noise_total_W.size() == ideal_out.noise_total_W.size());
    for (std::size_t i = 0; i < ideal_out.noise_total_W.size(); ++i)
        CHECK(profile_out.noise_total_W[i] == Approx(ideal_out.noise_total_W[i]));
}

TEST_CASE("Mixer output stays within the per-update tone cap across a spur-mode chain",
          "[mixer][domain][spur]") {
    NodeGraphEngine graph;
    MixerEngine first(0, graph);
    MixerEngine second(1, graph);
    MixerEngine third(2, graph);
    for (MixerEngine *mixer : {&first, &second, &third}) {
        mixer->setLoFreq_Hz(2e9);
        mixer->setConversionGain_dB(0.0);
        mixer->setSpurMode(true);
        mixer->setSpurOrderLimit(MixerEngine::kMaxSpurOrderLimit);
    }

    Spectrum source;
    source.frequencies = {100e6, 1e9, 2e9};
    source.noise_total_W.assign(source.frequencies.size(), 0.0);
    source.tones = {{1.2e9, 0.0, 0.0}};
    source.bumpGeneration();
    first.node().inputs[0] = &source;
    first.update(0.0);
    const Spectrum stage1 = first.node().outputs[0];
    REQUIRE(stage1.tones.size() == 210);

    second.node().inputs[0] = &stage1;
    second.update(0.0);
    const Spectrum stage2 = second.node().outputs[0];
    REQUIRE(stage2.tones.size() == MixerEngine::kMaxOutputTones);

    third.node().inputs[0] = &stage2;
    third.update(0.0);
    CHECK(third.node().outputs[0].tones.size() == MixerEngine::kMaxOutputTones);
    // A second update keeps the same bound and recomputes cleanly.
    third.update(0.0);
    CHECK(third.node().outputs[0].tones.size() == MixerEngine::kMaxOutputTones);
    CHECK(second.node().outputs[0].tones.size() == MixerEngine::kMaxOutputTones);
}

TEST_CASE("Mixer LO-to-IF leakage is referenced to the image-rejected converted tone",
          "[mixer][domain][spur]") {
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);
    mixer.setLoFreq_Hz(2e9);
    mixer.setConversionGain_dB(-6.0);
    mixer.setImageRejection_dB(20.0);
    mixer.setSideband(0); // low side: 1.5 GHz is on the image side
    mixer.setLoIfIsolation_dB(30.0);
    mixer.setRfIfIsolation_dB(40.0);

    const Spectrum out = mixerOutputForTone(mixer, 1.5e9, -10.0, 10.0);
    REQUIRE(out.tones.size() == 4);
    const Spectrum::Tone *lower = findTone(out, 500e6);
    REQUIRE(lower != nullptr);
    CHECK(lower->power_dBm == Approx(-36.0).margin(1e-9)); // -10 - 6 - 20 dB IRR
    const Spectrum::Tone *upper = findTone(out, 3.5e9);
    REQUIRE(upper != nullptr);
    CHECK(upper->power_dBm == Approx(-36.0).margin(1e-9));

    const Spectrum::Tone *rf_leak = findTone(out, 1.5e9);
    REQUIRE(rf_leak != nullptr);
    CHECK(rf_leak->is_distortion);
    CHECK(rf_leak->power_dBm == Approx(-50.0).margin(1e-9)); // below the input tone

    const Spectrum::Tone *lo_leak = findTone(out, 2e9);
    REQUIRE(lo_leak != nullptr);
    CHECK(lo_leak->is_distortion);
    // 30 dB below the strongest emitted converted tone (-36 dBm), not the unattenuated -16 dBm.
    CHECK(lo_leak->power_dBm == Approx(-66.0).margin(1e-9));
}
