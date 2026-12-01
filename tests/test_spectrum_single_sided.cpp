#include "mixer_engine.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "spectrum_single_sided_test_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

using Catch::Approx;

// Single-sided fold rules: a real-domain trace folds its negative-frequency half onto the
// positive half, so a lone real tone reads its full level at +f (not the -3 dB double-sided
// image), coincident tones add as phasors, and independent noise bins merge (+3 dB per bin).

TEST_CASE("SpectrumAnalyzer single-sided: a real -3 dBm tone at 100 MHz reads -3 dBm at +100 MHz",
          "[spectrum][single_sided]") {
    const Spectrum spec = makeSpsRealToneScene({{100e6, -3.0, 0.0}});
    const std::vector<const Spectrum *> specs = {&spec};

    SpectrumAnalyzerEngine sa;
    SECTION("double-sided: the tone is split across +100 and -100 MHz at -6 dBm each") {
        configureSpsDeterministic(sa, SpectrumSides::DoubleSided);
        const SpsReadout r = spsReadoutOf(sa, specs);
        CHECK(spsValueNear(r.axis, r.dBm, 100e6) == Approx(-6.0103).margin(0.01));
        CHECK(spsValueNear(r.axis, r.dBm, -100e6) == Approx(-6.0103).margin(0.01));
    }
    SECTION("single-sided: the same tone reads -3 dBm at +100 MHz and nothing below 0 Hz") {
        configureSpsDeterministic(sa, SpectrumSides::SingleSided);
        const SpsReadout r = spsReadoutOf(sa, specs);
        CHECK(spsValueNear(r.axis, r.dBm, 100e6) == Approx(-3.0).margin(0.01));
        CHECK(r.axis.front() == Approx(0.0));
    }
}

TEST_CASE("SpectrumAnalyzer single-sided: two in-phase real cosines at one |f| add as phasors",
          "[spectrum][single_sided]") {
    // Two entries, one cosine each: +100 MHz at -3 dBm and a second cosine at -100 MHz with the
    // same power and phase. Both are cos(wt) here, so their amplitudes add: 2 sqrt(P) squared is
    // 4P, +6 dB over one tone (+3.02 dBm). A power sum would give only 2P (+0.01 dBm).
    const Spectrum spec = makeSpsRealToneScene({{100e6, -3.0, 0.0}, {-100e6, -3.0, 0.0}});
    const std::vector<const Spectrum *> specs = {&spec};

    SpectrumAnalyzerEngine sa;
    SECTION("single-sided folds to 4P at +100 MHz") {
        configureSpsDeterministic(sa, SpectrumSides::SingleSided);
        const SpsReadout r = spsReadoutOf(sa, specs);
        CHECK(spsValueNear(r.axis, r.dBm, 100e6) == Approx(3.0206).margin(0.02));
    }
    SECTION("double-sided keeps each side at 2P, and the two sides fold to the same 4P") {
        configureSpsDeterministic(sa, SpectrumSides::DoubleSided);
        const SpsReadout r = spsReadoutOf(sa, specs);
        const double up = spsValueNear(r.axis, r.dBm, 100e6);
        const double down = spsValueNear(r.axis, r.dBm, -100e6);
        CHECK(up == Approx(0.0103).margin(0.02));
        CHECK(down == Approx(0.0103).margin(0.02));
        const double folded =
            10.0 * std::log10(std::pow(10.0, up / 10.0) + std::pow(10.0, down / 10.0));
        CHECK(folded == Approx(3.0206).margin(0.02));
    }
}

TEST_CASE("SpectrumAnalyzer single-sided: opposite-phase coincident cosines cancel",
          "[spectrum][single_sided]") {
    // cos(wt) + cos(-wt + pi) = 0: the folded bin holds no power.
    const Spectrum spec = makeSpsRealToneScene({{100e6, -3.0, 0.0}, {-100e6, -3.0, 180.0}});

    SpectrumAnalyzerEngine sa;
    configureSpsDeterministic(sa, SpectrumSides::SingleSided);
    const SpsReadout r = spsReadoutOf(sa, {&spec});
    CHECK(spsValueNear(r.axis, r.dBm, 100e6) <= -170.0);
}

TEST_CASE(
    "SpectrumAnalyzer single-sided: a negative-frequency tone folds with its phase conjugated",
    "[spectrum][single_sided]") {
    // A real cosine at -f with phase theta is the cosine at +f with phase -theta. Here the +100 MHz
    // phasor is e^{j30} and the folded -100 MHz phasor is e^{-j60}: |e^{j30} + e^{-j60}|^2 = 2.0,
    // so the sum is 2P (+3.01 dB over one tone). Without the conjugate it would be 3.73P.
    const Spectrum spec = makeSpsRealToneScene({{100e6, -3.0, 30.0}, {-100e6, -3.0, 60.0}});

    SpectrumAnalyzerEngine sa;
    configureSpsDeterministic(sa, SpectrumSides::SingleSided);
    const SpsReadout r = spsReadoutOf(sa, {&spec});
    CHECK(spsValueNear(r.axis, r.dBm, 100e6) == Approx(0.0103).margin(0.02));
}

TEST_CASE("SpectrumAnalyzer single-sided: tones at distinct frequencies keep their own levels",
          "[spectrum][single_sided]") {
    const Spectrum spec = makeSpsRealToneScene({{100e6, -3.0, 0.0}, {200e6, -10.0, 0.0}});

    SpectrumAnalyzerEngine sa;
    configureSpsDeterministic(sa, SpectrumSides::SingleSided);
    const SpsReadout r = spsReadoutOf(sa, {&spec});
    CHECK(spsValueNear(r.axis, r.dBm, 100e6) == Approx(-3.0).margin(0.01));
    CHECK(spsValueNear(r.axis, r.dBm, 200e6) == Approx(-10.0).margin(0.01));
}

TEST_CASE("SpectrumAnalyzer single-sided: a flat real noise floor reads +3 dB per bin",
          "[spectrum][single_sided][noise]") {
    const Spectrum spec = makeSpsSpectrum(kSpsNoiseDensity_W_per_Hz, false);
    const std::vector<const Spectrum *> specs = {&spec};

    SpectrumAnalyzerEngine sa;
    configureSpsDeterministic(sa, SpectrumSides::DoubleSided);
    const SpsReadout doubled = spsReadoutOf(sa, specs);
    const double double_at_100MHz = spsValueNear(doubled.axis, doubled.dBm, 100e6);
    const double double_at_dc = spsValueNear(doubled.axis, doubled.dBm, 0.0);
    const double double_average = sa.computeAverageNoiseLevel(specs);
    CHECK(double_at_100MHz == Approx(kSpsNoiseBin_dBm).margin(0.02));

    configureSpsDeterministic(sa, SpectrumSides::SingleSided);
    const SpsReadout folded = spsReadoutOf(sa, specs);
    SECTION("an interior bin holds two independent bins: +3.01 dB") {
        CHECK(spsValueNear(folded.axis, folded.dBm, 100e6) ==
              Approx(kSpsNoiseBin_dBm + 3.0103).margin(0.02));
    }
    SECTION("the 0 Hz bin has no mirror, so it is not doubled") {
        const double folded_dc = spsValueNear(folded.axis, folded.dBm, 0.0);
        CHECK(folded_dc < double_at_dc + 1.5);
        CHECK(folded_dc > double_at_dc - 1.5);
    }
    SECTION("the average noise level reads the folded floor, about +3 dB") {
        const double folded_average = sa.computeAverageNoiseLevel(specs);
        CHECK(folded_average - double_average == Approx(3.01).margin(0.05));
    }
}

TEST_CASE("SpectrumAnalyzer single-sided: a tone within one bin of 0 Hz lands in the DC bin once",
          "[spectrum][single_sided]") {
    // +4 MHz is 0.4 of a bin from DC. Its mirror is the same tone, so it folds into bin 0 at the
    // full level, not at +3 dB (duplicated) or -3 dB (half).
    const Spectrum spec = makeSpsRealToneScene({{4e6, -3.0, 0.0}});

    SpectrumAnalyzerEngine sa;
    configureSpsDeterministic(sa, SpectrumSides::SingleSided);
    const SpsReadout r = spsReadoutOf(sa, {&spec});
    CHECK(spsValueNear(r.axis, r.dBm, 0.0) == Approx(-3.0).margin(0.05));
}

// Analyzer power of a flat real noise floor is density times RBW, so this density reads dBm
// double-sided at the given RBW.
static double spsDensityForDbm(double dBm, double rbw_Hz) {
    return std::pow(10.0, (dBm - 30.0) / 10.0) / rbw_Hz;
}

// Real-domain noise on a grid with no negative bins, so no bin mirrors a positive one.
static Spectrum makeSpsPositiveNoiseSpectrum(double noise_density) {
    Spectrum spec;
    spec.frequencies.resize(201);
    for (size_t i = 0; i < spec.frequencies.size(); ++i)
        spec.frequencies[i] = 1e9 + static_cast<double>(i) * kSpsBin_Hz;
    spec.noise_total_W.assign(spec.frequencies.size(), noise_density);
    spec.generation = 1;
    return spec;
}

// Analyzer defaults (RBW 50 MHz, VBW 25 MHz, jitter off). A flat real noise floor reads the
// same level double-sided, then +3.01 dB single-sided, on every readout path.
static void checkNoiseFold(const Spectrum &spec, double probe_Hz, double doubled_dBm) {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    const std::vector<const Spectrum *> specs = {&spec};

    sa.setSpectrumSides(SpectrumSides::DoubleSided);
    const SpsReadout doubled = spsReadoutOf(sa, specs);
    CHECK(spsValueNear(doubled.axis, doubled.dBm, probe_Hz) == Approx(doubled_dBm).margin(0.05));

    sa.setSpectrumSides(SpectrumSides::SingleSided);
    const double folded_dBm = doubled_dBm + 3.0103;
    const std::vector<double> plotted = sa.renderSpectrum(spec);
    const std::vector<double> plot_axis = sa.displayFrequencies(spec);
    CHECK(spsValueNear(plot_axis, plotted, probe_Hz) == Approx(folded_dBm).margin(0.05));
    CHECK(sa.computeAverageNoiseLevel(specs) == Approx(folded_dBm).margin(0.05));
    for (TraceMode mode :
         {TraceMode::ClearWrite, TraceMode::MaxHold, TraceMode::MinHold, TraceMode::VideoAverage}) {
        sa.setTraceMode(mode);
        const SpsReadout readout = spsReadoutOf(sa, specs);
        CHECK(spsValueNear(readout.axis, readout.dBm, probe_Hz) == Approx(folded_dBm).margin(0.05));
    }
}

TEST_CASE("SpectrumAnalyzer single-sided: a -73 dBm real noise floor folds to -70 dBm",
          "[spectrum][single_sided][noise]") {
    const double density = spsDensityForDbm(-73.0, DEFAULT_RBW);
    SECTION("on the symmetric production grid the mirror bin supplies the second half") {
        checkNoiseFold(makeSpsSpectrum(density, false), 100e6, -73.0);
    }
    SECTION("on a grid with no negative bins the bin's own density stands in for its mirror") {
        checkNoiseFold(makeSpsPositiveNoiseSpectrum(density), 2e9, -73.0);
    }
}

TEST_CASE("SpectrumAnalyzer single-sided: a real noise bin with an empty mirror folds +3 dB",
          "[spectrum][single_sided][noise]") {
    // The -f bins carry no noise, as a mixer output does on its current grid. Real noise is
    // symmetric, so the folded +f bin still reads its double-sided level plus 3 dB.
    Spectrum spec = makeSpsSpectrum(kSpsNoiseDensity_W_per_Hz, false);
    for (size_t i = 0; i < spec.frequencies.size(); ++i) {
        if (spec.frequencies[i] < 0.0)
            spec.noise_total_W[i] = 0.0;
    }
    const std::vector<const Spectrum *> specs = {&spec};

    SpectrumAnalyzerEngine sa;
    configureSpsDeterministic(sa, SpectrumSides::DoubleSided);
    const SpsReadout doubled = spsReadoutOf(sa, specs);
    const double double_at_100MHz = spsValueNear(doubled.axis, doubled.dBm, 100e6);

    configureSpsDeterministic(sa, SpectrumSides::SingleSided);
    const SpsReadout folded = spsReadoutOf(sa, specs);
    CHECK(spsValueNear(folded.axis, folded.dBm, 100e6) - double_at_100MHz ==
          Approx(3.0103).margin(0.05));
}

// Readout (dBm) of one spectrum at a probe frequency, jitter off, at the analyzer's default RBW
// and VBW, in the given view.
static double readoutAt(const Spectrum &spec, SpectrumSides sides, double probe_Hz) {
    SpectrumAnalyzerEngine sa;
    sa.setNoiseJitterEnabled(false);
    sa.setSpectrumSides(sides);
    const std::vector<const Spectrum *> specs = {&spec};
    const SpsReadout r = spsReadoutOf(sa, specs);
    return spsValueNear(r.axis, r.dBm, probe_Hz);
}

// Output of generator -> mixer, with the mixer's own added noise zeroed (NF 0 dB) so only the
// mixer's translated noise is measured.
static Spectrum mixerChainOutput(double lo_Hz) {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    gen.update(0.0);
    MixerEngine mixer(1, graph);
    mixer.setLoFreq_Hz(lo_Hz);
    mixer.setNF_dB(0.0);
    mixer.node().inputs[0] = &gen.node().outputs[0];
    mixer.update(0.0);
    return mixer.node().outputs[0];
}

// The mixer output is not symmetric about 0 Hz (AGENTS.md, Mixer Noise Contract), so the fold must
// add +3 dB at each probed bin by its own level, not by reading its -f bins.
static void checkMixerChainFold(double lo_Hz, const std::vector<double> &probes_Hz) {
    const Spectrum out = mixerChainOutput(lo_Hz);
    for (double probe_Hz : probes_Hz) {
        INFO("LO " << lo_Hz << " Hz, probe " << probe_Hz << " Hz");
        const double double_dBm = readoutAt(out, SpectrumSides::DoubleSided, probe_Hz);
        REQUIRE(double_dBm > -170.0);
        CHECK(readoutAt(out, SpectrumSides::SingleSided, probe_Hz) - double_dBm ==
              Approx(3.0103).margin(0.05));
    }
}

TEST_CASE("SpectrumAnalyzer single-sided: a generator-to-mixer chain folds +3 dB per bin",
          "[spectrum][single_sided][noise][chain]") {
    SECTION("LO 1 GHz") { checkMixerChainFold(1e9, {2e9, 5e9, 10e9}); }
    SECTION("LO 5 GHz") { checkMixerChainFold(5e9, {2e9, 8e9, 12e9}); }
    SECTION("LO 15 GHz (the image at -10 GHz is empty, so the old fold read 0 dB here)") {
        checkMixerChainFold(15e9, {2e9, 10e9, 15e9});
    }
}

TEST_CASE("Mixer output keeps its -f asymmetry in the double-sided view (open mixer issue)",
          "[spectrum][single_sided][noise][chain]") {
    // Pins the current mixer output, so the single-sided fold is shown not to change the
    // double-sided view. A mixer fix changes these values on purpose and updates this test with it.
    const Spectrum lo1 = mixerChainOutput(1e9);
    const double up = readoutAt(lo1, SpectrumSides::DoubleSided, 5e9);
    const double down = readoutAt(lo1, SpectrumSides::DoubleSided, -5e9);
    // With LO 1 GHz, +5 GHz gets 3·G·S and -5 GHz gets G·S.
    CHECK(up - down == Approx(10.0 * std::log10(3.0)).margin(0.2));

    const Spectrum lo15 = mixerChainOutput(15e9);
    CHECK(readoutAt(lo15, SpectrumSides::DoubleSided, -10e9) <= -170.0);
}
