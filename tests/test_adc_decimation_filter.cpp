#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <numbers>

#include "adc_engine.h"
#include "ideal_filter_engine.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "spectrum.h"

using Catch::Approx;

namespace {
constexpr double kFs = 1e9;

// Complex-baseband input on a symmetric grid [-span, +span] with flat noise PSD S (W/Hz).
Spectrum makeComplexInput(double span_Hz, std::size_t n, double S) {
    Spectrum s;
    s.is_complex_baseband = true;
    s.frequencies.resize(n);
    const double df = 2.0 * span_Hz / static_cast<double>(n - 1);
    for (std::size_t i = 0; i < n; ++i)
        s.frequencies[i] = -span_Hz + static_cast<double>(i) * df;
    s.noise_W.assign(n, S);
    s.noise_added_W.assign(n, 0.0);
    s.noise_total_W.assign(n, S);
    return s;
}

// Independent reference of the decimator power response from the specification:
// unity to fp, raised-cosine amplitude transition over W to a = 10^(-A/20), held beyond.
double referencePowerGain(double g_Hz, double fp_Hz, double W_Hz, double A_dB) {
    const double a = std::pow(10.0, -A_dB / 20.0);
    const double ag = std::abs(g_Hz);
    if (ag <= fp_Hz)
        return 1.0;
    if (ag >= fp_Hz + W_Hz)
        return a * a;
    const double x = 0.5 * (1.0 + std::cos(std::numbers::pi * (ag - fp_Hz) / W_Hz));
    const double amp = a + (1.0 - a) * x;
    return amp * amp;
}

// Output tone power in dBm at the output tone nearest to f, or NaN when there is none.
double toneLevelAt(const std::vector<Spectrum::Tone> &tones, double f_Hz, double tol_Hz) {
    for (const auto &t : tones)
        if (std::abs(t.freq_Hz - f_Hz) <= tol_Hz)
            return t.power_dBm;
    return std::numeric_limits<double>::quiet_NaN();
}
} // namespace

TEST_CASE("ADC decimation: fractional D reports Fs/D and maps in-band tones", "[adc][decimation]") {
    for (double D : {1.5, 3.0}) {
        NodeGraphEngine graph;
        AdcEngine adc(0, graph);
        adc.setFs_Hz(kFs);
        adc.setNcoFsFraction(0.0);
        adc.setDecimation(D);
        Spectrum in = makeComplexInput(3.5 * kFs, 1401, 1e-25);
        in.tones.push_back({0.1 * kFs, -10.0, 0.0});
        adc.node().inputs[0] = &in;
        adc.update(0.0);

        const auto &out = adc.node().outputs[0];
        REQUIRE(out.fs_Hz == Approx(kFs / D));
        REQUIRE(adc.outputSampleRate_Hz() == Approx(kFs / D));
        REQUIRE(out.tones.size() == 1);
        REQUIRE(out.tones[0].freq_Hz == Approx(0.1 * kFs).margin(1.0));
        REQUIRE(out.tones[0].power_dBm == Approx(-10.0));
    }
}

TEST_CASE("ADC decimation: ideal filter drops out-of-band tones at fractional D",
          "[adc][decimation]") {
    NodeGraphEngine graph;
    AdcEngine adc(1, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.0);
    adc.setDecimation(1.5); // fp = Fs/3 = 333.3 MHz
    Spectrum in = makeComplexInput(3.5 * kFs, 1401, 1e-25);
    in.tones.push_back({0.4 * kFs, -10.0, 0.0}); // beyond fp; ideal brick-wall removes it
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    REQUIRE(adc.node().outputs[0].tones.empty());
}

TEST_CASE("ADC decimation: RF tones at Fs+fx and 2Fs+fx fold to fx at full power",
          "[adc][decimation]") {
    for (double rf_Hz : {kFs + 0.1 * kFs, 2.0 * kFs + 0.1 * kFs}) {
        NodeGraphEngine graph;
        AdcEngine adc(2, graph);
        adc.setFs_Hz(kFs);
        adc.setNcoFsFraction(0.0);
        adc.setDecimation(2.0);
        Spectrum in = makeComplexInput(3.5 * kFs, 1401, 1e-25);
        in.tones.push_back({rf_Hz, -10.0, 0.0});
        adc.node().inputs[0] = &in;
        adc.update(0.0);

        const auto &out = adc.node().outputs[0];
        REQUIRE(out.tones.size() == 1);
        REQUIRE(out.tones[0].freq_Hz == Approx(0.1 * kFs).margin(1.0));
        REQUIRE(out.tones[0].power_dBm == Approx(-10.0));
    }
}

TEST_CASE("ADC decimation: flat noise from every zone in the span adds at the alias",
          "[adc][decimation]") {
    constexpr double S = 1e-20;
    NodeGraphEngine graph;
    AdcEngine adc(3, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.0);
    adc.setDecimation(2.0);
    adc.setNsd_dBm_per_Hz(-250.0);
    Spectrum in = makeComplexInput(3.5 * kFs, 1401, S);
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    // Zones m with |0.1 Fs + m Fs| <= 3.5 Fs: m = -3..3, seven zones.
    const auto &out = adc.node().outputs[0];
    std::size_t best = 0;
    for (std::size_t i = 0; i < out.frequencies.size(); ++i)
        if (std::abs(out.frequencies[i] - 0.1 * kFs) < std::abs(out.frequencies[best] - 0.1 * kFs))
            best = i;
    REQUIRE(out.noise_W[best] == Approx(7.0 * S).epsilon(1e-6));
}

TEST_CASE("ADC decimation: transition-band blocker folds at the predicted level",
          "[adc][decimation]") {
    constexpr double A = 60.0;
    constexpr double W = 50e6;
    const double fp = kFs / 4.0; // D = 2 output edge
    const double blocker_Hz = fp + 20e6;

    NodeGraphEngine graph;
    AdcEngine adc(4, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.0);
    adc.setDecimation(2.0);
    adc.setDecimationFilterEnabled(true);
    adc.setDecimationStopband_dB(A);
    adc.setDecimationTransition_Hz(W);
    Spectrum in = makeComplexInput(3.5 * kFs, 1401, 1e-25);
    in.tones.push_back({blocker_Hz, -10.0, 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const double predicted_dBm =
        -10.0 + 10.0 * std::log10(referencePowerGain(blocker_Hz, fp, W, A));
    const double folded_Hz = blocker_Hz - kFs / 2.0; // -230 MHz, inside the output band
    REQUIRE(toneLevelAt(adc.node().outputs[0].tones, folded_Hz, 1.0) ==
            Approx(predicted_dBm).margin(0.1));
}

TEST_CASE("ADC decimation: stopband blocker respects the stopband attenuation",
          "[adc][decimation]") {
    constexpr double A = 60.0;
    constexpr double W = 50e6;
    NodeGraphEngine graph;
    AdcEngine adc(5, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.0);
    adc.setDecimation(2.0);
    adc.setDecimationFilterEnabled(true);
    adc.setDecimationStopband_dB(A);
    adc.setDecimationTransition_Hz(W);
    Spectrum in = makeComplexInput(3.5 * kFs, 1401, 1e-25);
    in.tones.push_back({400e6, -10.0, 0.0}); // beyond fp + W = 300 MHz
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const double level = toneLevelAt(adc.node().outputs[0].tones, 400e6 - kFs / 2.0, 1.0);
    REQUIRE(std::isfinite(level));
    REQUIRE(level <= -10.0 - A + 0.1);
    REQUIRE(level == Approx(-10.0 - A).margin(0.1));
}

TEST_CASE("ADC decimation: ideal default drops a real tone exactly at +Fs/(2D)",
          "[adc][decimation]") {
    // The base alias window is half-open, [-Fs/(2D), +Fs/(2D)). A real tone at +250 MHz (D=2)
    // has its conjugate image at -250 MHz; only the image survives, at half power.
    NodeGraphEngine graph;
    AdcEngine adc(6, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.0);
    adc.setDecimation(2.0);
    Spectrum in = makeComplexInput(kFs, 2001, 1e-25);
    in.is_complex_baseband = false;
    in.tones.push_back({250e6, -10.0, 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &tones = adc.node().outputs[0].tones;
    REQUIRE(tones.size() == 1);
    CHECK(tones[0].freq_Hz == Approx(-250e6).margin(1.0));
    CHECK(tones[0].power_dBm == Approx(-13.0103).margin(0.01));
}

TEST_CASE("ADC decimation: default NCO path drops both images landing on +Fs/(2D)",
          "[adc][decimation]") {
    // Real 500 MHz tone, D = 2, NCO +0.25 Fs. Both conjugate images alias to +250 MHz through
    // the NCO. The half-open band drops +fp, so neither image survives.
    NodeGraphEngine graph;
    AdcEngine adc(7, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.25);
    adc.setDecimation(2.0);
    Spectrum in = makeComplexInput(kFs, 2001, 1e-25);
    in.is_complex_baseband = false;
    in.tones.push_back({500e6, -10.0, 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    CHECK(adc.node().outputs[0].tones.empty());
}

// Generator -> optional ideal LPF -> ADC (D = 2, NCO 0). Returns the ADC output tones.
static std::vector<Spectrum::Tone> chainTones(const std::vector<double> &rf_Hz, bool lpf) {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(0, graph);
    for (double f_Hz : rf_Hz)
        gen.addTone(f_Hz, -20.0);
    gen.update(0.0);
    IdealFilterEngine filt(0, graph);
    filt.setFilterType(FilterType::LPF);
    filt.setCutoff_Hz(600e6); // passes fx = 100 MHz, blocks Fs + fx = 1.1 GHz
    AdcEngine adc(0, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.0);
    adc.setDecimation(2.0);
    if (lpf) {
        filt.node().inputs[0] = &gen.node().outputs[0];
        filt.update(0.0);
        adc.node().inputs[0] = &filt.node().outputs[0];
    } else {
        adc.node().inputs[0] = &gen.node().outputs[0];
    }
    adc.update(0.0);
    return adc.node().outputs[0].tones;
}

TEST_CASE("ADC decimation: LPF ahead of the ADC removes the zone-1 alias, keeps the fx tone",
          "[adc][decimation]") {
    constexpr double fx_Hz = 100e6;
    // A real tone gives an fx output and its conjugate image at -fx; both are checked.
    const auto reference = chainTones({fx_Hz}, false);
    REQUIRE(reference.size() == 2);
    const double level_pos_dBm = toneLevelAt(reference, fx_Hz, 1.0);
    const double level_neg_dBm = toneLevelAt(reference, -fx_Hz, 1.0);
    REQUIRE(std::isfinite(level_pos_dBm));
    REQUIRE(std::isfinite(level_neg_dBm));

    // Positive control: without the filter the alias at fx adds coherently and the level moves.
    const auto unfiltered = chainTones({fx_Hz, kFs + fx_Hz}, false);
    REQUIRE(std::abs(toneLevelAt(unfiltered, fx_Hz, 1.0) - level_pos_dBm) > 1.0);

    // With the LPF the Fs + fx tone (and its image) is removed before the sampler, so both fx
    // images keep their reference level.
    const auto filtered = chainTones({fx_Hz, kFs + fx_Hz}, true);
    REQUIRE(filtered.size() == 2);
    REQUIRE(toneLevelAt(filtered, fx_Hz, 1.0) == Approx(level_pos_dBm).margin(0.1));
    REQUIRE(toneLevelAt(filtered, -fx_Hz, 1.0) == Approx(level_neg_dBm).margin(0.1));
}

TEST_CASE("ADC decimation: real-input finite fold at D = 1.5 lands both images on the response",
          "[adc][decimation]") {
    constexpr double D = 1.5;
    constexpr double A = 60.0;
    constexpr double W = 50e6;
    const double fold_Hz = kFs / D;
    const double fp = kFs / (2.0 * D);

    auto realOutput = [&](double f_Hz, bool finite) {
        Spectrum in;
        in.is_complex_baseband = false;
        const std::size_t n = 1401;
        const double span = 3.5 * kFs;
        in.frequencies.resize(n);
        for (std::size_t i = 0; i < n; ++i)
            in.frequencies[i] = -span + 2.0 * span * static_cast<double>(i) / (n - 1);
        in.noise_W.assign(n, 1e-25);
        in.noise_added_W.assign(n, 0.0);
        in.noise_total_W.assign(n, 1e-25);
        in.tones.push_back({f_Hz, -10.0, 0.0});
        NodeGraphEngine graph;
        AdcEngine adc(0, graph);
        adc.setFs_Hz(kFs);
        adc.setNcoFsFraction(0.0);
        adc.setDecimation(D);
        adc.setDecimationFilterEnabled(finite);
        adc.setDecimationStopband_dB(A);
        adc.setDecimationTransition_Hz(W);
        adc.node().inputs[0] = &in;
        adc.update(0.0);
        return adc.node().outputs[0].tones;
    };

    // In-band reference: the +0.1 Fs tone and its conjugate image both pass at unity.
    const auto reference = realOutput(0.1 * kFs, false);
    REQUIRE(reference.size() == 2);
    const double level_ref_dBm = reference[0].power_dBm;
    REQUIRE(reference[1].power_dBm == Approx(level_ref_dBm).margin(0.1));

    // +0.4 Fs and its image -0.4 Fs: each folds independently. The fold is taken by wrapping
    // into the output band, independent of the engine's k loop.
    const double g_Hz = 0.4 * kFs;
    auto wrapped = [&](double f) { return f - std::round(f / fold_Hz) * fold_Hz; };
    const double gain_dB = 10.0 * std::log10(referencePowerGain(g_Hz, fp, W, A));
    const double expected_neg_Hz = wrapped(g_Hz);  // -266.7 MHz
    const double expected_pos_Hz = wrapped(-g_Hz); // +266.7 MHz
    REQUIRE(std::abs(expected_neg_Hz) < fp);
    REQUIRE(std::abs(expected_pos_Hz) < fp);

    const auto folded = realOutput(g_Hz, true);
    REQUIRE(folded.size() == 2);
    const double level_dBm = level_ref_dBm + gain_dB;
    REQUIRE(toneLevelAt(folded, expected_neg_Hz, 1e3) == Approx(level_dBm).margin(0.1));
    REQUIRE(toneLevelAt(folded, expected_pos_Hz, 1e3) == Approx(level_dBm).margin(0.1));
}

TEST_CASE("ADC decimation: fractional D folds blockers through k = 1 at the predicted level",
          "[adc][decimation]") {
    constexpr double A = 60.0;
    constexpr double W = 50e6;
    const double D = 1.5;
    const double fold_Hz = kFs / D;    // 666.7 MHz
    const double fp = kFs / (2.0 * D); // 333.3 MHz

    NodeGraphEngine graph;
    AdcEngine adc(11, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.0);
    adc.setDecimation(D);
    adc.setDecimationFilterEnabled(true);
    adc.setDecimationStopband_dB(A);
    adc.setDecimationTransition_Hz(W);
    Spectrum in = makeComplexInput(3.5 * kFs, 1401, 1e-25);
    const double transition_Hz = 360e6; // inside (fp, fp + W] = (333.3, 383.3] MHz
    const double stopband_Hz = 450e6;   // beyond fp + W
    in.tones.push_back({transition_Hz, -10.0, 0.0});
    in.tones.push_back({stopband_Hz, -20.0, 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &tones = adc.node().outputs[0].tones;
    const double transition_out_Hz = transition_Hz - fold_Hz; // -306.7 MHz
    const double stopband_out_Hz = stopband_Hz - fold_Hz;     // -216.7 MHz
    REQUIRE(std::abs(transition_out_Hz) < fp);
    REQUIRE(std::abs(stopband_out_Hz) < fp);

    const double transition_pred_dBm =
        -10.0 + 10.0 * std::log10(referencePowerGain(transition_Hz, fp, W, A));
    const double stopband_pred_dBm =
        -20.0 + 10.0 * std::log10(referencePowerGain(stopband_Hz, fp, W, A));
    REQUIRE(toneLevelAt(tones, transition_out_Hz, 1e3) == Approx(transition_pred_dBm).margin(0.1));
    REQUIRE(toneLevelAt(tones, stopband_out_Hz, 1e3) == Approx(stopband_pred_dBm).margin(0.1));
}
