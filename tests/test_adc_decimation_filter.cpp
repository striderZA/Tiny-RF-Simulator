#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <numbers>

#include "adc_engine.h"
#include "node_graph_engine.h"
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

TEST_CASE("ADC decimation: pre-ADC attenuation of the zone-1 alias is kept within 0.1 dB",
          "[adc][decimation]") {
    NodeGraphEngine graph;
    AdcEngine adc(6, graph);
    adc.setFs_Hz(kFs);
    adc.setNcoFsFraction(0.0);
    adc.setDecimation(2.0);
    Spectrum in = makeComplexInput(3.5 * kFs, 1401, 1e-25);
    in.tones.push_back({kFs + 0.1 * kFs, -40.0, 0.0}); // as left by a 30 dB RF-side filter
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    REQUIRE(toneLevelAt(adc.node().outputs[0].tones, 0.1 * kFs, 1.0) == Approx(-40.0).margin(0.1));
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
