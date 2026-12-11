#include "amplifier_engine.h"
#include "common.h"
#include "ideal_filter_engine.h"
#include "mixer_engine.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "spectrum.h"
#include "spectrum_analyzer_engine.h"
#include "splitter_engine.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;

TEST_CASE("dB to linear conversion", "[common]") {
    REQUIRE(dbToLinear(0.0) == Approx(1.0));
    REQUIRE(dbToLinear(10.0) == Approx(10.0));
    REQUIRE(dbToLinear(-10.0) == Approx(0.1));
    REQUIRE(dbToLinear(20.0) == Approx(100.0));
}

TEST_CASE("Noise temperature calculation", "[common]") {
    REQUIRE(calculateNoiseTemp(0.0) == Approx(0.0));
    REQUIRE(calculateNoiseTemp(3.0) == Approx(290.0).epsilon(0.01));
}

TEST_CASE("Added noise density", "[common]") {
    double added = addedNoiseDensity_W_per_Hz(0.0, 1.0);
    REQUIRE(added == Approx(0.0));

    double added2 = addedNoiseDensity_W_per_Hz(10.0, dbToLinear(10.0));
    double expected2 = k * calculateNoiseTemp(10.0) * dbToLinear(10.0);
    REQUIRE(added2 == Approx(expected2).epsilon(0.001));
}

TEST_CASE("Added noise per bin (deprecated helper)", "[common]") {
    double density = addedNoiseDensity_W_per_Hz(10.0, dbToLinear(10.0));
    double per_bin = addedNoisePerBin_W(10.0, dbToLinear(10.0), 1e6);
    REQUIRE(per_bin == Approx(density * 1e6).epsilon(0.001));
}

TEST_CASE("Spectrum computeTotalNoise", "[common]") {
    Spectrum spec;
    const int N = 5;
    spec.frequencies.resize(N);
    for (int i = 0; i < N; ++i) {
        spec.frequencies[i] = i * 1e6;
    }
    // Values are now W/Hz (density)
    spec.noise_W = {1e-18, 2e-18, 3e-18, 4e-18, 5e-18};
    spec.noise_added_W = {0.5e-18, 0.6e-18, 0.7e-18, 0.8e-18, 0.9e-18};
    spec.computeTotalNoise();
    REQUIRE(spec.noise_total_W.size() == N);
    for (int i = 0; i < N; ++i) {
        REQUIRE(spec.noise_total_W[i] ==
                Approx(spec.noise_W[i] + spec.noise_added_W[i]).epsilon(1e-30));
    }
}

TEST_CASE("Generator outputs flat thermal noise density", "[generator]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.update(0.0);

    const auto &out = gen.node().outputs[0];
    REQUIRE(!out.noise_total_W.empty());
    for (double density : out.noise_total_W) {
        REQUIRE(density == Approx(k * T).epsilon(1e-30));
    }
}

TEST_CASE("Generator with no tones produces empty tone list", "[generator]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.update(0.0);
    REQUIRE(gen.node().outputs[0].tones.empty());
    REQUIRE(gen.toneCount() == 0);
}

TEST_CASE("Generator with multiple tones outputs all tones", "[generator]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.addTone(200e6, -10.0);
    gen.addTone(50e6, 0.0);
    gen.update(0.0);

    REQUIRE(gen.toneCount() == 3);
    const auto &tones = gen.node().outputs[0].tones;
    REQUIRE(tones.size() == 3);
    REQUIRE(tones[0].freq_Hz == 100e6);
    REQUIRE(tones[0].power_dBm == -20.0);
    REQUIRE(tones[1].freq_Hz == 200e6);
    REQUIRE(tones[1].power_dBm == -10.0);
    REQUIRE(tones[2].freq_Hz == 50e6);
    REQUIRE(tones[2].power_dBm == 0.0);
}

TEST_CASE("Generator removeTone works correctly", "[generator]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.addTone(200e6, -10.0);
    gen.removeTone(0);
    gen.update(0.0);

    REQUIRE(gen.toneCount() == 1);
    REQUIRE(gen.node().outputs[0].tones.size() == 1);
    REQUIRE(gen.node().outputs[0].tones[0].freq_Hz == 200e6);
}

TEST_CASE("Generator updateTone modifies existing tone", "[generator]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.updateTone(0, 150e6, -5.0);
    gen.update(0.0);

    REQUIRE(gen.toneCount() == 1);
    REQUIRE(gen.node().outputs[0].tones[0].freq_Hz == 150e6);
    REQUIRE(gen.node().outputs[0].tones[0].power_dBm == -5.0);
}

TEST_CASE("Generator addTone with phase", "[generator][phase]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0, 45.0);
    gen.update(0.0);

    REQUIRE(gen.toneCount() == 1);
    REQUIRE(gen.node().outputs[0].tones[0].freq_Hz == 100e6);
    REQUIRE(gen.node().outputs[0].tones[0].power_dBm == -20.0);
    REQUIRE(gen.node().outputs[0].tones[0].phase_deg == 45.0);
}

TEST_CASE("Generator updateTone phase", "[generator][phase]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.updateTone(0, 100e6, -20.0, 90.0);
    gen.update(0.0);

    REQUIRE(gen.node().outputs[0].tones[0].phase_deg == 90.0);
}

TEST_CASE("Generator phase_deg is zeroed per bin", "[generator][phase]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.update(0.0);

    const auto &out = gen.node().outputs[0];
    REQUIRE(out.phase_deg.size() == out.frequencies.size());
    for (double p : out.phase_deg) {
        REQUIRE(p == 0.0);
    }
}

TEST_CASE("Amplifier propagates tone phase", "[amplifier][phase]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0, 45.0);
    gen.update(0.0);

    AmplifierEngine amp(0, graph);
    amp.setGain_dB(10.0);
    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].phase_deg == 45.0);
}

TEST_CASE("Noise floor remains k*T regardless of tone count", "[generator]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    // No tones - just noise
    gen.update(0.0);
    for (double density : gen.node().outputs[0].noise_total_W) {
        REQUIRE(density == Catch::Approx(k * T).epsilon(1e-30));
    }

    // Add multiple tones - noise should still be k*T
    gen.addTone(100e6, -20.0);
    gen.addTone(200e6, -10.0);
    gen.addTone(300e6, 0.0);
    gen.update(0.0);
    for (double density : gen.node().outputs[0].noise_total_W) {
        REQUIRE(density == Catch::Approx(k * T).epsilon(1e-30));
    }
}

TEST_CASE("Splitter produces two outputs with -3dB tones", "[splitter]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.update(0.0);

    SplitterEngine split(0, graph);
    split.node().inputs[0] = &gen.node().outputs[0];
    split.update(0.0);

    REQUIRE(split.node().outputs.size() == 2);
    for (size_t out_idx = 0; out_idx < 2; ++out_idx) {
        const auto &out = split.node().outputs[out_idx];
        REQUIRE(out.tones.size() == 1);
        REQUIRE(out.tones[0].freq_Hz == 100e6);
        REQUIRE(out.tones[0].power_dBm == Approx(-20.0 - 3.0103).epsilon(0.001));
    }
}

TEST_CASE("Splitter preserves phase on both outputs", "[splitter]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0, 45.0);
    gen.update(0.0);

    SplitterEngine split(0, graph);
    split.node().inputs[0] = &gen.node().outputs[0];
    split.update(0.0);

    for (size_t out_idx = 0; out_idx < 2; ++out_idx) {
        const auto &out = split.node().outputs[out_idx];
        REQUIRE(out.tones[0].phase_deg == 45.0);
    }
}

TEST_CASE("Splitter adds passive thermal noise: kT in gives kT out per output", "[splitter]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.update(0.0);

    SplitterEngine split(0, graph);
    split.node().inputs[0] = &gen.node().outputs[0];
    split.update(0.0);

    // Each output passes gain*kT and adds kT(1-gain), the attenuator model at gain 0.5.
    // The noise figure readout is checked through the network analyzer.
    for (size_t out_idx = 0; out_idx < 2; ++out_idx) {
        const auto &out = split.node().outputs[out_idx];
        REQUIRE(!out.noise_total_W.empty());
        for (double density : out.noise_total_W)
            REQUIRE(density / (k * T) == Approx(1.0).epsilon(1e-10));
    }
}

TEST_CASE("Mixer produces sum and difference tones", "[mixer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.update(0.0);

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(80e6);
    mix.setConversionGain_dB(-6.0);
    mix.node().inputs[0] = &gen.node().outputs[0];
    mix.update(0.0);

    const auto &out = mix.node().outputs[0];
    REQUIRE(out.tones.size() == 2);
    // Lower sideband: |100 - 80| = 20 MHz
    REQUIRE(out.tones[0].freq_Hz == 20e6);
    REQUIRE(out.tones[0].power_dBm == Approx(-20.0 - 6.0).epsilon(0.001));
    // Upper sideband: 100 + 80 = 180 MHz
    REQUIRE(out.tones[1].freq_Hz == 180e6);
    REQUIRE(out.tones[1].power_dBm == Approx(-20.0 - 6.0).epsilon(0.001));
}

TEST_CASE("Mixer preserves phase on sidebands", "[mixer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0, 45.0);
    gen.update(0.0);

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(80e6);
    mix.node().inputs[0] = &gen.node().outputs[0];
    mix.update(0.0);

    const auto &out = mix.node().outputs[0];
    REQUIRE(out.tones.size() == 2);
    REQUIRE(out.tones[0].phase_deg == 45.0);
    REQUIRE(out.tones[1].phase_deg == 45.0);
}

// Analyzer power (dBm) at f_Hz, as the analyzer reads a real-domain spectrum: conjugate-symmetric
// expansion halves each real tone onto +f and -f, then coherentToneWatts groups copies at one
// frequency. Groups within window_Hz of f_Hz are summed in power.
static double analyzerDbmAt(const Spectrum &spec, double f_Hz, double window_Hz) {
    const auto tones = spec.is_complex_baseband ? spec.tones : conjugateSymmetricExpand(spec.tones);
    double watts = 0.0;
    for (const auto &[freq, w] : coherentToneWatts(tones))
        if (std::abs(freq - f_Hz) <= window_Hz)
            watts += w;
    return 10.0 * std::log10(watts / 1e-3);
}

// Real-domain grid from 0 to (bins - 1) * step_Hz with zero noise, for analyzer renderSpectrum.
static Spectrum zeroNoiseGrid(double step_Hz, int bins) {
    Spectrum s;
    for (int i = 0; i < bins; ++i)
        s.frequencies.push_back(i * step_Hz);
    s.noise_W.assign(s.frequencies.size(), 0.0);
    s.noise_added_W.assign(s.frequencies.size(), 0.0);
    s.noise_total_W.assign(s.frequencies.size(), 0.0);
    return s;
}

// Two in-phase real tones at 50 and 150 MHz with LO 100 MHz: the lower sidebands coincide at 50 MHz
// (each -26 dBm). The analyzer expands each to +-f at half power, then sums the two +50 MHz copies
// coherently: -26 + 10*log10(2) = -22.99 dBm.
TEST_CASE("Mixer coincident in-phase sidebands read coherently in the analyzer",
          "[mixer][issue305]") {
    NodeGraphEngine graph;
    Spectrum input = zeroNoiseGrid(1e6, 201);
    input.tones.push_back({50e6, -20.0, 0.0});
    input.tones.push_back({150e6, -20.0, 0.0});

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(100e6);
    mix.node().inputs[0] = &input;
    mix.update(0.0);

    const SpectrumAnalyzerEngine analyzer;
    const auto trace = analyzer.renderSpectrum(mix.node().outputs[0]);
    REQUIRE(trace[50] == Approx(-26.0 + 10.0 * std::log10(2.0)).margin(0.05));
}

TEST_CASE("Mixer at LO 0 reads one tone's images coherently in the analyzer", "[mixer][issue305]") {
    NodeGraphEngine graph;
    Spectrum input = zeroNoiseGrid(1e6, 201);
    input.tones.push_back({50e6, -20.0, 0.0});

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(0.0);
    mix.node().inputs[0] = &input;
    mix.update(0.0);

    const SpectrumAnalyzerEngine analyzer;
    const auto trace = analyzer.renderSpectrum(mix.node().outputs[0]);
    REQUIRE(trace[50] == Approx(-26.0 + 10.0 * std::log10(2.0)).margin(0.05));
}

TEST_CASE("Mixer sidebands split by rounding read coherently in the analyzer",
          "[mixer][issue305]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    // Both lower sidebands are 740032354.775 Hz in exact decimal, but the two subtractions round
    // differently: the keys differ by 1.19e-7 Hz, so exact-frequency grouping would sum in power.
    gen.addTone(259967645.225, -20.0, 0.0);
    gen.addTone(1740032354.775, -20.0, 0.0);
    gen.update(0.0);

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(1e9);
    mix.node().inputs[0] = &gen.node().outputs[0];
    mix.update(0.0);

    const double dBm_740 = analyzerDbmAt(mix.node().outputs[0], 740032354.775, 1.0);
    REQUIRE(dBm_740 == Approx(-26.0 + 10.0 * std::log10(2.0)).margin(0.05));
}

TEST_CASE("Mixer rounding split straddling a grid midpoint reads coherently", "[mixer][issue305]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    // Tones 2^-22 Hz apart at 1.74 GHz: the lower sidebands differ by the same 2^-22 Hz.
    const double tone_a = 1740000000.000244140625;
    gen.addTone(tone_a, -20.0, 0.0);
    gen.addTone(tone_a + std::ldexp(1.0, -22), -20.0, 0.0);
    gen.update(0.0);

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(1e9);
    mix.node().inputs[0] = &gen.node().outputs[0];
    mix.update(0.0);

    const double dBm_740 = analyzerDbmAt(mix.node().outputs[0], 740000000.0, 0.5);
    REQUIRE(dBm_740 == Approx(-26.0 + 10.0 * std::log10(2.0)).margin(0.05));
}

TEST_CASE("Mixer near-DC rounding split reads coherently in the analyzer", "[mixer][issue305]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    // LO 2^30 - 0.1 Hz, tones LO -+ 0.3 Hz: both lower sidebands are 0.3 Hz, but each tone is
    // rounded at the LO's ulp (2^-22 Hz), so the two sidebands differ by a few 1e-7 Hz.
    const double lo = 1073741823.9;
    gen.addTone(lo - 0.3, -20.0, 0.0);
    gen.addTone(lo + 0.3, -20.0, 0.0);
    gen.update(0.0);

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(lo);
    mix.node().inputs[0] = &gen.node().outputs[0];
    mix.update(0.0);

    const double dBm_03 = analyzerDbmAt(mix.node().outputs[0], 0.3, 0.5);
    REQUIRE(dBm_03 == Approx(-26.0 + 10.0 * std::log10(2.0)).margin(0.05));
}

TEST_CASE("Mixer sidebands that cancel exactly read as zero in the analyzer", "[mixer][issue305]") {
    NodeGraphEngine graph;
    Spectrum input = zeroNoiseGrid(1e6, 201);
    input.tones.push_back({50e6, -20.0, 0.0});
    input.tones.push_back({150e6, -20.0, 180.0});

    // Both lower sidebands land at 50 MHz with opposite phase: the analyzer's coherent sum is zero.
    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(100e6);
    mix.node().inputs[0] = &input;
    mix.update(0.0);

    const SpectrumAnalyzerEngine analyzer;
    const auto trace = analyzer.renderSpectrum(mix.node().outputs[0]);
    REQUIRE(trace[50] < -100.0);
}

TEST_CASE("Analyzer groups copies within a few ulps of the largest tone frequency",
          "[mixer][issue305]") {
    // Copies one ulp apart at 1 GHz are one tone; copies 1 mHz apart are two.
    const double one_ulp = std::nextafter(1e9, 2e9);
    const std::vector<Spectrum::Tone> near = {{1e9, -20.0, 0.0}, {one_ulp, -20.0, 0.0}};
    REQUIRE(coherentToneWatts(near).size() == 1);
    const std::vector<Spectrum::Tone> far = {{1e9, -20.0, 0.0}, {1e9 + 1e-3, -20.0, 0.0}};
    REQUIRE(coherentToneWatts(far).size() == 2);
}

TEST_CASE("Mixer translates noise into both LO sidebands", "[mixer][domain]") {
    NodeGraphEngine graph;
    Spectrum input;
    for (int i = 0; i <= 40; ++i)
        input.frequencies.push_back(i * 10e6);
    input.noise_total_W.assign(input.frequencies.size(), 0.0);
    input.noise_total_W[10] = 1e-12;

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(100e6);
    mix.setConversionGain_dB(-6.0);
    mix.node().inputs[0] = &input;
    mix.update(0.0);

    const auto &out = mix.node().outputs[0];
    const double translated_density = 1e-12 * dbToLinear(-6.0);
    REQUIRE(out.noise_total_W[0] == Approx(translated_density));
    REQUIRE(out.noise_total_W[20] == Approx(translated_density));
    REQUIRE(out.noise_total_W[10] == 0.0);
}

// Flat input noise S over 0-500 MHz, LO 100 MHz, G = -6 dB. An output bin is reached by both of its
// images (LO - f and LO + f), so the double-sideband convention gives 2*G*S. The 50 MHz bin takes
// images at 50 and 150 MHz; the 300 MHz bin takes images at 200 and 400 MHz.
TEST_CASE("Mixer noise on flat input is double-sideband", "[mixer][domain][issue282]") {
    NodeGraphEngine graph;
    const double S = 1e-20;
    Spectrum input;
    for (int i = 0; i <= 500; ++i)
        input.frequencies.push_back(i * 1e6);
    input.noise_total_W.assign(input.frequencies.size(), S);

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(100e6);
    mix.setConversionGain_dB(-6.0);
    mix.node().inputs[0] = &input;
    mix.update(0.0);

    const auto &out = mix.node().outputs[0];
    const double dsb_ratio = 2.0 * dbToLinear(-6.0);
    REQUIRE(out.noise_total_W[50] / S == Approx(dsb_ratio));
    REQUIRE(out.noise_total_W[300] / S == Approx(dsb_ratio));
}

// Tone at 150 MHz (-20 dBm) in flat thermal noise kT, LO 100 MHz, G = -6 dB, read in a 1 MHz bin at
// the 50 MHz sideband. The tone term is +G. The noise term is +G + 3.01 dB, because the bin takes
// noise from both images. Output SNR is therefore input SNR - 3.01 dB.
TEST_CASE("Mixer output SNR follows the double-sideband noise convention",
          "[mixer][domain][issue282]") {
    NodeGraphEngine graph;
    const double bw_Hz = 1e6;
    Spectrum input;
    for (int i = 0; i <= 500; ++i)
        input.frequencies.push_back(i * 1e6);
    input.noise_total_W.assign(input.frequencies.size(), k * T);
    input.tones.push_back({150e6, -20.0, 0.0});

    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(100e6);
    mix.setConversionGain_dB(-6.0);
    mix.node().inputs[0] = &input;
    mix.update(0.0);

    const auto &out = mix.node().outputs[0];
    const Spectrum::Tone *sideband = nullptr;
    for (const auto &tone : out.tones)
        if (tone.freq_Hz == 50e6)
            sideband = &tone;
    REQUIRE(sideband != nullptr);

    const auto dBm = [](double watts) { return 10.0 * std::log10(watts / 1e-3); };
    const double snr_in_dB = -20.0 - dBm(k * T * bw_Hz);
    const double snr_out_dB = sideband->power_dBm - dBm(out.noise_total_W[50] * bw_Hz);
    REQUIRE(sideband->power_dBm == Approx(-20.0 - 6.0));
    REQUIRE(snr_out_dB - snr_in_dB == Approx(-10.0 * std::log10(2.0)).margin(1e-6));
}

namespace {

// Flat IF probe on a 0-500 MHz grid at 1 MHz with LO 100 MHz and G = -6 dB. The IF bin at 50 MHz
// is fed by the image at 50 MHz (LO - IF) and the signal at 150 MHz (LO + IF). Returns that bin's
// output noise density over G*k*T, the noise factor it reads against the 290 K reference.
Spectrum ifNoiseInput(double image_W_Hz, double signal_W_Hz) {
    Spectrum input;
    for (int i = 0; i <= 500; ++i)
        input.frequencies.push_back(i * 1e6);
    input.noise_total_W.assign(input.frequencies.size(), 0.0);
    input.noise_total_W[50] = image_W_Hz;
    input.noise_total_W[150] = signal_W_Hz;
    return input;
}

double ifNoiseFactor(const Spectrum &input, double nf_dB) {
    NodeGraphEngine graph;
    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(100e6);
    mix.setConversionGain_dB(-6.0);
    mix.setNF_dB(nf_dB);
    mix.node().inputs[0] = &input;
    mix.update(0.0);
    return mix.node().outputs[0].noise_total_W[50] / (dbToLinear(-6.0) * k * T);
}

} // namespace

// Configured NF sets the added noise G*k*T*(F-1). One thermal image alone reads G*k*T*F: kT at
// NF 0 dB, and F*kT (6 dB above kT) at NF 6 dB.
TEST_CASE("Mixer IF noise with one thermal image at NF 0 dB reads kT", "[mixer][if-noise]") {
    REQUIRE(ifNoiseFactor(ifNoiseInput(k * T, 0.0), 0.0) == Approx(1.0).epsilon(1e-9));
}

// Two equal thermal images add their densities: G*k*T*(2 + F - 1). At NF 0 dB that is 2kT (3.01
// dB).
TEST_CASE("Mixer IF noise with two thermal images at NF 0 dB reads 2kT", "[mixer][if-noise]") {
    REQUIRE(ifNoiseFactor(ifNoiseInput(k * T, k * T), 0.0) == Approx(2.0).epsilon(1e-9));
}

TEST_CASE("Mixer IF noise with one thermal image at NF 6 dB reads F*kT", "[mixer][if-noise]") {
    REQUIRE(ifNoiseFactor(ifNoiseInput(k * T, 0.0), 6.0) == Approx(dbToLinear(6.0)).epsilon(1e-9));
}

// Two equal thermal images at NF 6 dB read F + 1 times kT: 3.98 + 1 = 4.98, about 6.97 dB.
TEST_CASE("Mixer IF noise with two thermal images at NF 6 dB reads (F+1)kT", "[mixer][if-noise]") {
    REQUIRE(ifNoiseFactor(ifNoiseInput(k * T, k * T), 6.0) ==
            Approx(dbToLinear(6.0) + 1.0).epsilon(1e-9));
}

// Unequal images at nonzero source temperatures with per-path gains applied before the mixer:
// image path 100 K at -3 dB, signal path 2900 K at -10 dB. Each density is the source's k*Ts times
// its path gain. The IF bin then reads (0.5*100 + 0.1*2900)/T + (F - 1) with F at NF 6 dB.
TEST_CASE("Mixer IF noise with unequal images at nonzero temperatures and path gains",
          "[mixer][if-noise]") {
    const double image_W = k * 100.0 * dbToLinear(-3.0);
    const double signal_W = k * 2900.0 * dbToLinear(-10.0);
    const double expected =
        (100.0 * dbToLinear(-3.0) + 2900.0 * dbToLinear(-10.0)) / T + dbToLinear(6.0) - 1.0;
    REQUIRE(ifNoiseFactor(ifNoiseInput(image_W, signal_W), 6.0) == Approx(expected).epsilon(1e-9));
}

TEST_CASE("Mixer IF noise follows a preceding image-rejecting filter", "[mixer][if-noise]") {
    Spectrum input = ifNoiseInput(k * 580.0, k * 290.0);
    NodeGraphEngine graph;
    IdealFilterEngine filter(1, graph);
    filter.setFilterType(FilterType::BPF);
    filter.setCutoffs_Hz(140e6, 160e6);
    filter.node().inputs[0] = &input;
    filter.update(0.0);
    // The wanted 150 MHz thermal noise passes; the 50 MHz image does not.
    CHECK(ifNoiseFactor(filter.node().outputs[0], 6.0) == Approx(3.9810717055).epsilon(1e-9));
}

// Two equal images from a 100 K source at NF 0 dB carry no added noise: 2 * 100/290 of kT.
TEST_CASE("Mixer IF noise with two cold images at NF 0 dB scales with source temperature",
          "[mixer][if-noise]") {
    REQUIRE(ifNoiseFactor(ifNoiseInput(k * 100.0, k * 100.0), 0.0) ==
            Approx(200.0 / T).epsilon(1e-9));
}

// Controlled IF tone: a 150 MHz RF tone at -20 dBm converts to the 50 MHz IF at G = -6 dB.
TEST_CASE("Mixer IF tone reads the configured conversion gain", "[mixer][if-noise]") {
    Spectrum input;
    for (int i = 0; i <= 500; ++i)
        input.frequencies.push_back(i * 1e6);
    input.noise_total_W.assign(input.frequencies.size(), 0.0);
    input.tones.push_back({150e6, -20.0, 0.0});

    NodeGraphEngine graph;
    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(100e6);
    mix.setConversionGain_dB(-6.0);
    mix.node().inputs[0] = &input;
    mix.update(0.0);

    const Spectrum::Tone *if_tone = nullptr;
    for (const auto &tone : mix.node().outputs[0].tones)
        if (tone.freq_Hz == 50e6)
            if_tone = &tone;
    REQUIRE(if_tone != nullptr);
    REQUIRE(if_tone->power_dBm == Approx(-20.0 - 6.0).margin(1e-9));
}

namespace {

// Y factor of the IF bin: hot-state output over cold-state output, same mixer and NF.
double ifYFactor(const Spectrum &cold, const Spectrum &hot, double nf_dB) {
    return ifNoiseFactor(hot, nf_dB) / ifNoiseFactor(cold, nf_dB);
}

} // namespace

// Cold state: both images at 290 K. Hot state: the 50 MHz image heated to 2900 K (temperature
// ratio r = 10, linear ENR = 9), the 150 MHz image still at 290 K. Hot/cold is (r + F)/(F + 1).
TEST_CASE("Mixer IF Y factor with one heated image at NF 0 dB", "[mixer][if-noise][y-factor]") {
    const double r = 2900.0 / T;
    const double F = dbToLinear(0.0);
    const double Y = ifYFactor(ifNoiseInput(k * T, k * T), ifNoiseInput(k * 2900.0, k * T), 0.0);
    REQUIRE(Y == Approx((r + F) / (F + 1.0)).epsilon(1e-9));
}

TEST_CASE("Mixer IF Y factor with one heated image at NF 6 dB", "[mixer][if-noise][y-factor]") {
    const double r = 2900.0 / T;
    const double F = dbToLinear(6.0);
    const double Y = ifYFactor(ifNoiseInput(k * T, k * T), ifNoiseInput(k * 2900.0, k * T), 6.0);
    REQUIRE(Y == Approx((r + F) / (F + 1.0)).epsilon(1e-9));
}

// Both images heated to 2900 K in the hot state: hot output is (2r + F - 1) against (F + 1) cold.
TEST_CASE("Mixer IF Y factor with two heated images at NF 0 dB", "[mixer][if-noise][y-factor]") {
    const double r = 2900.0 / T;
    const double F = dbToLinear(0.0);
    const double Y =
        ifYFactor(ifNoiseInput(k * T, k * T), ifNoiseInput(k * 2900.0, k * 2900.0), 0.0);
    REQUIRE(Y == Approx((2.0 * r + F - 1.0) / (F + 1.0)).epsilon(1e-9));
    CHECK(9.0 / (Y - 1.0) == Approx(1.0).epsilon(1e-9));
}

TEST_CASE("Mixer IF Y factor with two heated images at NF 6 dB", "[mixer][if-noise][y-factor]") {
    const double r = 2900.0 / T;
    const double F = dbToLinear(6.0);
    const double Y =
        ifYFactor(ifNoiseInput(k * T, k * T), ifNoiseInput(k * 2900.0, k * 2900.0), 6.0);
    REQUIRE(Y == Approx((2.0 * r + F - 1.0) / (F + 1.0)).epsilon(1e-9));
    CHECK(9.0 / (Y - 1.0) == Approx((F + 1.0) / 2.0).epsilon(1e-9));
}

TEST_CASE("Mixer IF Y factor with only one image gives configured NF",
          "[mixer][if-noise][y-factor]") {
    for (double nf : {0.0, 6.0}) {
        const double Y = ifYFactor(ifNoiseInput(k * T, 0.0), ifNoiseInput(k * 2900.0, 0.0), nf);
        CHECK(9.0 / (Y - 1.0) == Approx(std::pow(10.0, nf / 10.0)).epsilon(1e-9));
    }
}

TEST_CASE("Mixer preserves RF noise SNR through an IF filter", "[mixer][domain]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(1e9, -10.0);
    gen.update(0.0);

    IdealFilterEngine rf_filter(1, graph);
    rf_filter.setFilterType(FilterType::BPF);
    rf_filter.setCutoffs_Hz(950e6, 1050e6);
    rf_filter.node().inputs[0] = &gen.node().outputs[0];
    rf_filter.update(0.0);

    MixerEngine mix(2, graph);
    mix.setLoFreq_Hz(900e6);
    mix.setConversionGain_dB(0.0);
    mix.node().inputs[0] = &rf_filter.node().outputs[0];
    mix.update(0.0);

    IdealFilterEngine if_filter(3, graph);
    if_filter.setFilterType(FilterType::LPF);
    if_filter.setCutoff_Hz(150e6);
    if_filter.node().inputs[0] = &mix.node().outputs[0];
    if_filter.update(0.0);

    const auto &rf = rf_filter.node().outputs[0];
    const auto &if_out = if_filter.node().outputs[0];
    double rf_noise_W = 0.0;
    double if_noise_W = 0.0;
    for (size_t i = 0; i < rf.frequencies.size(); ++i) {
        if (rf.frequencies[i] >= 950e6 && rf.frequencies[i] <= 1050e6)
            rf_noise_W += rf.noise_total_W[i] * 10e6;
    }
    for (size_t i = 0; i < if_out.frequencies.size(); ++i) {
        if (if_out.frequencies[i] >= 50e6 && if_out.frequencies[i] <= 150e6)
            if_noise_W += if_out.noise_total_W[i] * 10e6;
    }

    const double rf_snr_dB = -10.0 - (10.0 * std::log10(rf_noise_W) + 30.0);
    const double if_snr_dB = -10.0 - (10.0 * std::log10(if_noise_W) + 30.0);
    REQUIRE(10.0 * std::log10(if_noise_W / (k * T * 100e6)) == Approx(0.0).margin(0.5));
    REQUIRE(if_snr_dB == Approx(rf_snr_dB).margin(0.5));
}

TEST_CASE("Mixer with no input produces no tones", "[mixer]") {
    NodeGraphEngine graph;
    MixerEngine mix(0, graph);
    mix.setLoFreq_Hz(1e9);
    mix.setConversionGain_dB(-6.0);
    mix.update(0.0);

    const auto &out = mix.node().outputs[0];
    REQUIRE(out.tones.empty());
}

TEST_CASE("Amplifier scales noise density correctly", "[amplifier]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.update(0.0);

    AmplifierEngine amp(0, graph);
    amp.setGain_dB(10.0);
    amp.setNF_dB(3.0);
    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(!out.noise_total_W.empty());

    double G = dbToLinear(10.0);
    double Te = calculateNoiseTemp(3.0);
    double expected_density = k * T * G + k * Te * G;

    for (double density : out.noise_total_W) {
        REQUIRE(density == Approx(expected_density).epsilon(1e-12));
    }
}

TEST_CASE("Spectrum analyzer noise floor tracks effective RBW", "[spectrum]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.update(0.0);

    const Spectrum &spec = gen.node().outputs[0];
    const std::vector<const Spectrum *> specs = {&spec};
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);

    const size_t mid = spec.frequencies.size() / 2;
    for (double rbw : {1e3, 1e6, 10e6, 50e6, 100e6}) {
        sa.setResBw(rbw);
        const double expected_dBm = 10.0 * std::log10(k * T * rbw) + 30.0;

        const auto trace = sa.renderSpectrum(spec);
        const auto combined = sa.renderCombinedSpectrum(specs);
        const double average_noise_dBm = sa.computeAverageNoiseLevel(specs);

        INFO("RBW: " << rbw);
        REQUIRE(trace.front() == Approx(expected_dBm).margin(0.02));
        REQUIRE(trace[mid] == Approx(expected_dBm).margin(0.02));
        REQUIRE(trace.back() == Approx(expected_dBm).margin(0.02));
        REQUIRE(combined.front() == Approx(expected_dBm).margin(0.02));
        REQUIRE(combined[mid] == Approx(expected_dBm).margin(0.02));
        REQUIRE(combined.back() == Approx(expected_dBm).margin(0.02));
        REQUIRE(average_noise_dBm == Approx(expected_dBm).margin(0.005));
    }
}

TEST_CASE("Spectrum analyzer RBW filtering preserves tone peak power", "[spectrum]") {
    Spectrum spec;
    spec.frequencies = {-10e6, 0.0, 10e6};
    spec.tones = {{0.0, -20.0, 0.0}};

    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setVideoBw(1e6);

    for (double rbw : {1e3, 100e6}) {
        sa.setResBw(rbw);
        const auto trace = sa.renderSpectrum(spec);
        REQUIRE(trace[1] == Approx(-20.0).margin(0.01));
    }
}

TEST_CASE("Spectrum analyzer combines same-frequency tone copies coherently", "[spectrum]") {
    Spectrum spec;
    spec.frequencies = {-10e6, 0.0, 10e6};
    spec.is_complex_baseband = true;

    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setVideoBw(1e6);

    for (double rbw : {1e3, 100e6}) {
        sa.setResBw(rbw);

        spec.tones.clear();
        spec.bumpGeneration();
        const double floor_dBm = sa.renderSpectrum(spec)[1];

        spec.tones = {{0.0, -20.0, 0.0}, {0.0, -20.0, 0.0}};
        spec.bumpGeneration();
        CHECK(sa.renderSpectrum(spec)[1] == Approx(-20.0 + 6.0205999132).margin(0.01));

        spec.tones = {{0.0, -20.0, 0.0}, {0.0, -20.0, 180.0}};
        spec.bumpGeneration();
        CHECK(sa.renderSpectrum(spec)[1] == Approx(floor_dBm).margin(0.01));
    }
}

TEST_CASE("Spectrum analyzer RBW changes reset held traces", "[spectrum][trace]") {
    Spectrum spec;
    for (size_t i = 0; i <= 100; ++i) {
        spec.frequencies.push_back((static_cast<double>(i) - 50.0) * 10e6);
    }
    spec.noise_total_W.assign(spec.frequencies.size(), k * T);
    const size_t mid = spec.frequencies.size() / 2;
    const auto expected_dBm = [](double rbw) { return 10.0 * std::log10(k * T * rbw) + 30.0; };

    const auto check_change = [&](TraceMode mode, double initial_rbw, double changed_rbw) {
        SpectrumAnalyzerEngine sa;
        sa.setNoiseJitterEnabled(false);
        sa.setVideoBw(1e6);
        sa.setVideoAvgCount(5);
        sa.setTraceMode(mode);
        sa.setResBw(initial_rbw);

        const auto first = sa.renderSpectrum(spec);
        REQUIRE(first[mid] == Approx(expected_dBm(initial_rbw)).margin(0.02));

        sa.setResBw(changed_rbw);
        const auto changed = sa.renderSpectrum(spec);
        REQUIRE(changed[mid] == Approx(expected_dBm(changed_rbw)).margin(0.02));
    };

    SECTION("Max Hold drops the old wider-band maximum") {
        check_change(TraceMode::MaxHold, 100e6, 20e6);
    }
    SECTION("Min Hold drops the old narrower-band minimum") {
        check_change(TraceMode::MinHold, 20e6, 100e6);
    }
    SECTION("Video Average starts with the new RBW") {
        check_change(TraceMode::VideoAverage, 100e6, 20e6);
    }
}

TEST_CASE("Spectrum analyzer VBW and average-count changes reset held traces",
          "[spectrum][trace]") {
    Spectrum spec;
    for (size_t i = 0; i <= 100; ++i) {
        spec.frequencies.push_back((static_cast<double>(i) - 50.0) * 10e6);
    }
    spec.noise_total_W.assign(spec.frequencies.size(), k * T);
    const decltype(spec.tones) tones = {{0.0, -20.0, 0.0}};

    // Frame 1 uses tone0 and frame 2 uses tone1. After the setting change, the held trace
    // must equal a fresh engine's trace at the new setting.
    const auto check_change = [&](TraceMode mode, double vbw0, double vbw1, int avg0, int avg1,
                                  bool tone0, bool tone1) {
        spec.tones = tone0 ? tones : decltype(spec.tones){};
        spec.generation = 1;
        SpectrumAnalyzerEngine sa;
        sa.setNoiseJitterEnabled(false);
        sa.setResBw(1e6);
        sa.setVideoBw(vbw0);
        sa.setVideoAvgCount(avg0);
        sa.setTraceMode(mode);
        sa.renderSpectrum(spec);

        sa.setVideoBw(vbw1);
        sa.setVideoAvgCount(avg1);
        spec.tones = tone1 ? tones : decltype(spec.tones){};
        spec.generation = 2;
        const auto held = sa.renderSpectrum(spec);

        SpectrumAnalyzerEngine fresh;
        fresh.setNoiseJitterEnabled(false);
        fresh.setResBw(1e6);
        fresh.setVideoBw(vbw1);
        fresh.setVideoAvgCount(avg1);
        fresh.setTraceMode(mode);
        spec.generation = 3;
        const auto expected = fresh.renderSpectrum(spec);

        REQUIRE(held.size() == expected.size());
        for (size_t i = 0; i < expected.size(); ++i) {
            REQUIRE(held[i] == Approx(expected[i]).margin(0.01));
        }
    };

    SECTION("VBW change drops Max Hold's old peak") {
        check_change(TraceMode::MaxHold, 10e6, 100e6, 10, 10, true, true);
    }
    SECTION("VBW change drops Min Hold's old low") {
        check_change(TraceMode::MinHold, 100e6, 10e6, 10, 10, true, true);
    }
    SECTION("VBW change restarts Video Average") {
        check_change(TraceMode::VideoAverage, 10e6, 100e6, 10, 10, true, true);
    }
    SECTION("Avg Count change drops Max Hold's old peak") {
        check_change(TraceMode::MaxHold, 10e6, 10e6, 2, 50, true, false);
    }
    SECTION("Avg Count change drops Min Hold's old low") {
        check_change(TraceMode::MinHold, 10e6, 10e6, 2, 50, false, true);
    }
    SECTION("Avg Count change restarts Video Average") {
        check_change(TraceMode::VideoAverage, 10e6, 10e6, 2, 50, true, false);
    }
}

TEST_CASE("findPeaks detects single tone peak", "[spectrum]") {
    SpectrumAnalyzerEngine sa;
    std::vector<double> freq = {0, 1e6, 2e6, 3e6, 4e6};
    std::vector<double> power = {-80.0, -70.0, -60.0, -70.0, -80.0};

    auto peaks = sa.findPeaks(power, freq);
    REQUIRE(peaks.size() == 1);
    REQUIRE(peaks[0].index == 2);
    REQUIRE(peaks[0].freq_Hz == 2e6);
    REQUIRE(peaks[0].power_dBm == -60.0);
}

TEST_CASE("findPeaks handles multiple peaks", "[spectrum]") {
    SpectrumAnalyzerEngine sa;
    std::vector<double> freq = {0, 1e6, 2e6, 3e6, 4e6, 5e6, 6e6};
    std::vector<double> power = {-90.0, -50.0, -60.0, -30.0, -55.0, -40.0, -90.0};

    SECTION("sorts by descending power") {
        auto peaks = sa.findPeaks(power, freq);
        REQUIRE(peaks.size() == 3);
        REQUIRE(peaks[0].power_dBm == -30.0);
        REQUIRE(peaks[0].freq_Hz == 3e6);
        REQUIRE(peaks[0].index == 3);
        REQUIRE(peaks[1].power_dBm == -40.0);
        REQUIRE(peaks[1].freq_Hz == 5e6);
        REQUIRE(peaks[1].index == 5);
        REQUIRE(peaks[2].power_dBm == -50.0);
        REQUIRE(peaks[2].freq_Hz == 1e6);
        REQUIRE(peaks[2].index == 1);
    }

    SECTION("limits to max_count") {
        auto peaks = sa.findPeaks(power, freq, 2);
        REQUIRE(peaks.size() == 2);
        REQUIRE(peaks[0].power_dBm == -30.0);
        REQUIRE(peaks[1].power_dBm == -40.0);
    }
}

TEST_CASE("findPeaks returns empty for flat spectrum", "[spectrum]") {
    SpectrumAnalyzerEngine sa;
    std::vector<double> freq = {0, 1e6, 2e6, 3e6};
    std::vector<double> power = {-80.0, -80.0, -80.0, -80.0};

    auto peaks = sa.findPeaks(power, freq);
    REQUIRE(peaks.empty());
}

TEST_CASE("findPeaks skips endpoints", "[spectrum]") {
    SpectrumAnalyzerEngine sa;
    std::vector<double> freq = {0, 1e6, 2e6};
    std::vector<double> power = {-30.0, -80.0, -30.0};

    auto peaks = sa.findPeaks(power, freq);
    REQUIRE(peaks.empty());
}

TEST_CASE("findPeaks returns empty for too few points", "[spectrum]") {
    SpectrumAnalyzerEngine sa;
    std::vector<double> freq = {0, 1e6};
    std::vector<double> power = {-30.0, -80.0};

    auto peaks = sa.findPeaks(power, freq);
    REQUIRE(peaks.empty());
}

TEST_CASE("findPeaks returns empty for empty input", "[spectrum]") {
    SpectrumAnalyzerEngine sa;
    std::vector<double> freq;
    std::vector<double> power;
    auto peaks = sa.findPeaks(power, freq);
    REQUIRE(peaks.empty());
}

TEST_CASE("findPeaks returns empty for size mismatch", "[spectrum]") {
    SpectrumAnalyzerEngine sa;
    std::vector<double> freq = {0, 1e6, 2e6};
    std::vector<double> power = {-80.0, -70.0};
    auto peaks = sa.findPeaks(power, freq);
    REQUIRE(peaks.empty());
}

TEST_CASE("findPeaks detects peak in minimum 3-point spectrum", "[spectrum]") {
    SpectrumAnalyzerEngine sa;
    std::vector<double> freq = {0, 1e6, 2e6};
    std::vector<double> power = {-80.0, -30.0, -80.0};
    auto peaks = sa.findPeaks(power, freq);
    REQUIRE(peaks.size() == 1);
    REQUIRE(peaks[0].index == 1);
    REQUIRE(peaks[0].freq_Hz == 1e6);
    REQUIRE(peaks[0].power_dBm == -30.0);
}

TEST_CASE("TraceMode default is ClearWrite", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    REQUIRE(sa.traceMode() == TraceMode::ClearWrite);
    REQUIRE(sa.videoAvgCount() == 10);
}

TEST_CASE("ClearWrite returns frame unchanged (no history)", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);

    Spectrum spec;
    spec.frequencies = {0, 1e6, 2e6, 3e6, 4e6};
    spec.noise_total_W = {1e-18, 1e-18, 1e-18, 1e-18, 1e-18};
    spec.generation = 1;

    auto out1 = sa.renderSpectrum(spec);
    spec.generation = 2;
    auto out2 = sa.renderSpectrum(spec);

    REQUIRE(out1.size() == out2.size());
    for (size_t i = 0; i < out1.size(); ++i) {
        REQUIRE(out1[i] == Approx(out2[i]).epsilon(1e-9));
    }
}

TEST_CASE("MaxHold accumulates per-bin maximum", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);   // 1 MHz RBW
    sa.setVideoBw(1e6); // 1 MHz VBW (window=1 → passthrough)
    sa.setTraceMode(TraceMode::MaxHold);

    // 5 MHz spacing → RBW kernel_half=1 → smearing only reaches ±1 bin
    Spectrum spec;
    spec.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    spec.tones = {{0.0, -10.0, 0.0}}; // tone at bin 0
    spec.generation = 1;
    auto out1 = sa.renderSpectrum(spec);

    // Second frame: tone moves to bin 4 (far right)
    spec.tones = {{20e6, -10.0, 0.0}};
    spec.generation = 2;
    auto out2 = sa.renderSpectrum(spec);

    // With ClearWrite, out2[0] ≈ noise floor (no tone nearby).
    // With MaxHold, out2[0] holds the -10 dBm peak from frame 1.
    REQUIRE(out2[0] > out2[1] + 5.0); // bin 0 held high
    REQUIRE(out2[4] > out2[1] + 5.0); // bin 4 now high (tone moved)
}

TEST_CASE("Combined MaxHold holds the peak after a decreasing tone", "[spectrum][trace]") {
    // Regression for #291: the Peak readout and marker use renderCombinedSpectrum.
    // It must hold the per-bin maximum like renderSpectrum does, not show the current frame.
    auto make_engine = [] {
        SpectrumAnalyzerEngine sa;
        sa.setNoiseJitterEnabled(false);
        sa.setResBw(1e6);
        sa.setVideoBw(1e6);
        sa.setTraceMode(TraceMode::MaxHold);
        return sa;
    };

    Spectrum spec;
    spec.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    spec.tones = {{0.0, 0.0, 0.0}}; // 0 dBm tone at bin 0
    spec.generation = 1;

    Spectrum spec_ref = spec;
    SpectrumAnalyzerEngine ref = make_engine();
    ref.renderSpectrum(spec_ref);

    SpectrumAnalyzerEngine sa = make_engine();
    std::vector<const Spectrum *> specs = {&spec};
    sa.renderCombinedSpectrum(specs);

    // Second frame: tone drops to -30 dBm at the same bin.
    spec.tones = {{0.0, -30.0, 0.0}};
    spec.generation = 2;
    spec_ref.tones = spec.tones;
    spec_ref.generation = 2;

    const auto held = ref.renderSpectrum(spec_ref);
    const auto combined = sa.renderCombinedSpectrum(specs);

    REQUIRE(combined.size() == held.size());
    REQUIRE(held[0] == Approx(0.0).margin(0.5));
    REQUIRE(combined[0] == Approx(held[0]).margin(1e-6));
}

TEST_CASE("Combined MaxHold drops held values when its spectrum is replaced at the same address",
          "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::MaxHold);

    std::optional<Spectrum> slot;
    slot.emplace();
    slot->frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    slot->tones = {{0.0, 0.0, 0.0}}; // 0 dBm at bin 0
    slot->generation = 1;
    const Spectrum *old_ptr = &*slot;
    std::vector<const Spectrum *> specs = {old_ptr};
    sa.renderCombinedSpectrum(specs);

    // The old spectrum is removed and a new one is built at the same address.
    slot.reset();
    slot.emplace();
    slot->frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    slot->tones = {{0.0, -30.0, 0.0}};
    slot->generation = 1;
    REQUIRE(&*slot == old_ptr);

    // The new spectrum's own peak is -30 dBm; the old 0 dBm must not be held.
    const auto combined = sa.renderCombinedSpectrum(specs);
    REQUIRE(combined[0] == Approx(-30.0).margin(0.5));
}

TEST_CASE("Combined MaxHold keeps held values while a trace is hidden", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::MaxHold);

    Spectrum a;
    a.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    a.tones = {{0.0, 0.0, 0.0}}; // 0 dBm at bin 0
    a.generation = 1;
    Spectrum b = a;
    b.tones = {{20e6, 0.0, 0.0}}; // far from bin 0

    const std::vector<const Spectrum *> both = {&a, &b};
    const std::vector<const Spectrum *> only_a = {&a};

    // Frame 1: both visible. Both spectra are still active when B is hidden.
    sa.pruneHistory(both);
    sa.renderCombinedSpectrum(both);

    // Frame 2: B hidden (still active), A drops to -30 dBm.
    a.tones = {{0.0, -30.0, 0.0}};
    a.generation = 2;
    sa.pruneHistory(both);
    const auto combined = sa.renderCombinedSpectrum(only_a);
    REQUIRE(combined[0] == Approx(0.0).margin(0.5));
}

TEST_CASE("Combined MaxHold keeps a remaining trace's held value when another is removed",
          "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::MaxHold);

    Spectrum a;
    a.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    a.tones = {{0.0, 0.0, 0.0}};
    a.generation = 1;
    Spectrum b = a;
    b.tones = {{20e6, 0.0, 0.0}};

    const std::vector<const Spectrum *> both = {&a, &b};
    const std::vector<const Spectrum *> only_a = {&a};
    sa.pruneHistory(both);
    sa.renderCombinedSpectrum(both);

    // B is removed from the active set; A keeps the 0 dBm it held.
    a.tones = {{0.0, -30.0, 0.0}};
    a.generation = 2;
    sa.pruneHistory(only_a);
    const auto combined = sa.renderCombinedSpectrum(only_a);
    REQUIRE(combined[0] == Approx(0.0).margin(0.5)); // A keeps its own held peak
}

TEST_CASE("Combined readout ignores a hidden trace's held peak", "[spectrum][trace]") {
    const auto make_engine = [] {
        SpectrumAnalyzerEngine sa;
        sa.setNoiseJitterEnabled(false);
        sa.setResBw(1e6);
        sa.setVideoBw(1e6);
        sa.setTraceMode(TraceMode::MaxHold);
        return sa;
    };
    Spectrum a;
    a.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    a.tones = {{0.0, 0.0, 0.0}}; // 0 dBm at 0 Hz
    a.generation = 1;
    Spectrum b = a;
    b.tones = {{20e6, -30.0, 0.0}}; // -30 dBm at 20 MHz

    const std::vector<const Spectrum *> both = {&a, &b};
    SpectrumAnalyzerEngine sa = make_engine();
    sa.pruneHistory(both);
    sa.renderCombinedReadoutSpectrum(both, {true, true});

    // A hidden (still active), B shown: the readout must match B alone, not A's held 0 dBm.
    sa.pruneHistory(both);
    const auto hidden_a = sa.renderCombinedReadoutSpectrum(both, {false, true});
    SpectrumAnalyzerEngine ref = make_engine();
    const std::vector<const Spectrum *> only_b = {&b};
    ref.renderCombinedReadoutSpectrum(only_b, {true});
    const auto expected = ref.renderCombinedReadoutSpectrum(only_b, {true});
    REQUIRE(hidden_a.size() == expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        REQUIRE(hidden_a[i] == Approx(expected[i]).margin(1e-6));
    }
    REQUIRE(hidden_a[0] < -20.0);

    // Re-shown: A's held 0 dBm at 0 Hz returns.
    const auto shown_again = sa.renderCombinedReadoutSpectrum(both, {true, true});
    REQUIRE(shown_again[0] == Approx(0.0).margin(0.5));
}

TEST_CASE("Combined readout does not average in Video Average mode", "[spectrum][trace]") {
    Spectrum s;
    s.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    s.tones = {{0.0, 0.0, 0.0}};
    s.generation = 1;
    const std::vector<const Spectrum *> specs = {&s};

    SpectrumAnalyzerEngine avg;
    SpectrumAnalyzerEngine clear;
    for (SpectrumAnalyzerEngine *sa : {&avg, &clear}) {
        sa->setNoiseJitterEnabled(false);
        sa->setResBw(1e6);
        sa->setVideoBw(1e6);
    }
    avg.setTraceMode(TraceMode::VideoAverage);
    avg.renderCombinedReadoutSpectrum(specs);
    clear.renderCombinedReadoutSpectrum(specs);

    s.tones = {{0.0, -30.0, 0.0}};
    s.generation = 2;
    const auto averaged = avg.renderCombinedReadoutSpectrum(specs);
    const auto current = clear.renderCombinedReadoutSpectrum(specs);
    REQUIRE(averaged.size() == current.size());
    for (size_t i = 0; i < current.size(); ++i) {
        REQUIRE(averaged[i] == Approx(current[i]).margin(1e-6));
    }
}

TEST_CASE("Combined display and readout keep separate holds", "[spectrum][trace]") {
    Spectrum s;
    s.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
    s.tones = {{0.0, 0.0, 0.0}};
    s.generation = 1;
    const std::vector<const Spectrum *> specs = {&s};
    const std::vector<double> levels = {0.0, -30.0, -10.0};

    SpectrumAnalyzerEngine both_calls;
    SpectrumAnalyzerEngine readout_only;
    for (SpectrumAnalyzerEngine *sa : {&both_calls, &readout_only}) {
        sa->setNoiseJitterEnabled(false);
        sa->setResBw(1e6);
        sa->setVideoBw(1e6);
        sa->setTraceMode(TraceMode::MaxHold);
    }
    for (size_t f = 0; f < levels.size(); ++f) {
        s.tones = {{0.0, levels[f], 0.0}};
        s.generation = f + 1;
        both_calls.renderCombinedSpectrum(specs);
        const auto got = both_calls.renderCombinedReadoutSpectrum(specs);
        const auto want = readout_only.renderCombinedReadoutSpectrum(specs);
        REQUIRE(got.size() == want.size());
        for (size_t i = 0; i < want.size(); ++i) {
            REQUIRE(got[i] == Approx(want[i]).margin(1e-6));
        }
    }
}

TEST_CASE("Max Hold readout matches Clear/Write on a steady scene", "[spectrum][trace]") {
    // Max Hold on an unchanging scene must read what Clear/Write reads, including a tone on a
    // finer grid than the readout axis (no tone may be dropped between axis points).
    const auto make_engine = [](TraceMode mode) {
        SpectrumAnalyzerEngine sa;
        sa.setNoiseJitterEnabled(false);
        sa.setResBw(1e6);
        sa.setVideoBw(1e6);
        sa.setTraceMode(mode);
        return sa;
    };
    const auto expect_same_when_steady = [&](const std::vector<const Spectrum *> &specs) {
        SpectrumAnalyzerEngine hold = make_engine(TraceMode::MaxHold);
        SpectrumAnalyzerEngine clear = make_engine(TraceMode::ClearWrite);
        std::vector<double> want, got;
        for (int frame = 0; frame < 3; ++frame) {
            want = clear.renderCombinedReadoutSpectrum(specs);
            got = hold.renderCombinedReadoutSpectrum(specs);
            REQUIRE(got.size() == want.size());
            for (size_t i = 0; i < want.size(); ++i) {
                REQUIRE(got[i] == Approx(want[i]).margin(1e-6));
            }
        }
        return got;
    };

    SECTION("sources on different grids keep a tone between axis points") {
        Spectrum coarse;
        coarse.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
        coarse.noise_total_W.assign(coarse.frequencies.size(), k * T);
        coarse.generation = 1;
        Spectrum fine;
        for (int i = 0; i <= 20; ++i) {
            fine.frequencies.push_back(i * 1e6);
        }
        fine.noise_total_W.assign(fine.frequencies.size(), k * T);
        fine.tones = {{1e6, 0.0, 0.0}}; // 0 dBm at 1 MHz, between coarse axis points
        fine.generation = 1;
        const std::vector<const Spectrum *> specs = {&coarse, &fine};
        const auto got = expect_same_when_steady(specs);
        REQUIRE(*std::max_element(got.begin(), got.end()) > -6.0);
    }

    SECTION("overlapping identical sources add as Clear/Write does") {
        Spectrum a;
        a.frequencies = {0, 5e6, 10e6, 15e6, 20e6};
        a.noise_total_W.assign(a.frequencies.size(), k * T);
        a.tones = {{5e6, 0.0, 0.0}};
        a.generation = 1;
        Spectrum b = a;
        const std::vector<const Spectrum *> specs = {&a, &b};
        expect_same_when_steady(specs);
    }
}

TEST_CASE("MinHold accumulates per-bin minimum", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::MinHold);

    Spectrum spec;
    spec.frequencies = {0, 1e6, 2e6, 3e6, 4e6};

    // Frame 1: tone at bin 4 ONLY (bin 2 is noise floor, low)
    spec.tones = {{4e6, -10.0, 0.0}};
    spec.generation = 1;
    auto out1 = sa.renderSpectrum(spec);

    // Frame 2: tone at bin 2 ONLY (moved from bin 4)
    spec.tones = {{2e6, -10.0, 0.0}};
    spec.generation = 2;
    auto out2 = sa.renderSpectrum(spec);

    // MinHold: a bin that was noise in frame 1 should still be noise, even if
    // frame 2 has a tone there. ClearWrite would show the tone.
    // With RBW=1e6, noise floor << -50 dBm, so this assertion fails on ClearWrite.
    REQUIRE(out2[2] < -50.0); // bin 2 held low from frame 1 (MinHold)
    REQUIRE(out2[4] < -50.0); // bin 4 held low from frame 2
}

TEST_CASE("VideoAverage converges to constant input", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::VideoAverage);
    sa.setVideoAvgCount(5);

    Spectrum spec;
    spec.frequencies = {0, 1e6, 2e6, 3e6, 4e6};
    spec.noise_total_W = {1e-18, 1e-18, 1e-18, 1e-18, 1e-18};
    spec.generation = 1;

    // Feed many identical frames — EWMA should converge
    std::vector<double> prev;
    for (int i = 0; i < 50; ++i) {
        spec.generation = i + 1;
        prev = sa.renderSpectrum(spec);
    }

    // One more frame — should be essentially unchanged
    spec.generation = 51;
    auto out = sa.renderSpectrum(spec);
    for (size_t i = 0; i < out.size(); ++i) {
        REQUIRE(out[i] == Approx(prev[i]).epsilon(0.01));
    }
}

TEST_CASE("VideoAverage responds to step change", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::VideoAverage);
    sa.setVideoAvgCount(3);

    Spectrum spec_lo;
    spec_lo.frequencies = {0, 1e6, 2e6};
    spec_lo.noise_total_W = {1e-20, 1e-20, 1e-20};

    // Feed spec_lo for many frames to converge
    for (int i = 0; i < 100; ++i) {
        spec_lo.generation = i + 1;
        sa.renderSpectrum(spec_lo);
    }

    // Now switch to spec_hi — modify spec_lo in place because the engine
    // uses the address as the history key
    spec_lo.noise_total_W = {1e-15, 1e-15, 1e-15};
    spec_lo.generation = 101;
    auto out = sa.renderSpectrum(spec_lo);

    // After one step, output should be between old and new (EWMA blend)
    // The old converged value was ~W_to_dBm(1e-20 * 1e6) = W_to_dBm(1e-14) = -110 dBm
    // The new raw value is ~W_to_dBm(1e-15 * 1e6) = W_to_dBm(1e-9) = -60 dBm
    // With alpha = 2/(3+1) = 0.5, one step: 0.5*(-60) + 0.5*(-110) = -85 dBm
    double expected_approx = -85.0;
    for (double v : out) {
        REQUIRE(v == Approx(expected_approx).margin(5.0));
    }
}

TEST_CASE("Mode switch resets history", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);

    Spectrum spec;
    spec.frequencies = {0, 1e6, 2e6, 3e6, 4e6};
    spec.tones = {{2e6, -10.0, 0.0}};
    spec.generation = 1;

    // Build up MaxHold history
    sa.setTraceMode(TraceMode::MaxHold);
    sa.renderSpectrum(spec);

    // Switch to ClearWrite — should not see held values
    sa.setTraceMode(TraceMode::ClearWrite);
    spec.tones = {}; // remove tone
    spec.generation = 2;
    auto out = sa.renderSpectrum(spec);

    // With no tone and ClearWrite, bin 2 should be low (noise floor)
    REQUIRE(out[2] < -50.0);
}

TEST_CASE("resetTraceHistory clears all buffers", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);

    Spectrum spec;
    spec.frequencies = {0, 1e6, 2e6, 3e6, 4e6};
    spec.tones = {{2e6, -10.0, 0.0}};
    spec.generation = 1;

    sa.setTraceMode(TraceMode::MaxHold);
    sa.renderSpectrum(spec);
    sa.resetTraceHistory();

    // After reset, rendering with no tone should show noise floor (not held tone)
    spec.tones = {};
    spec.generation = 2;
    auto out = sa.renderSpectrum(spec);
    REQUIRE(out[2] < -50.0);
}

TEST_CASE("pruneHistory removes stale entries", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::MaxHold);

    Spectrum spec;
    spec.frequencies = {0, 1e6, 2e6};
    spec.tones = {{1e6, -10.0, 0.0}};
    spec.generation = 1;
    sa.renderSpectrum(spec);

    // Prune with empty active set — should clear all history
    sa.pruneHistory({});

    // After prune, same spec should start fresh (size mismatch resets, so no held values)
    spec.tones = {};
    spec.generation = 2;
    auto out = sa.renderSpectrum(spec);
    REQUIRE(out[1] < -50.0);
}

TEST_CASE("Spectrum reusing a removed spectrum's address renders as a fresh engine",
          "[spectrum][trace][regression]") {
    // Issue #294: render cache and hold maps are keyed by Spectrum address. A removed
    // spectrum A and a new spectrum B at the same address must not share state.
    // Placement new reuses the storage deterministically.
    auto makeSpec = [](Spectrum *slot, double tone_dBm, uint64_t gen) {
        new (slot) Spectrum;
        slot->frequencies = {0, 1e6, 2e6, 3e6, 4e6};
        slot->tones = {{2e6, tone_dBm, 0.0}};
        slot->generation = gen;
    };
    alignas(Spectrum) std::byte storage[sizeof(Spectrum)];
    auto *slot = reinterpret_cast<Spectrum *>(storage);

    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::MaxHold);

    makeSpec(slot, 0.0, 1);
    sa.renderSpectrum(*slot);
    slot->~Spectrum();

    makeSpec(slot, -30.0, 1);
    SpectrumAnalyzerEngine fresh;
    fresh.setNoiseJitterEnabled(false);
    fresh.setResBw(1e6);
    fresh.setVideoBw(1e6);
    fresh.setTraceMode(TraceMode::MaxHold);

    auto got = sa.renderSpectrum(*slot);
    auto want = fresh.renderSpectrum(*slot);
    REQUIRE(got.size() == want.size());
    for (size_t i = 0; i < got.size(); ++i)
        REQUIRE(got[i] == Approx(want[i]));

    slot->generation = 2;
    got = sa.renderSpectrum(*slot);
    want = fresh.renderSpectrum(*slot);
    for (size_t i = 0; i < got.size(); ++i)
        REQUIRE(got[i] == Approx(want[i]));
    slot->~Spectrum();
}

TEST_CASE("Size mismatch resets history", "[spectrum][trace]") {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setResBw(1e6);
    sa.setVideoBw(1e6);
    sa.setTraceMode(TraceMode::MaxHold);

    Spectrum spec;
    spec.frequencies = {0, 1e6, 2e6};
    spec.tones = {{1e6, -10.0, 0.0}};
    spec.generation = 1;
    sa.renderSpectrum(spec);

    // Change spectrum size
    spec.frequencies = {0, 1e6, 2e6, 3e6, 4e6, 5e6};
    spec.tones = {};
    spec.generation = 2;
    auto out = sa.renderSpectrum(spec);

    // All bins should be noise floor (no held values from old-size history)
    for (double v : out) {
        REQUIRE(v < -50.0);
    }
}

TEST_CASE("Amplifier nonlinear disabled = linear passthrough", "[amplifier][nonlinear]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.update(0.0);

    AmplifierEngine amp(0, graph);
    amp.setGain_dB(10.0);
    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == 100e6);
    REQUIRE(out.tones[0].power_dBm == Approx(-10.0));
}

TEST_CASE("Amplifier generates 2nd and 3rd harmonics", "[amplifier][nonlinear]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.update(0.0);

    AmplifierEngine amp(0, graph);
    amp.setGain_dB(0.0);
    amp.setOIP2_dBm(40.0);
    amp.setOIP3_dBm(30.0);
    amp.setEnableNonlinear(true);
    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() == 3);

    REQUIRE(out.tones[0].freq_Hz == 100e6);
    REQUIRE(out.tones[0].power_dBm == Approx(-20.0).epsilon(0.001));

    // Expected harmonics from the corrected formulas (see nonlinear_model.h):
    //   H2 (RMS) = k1 * Vp1^2 / sqrt(2)   (v_in^2 term: peak k1*A^2/2 at 2w, A = sqrt(2)*Vp1)
    //   H3 (RMS) = k2 * Vp1^3 / 4         (one third the amplitude of the equal-power IM3,
    //                                      which is (3/4)*k2*Vp1^3)
    // with k1 = 1/V_oip2, k2 = 4/(3*V_oip3^2) and Vp1 the output-referred RMS voltage.
    const double Vp1 = std::sqrt(std::pow(10.0, -20.0 / 10.0) * 0.001 * 50.0);
    const double V_oip2 = std::sqrt(std::pow(10.0, 40.0 / 10.0) * 0.001 * 50.0);
    const double V_oip3 = std::sqrt(std::pow(10.0, 30.0 / 10.0) * 0.001 * 50.0);
    const double h2_v = (1.0 / V_oip2) * Vp1 * Vp1 / std::sqrt(2.0);
    const double h3_v = (4.0 / (3.0 * V_oip3 * V_oip3)) * Vp1 * Vp1 * Vp1 / 4.0;
    const double h2_expected = 10.0 * std::log10((h2_v * h2_v / 50.0) / 0.001);
    const double h3_expected = 10.0 * std::log10((h3_v * h3_v / 50.0) / 0.001);

    REQUIRE(out.tones[1].freq_Hz == 200e6);
    REQUIRE(out.tones[1].power_dBm == Approx(h2_expected).epsilon(0.01));

    // A 0.05 dB margin: the 6.02 dB error of a /2 H3 must fail this check.
    REQUIRE(out.tones[2].freq_Hz == 300e6);
    REQUIRE(out.tones[2].power_dBm == Approx(h3_expected).margin(0.05));
}

TEST_CASE("Amplifier generates two-tone IMD products", "[amplifier][nonlinear]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.addTone(101e6, -20.0);
    gen.update(0.0);

    AmplifierEngine amp(0, graph);
    amp.setGain_dB(0.0);
    amp.setOIP2_dBm(40.0);
    amp.setOIP3_dBm(30.0);
    amp.setEnableNonlinear(true);
    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    // 2 fundamentals + 4 harmonics + 6 IMD = 12 tones
    REQUIRE(out.tones.size() == 12);

    bool found_99 = false, found_102 = false;
    for (const auto &t : out.tones) {
        if (std::abs(t.freq_Hz - 99e6) < 1.0)
            found_99 = true;
        if (std::abs(t.freq_Hz - 102e6) < 1.0)
            found_102 = true;
    }
    REQUIRE(found_99);
    REQUIRE(found_102);
}

TEST_CASE("Amplifier shows compression at high input", "[amplifier][nonlinear]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, 3.0);
    gen.update(0.0);

    AmplifierEngine amp(0, graph);
    amp.setGain_dB(0.0);
    amp.setOIP3_dBm(10.0);
    amp.setOIP2_dBm(20.0);
    amp.setEnableNonlinear(true);
    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    // Closed form: Pout is 3 dBm and OIP3 is 10 dBm, so the ratio is 10^-0.7 and the gain falls by
    // 20*log10(1 - 10^-0.7) = -1.93 dB. That is above the -3.01 dB floor, so the closed form
    // applies and the test checks it directly.
    const double closed_form_dB = 20.0 * std::log10(1.0 - std::pow(10.0, -0.7));
    REQUIRE(closed_form_dB > 10.0 * std::log10(0.5));
    const double gain_high = amp.node().outputs[0].tones[0].power_dBm - 3.0;
    REQUIRE(gain_high == Approx(closed_form_dB).margin(0.01));
}

TEST_CASE("Amplifier single tone produces no IMD products", "[amplifier][nonlinear]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.addTone(100e6, -20.0);
    gen.update(0.0);

    AmplifierEngine amp(0, graph);
    amp.setGain_dB(0.0);
    amp.setOIP2_dBm(40.0);
    amp.setOIP3_dBm(30.0);
    amp.setEnableNonlinear(true);
    amp.node().inputs[0] = &gen.node().outputs[0];
    amp.update(0.0);

    const auto &out = amp.node().outputs[0];
    REQUIRE(out.tones.size() == 3);
}
