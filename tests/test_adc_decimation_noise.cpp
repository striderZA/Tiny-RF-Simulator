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
} // namespace

TEST_CASE("ADC decimation: integrated output noise equals the filtered pre-decimation integral",
          "[adc][decimation]") {
    constexpr double S = 1e-20;
    constexpr double A = 40.0;
    constexpr double W_frac = 0.1; // transition width as a fraction of Fs

    for (double D : {1.5, 3.0}) {
        NodeGraphEngine graph;
        AdcEngine adc(7, graph);
        adc.setFs_Hz(kFs);
        adc.setNcoFsFraction(0.0);
        adc.setDecimation(D);
        adc.setDecimationFilterEnabled(true);
        adc.setDecimationStopband_dB(A);
        adc.setDecimationTransition_Hz(W_frac * kFs);
        adc.setNsd_dBm_per_Hz(-250.0);
        adc.setNcoFsFraction(0.0);
        Spectrum in = makeComplexInput(3.5 * kFs, 7001, S);
        adc.node().inputs[0] = &in;
        adc.update(0.0);

        const auto &out = adc.node().outputs[0];
        const double df_out = out.fs_Hz / static_cast<double>(out.frequencies.size());
        double engine_total = 0.0;
        for (double total : out.noise_total_W)
            engine_total += total * df_out;

        // Independent reference: 7 zones contribute S for every g in (-Fs/2, Fs/2) with nco = 0,
        // so the reference is 7 S times the integral of the filter power response over the band.
        const double fp = kFs / (2.0 * D);
        const double W = W_frac * kFs;
        constexpr int steps = 40000;
        double reference = 0.0;
        for (int j = 0; j < steps; ++j) {
            const double g = -kFs / 2.0 + (j + 0.5) * kFs / steps;
            reference += referencePowerGain(g, fp, W, A);
        }
        reference *= (kFs / steps) * 7.0 * S;

        REQUIRE(engine_total == Approx(reference).epsilon(1e-3));
    }
}

TEST_CASE("ADC decimation: finite filter settings persist and legacy JSON stays ideal",
          "[adc][decimation]") {
    NodeGraphEngine graph;
    AdcEngine src(8, graph);
    src.setFs_Hz(kFs);
    src.setDecimation(1.5);
    src.setDecimationFilterEnabled(true);
    src.setDecimationStopband_dB(45.0);
    src.setDecimationTransition_Hz(20e6);

    AdcEngine dst(9, graph);
    dst.deserialize(src.serialize());
    REQUIRE(dst.decimation() == Approx(1.5));
    REQUIRE(dst.decimationFilterEnabled());
    REQUIRE(dst.decimationStopband_dB() == Approx(45.0));
    REQUIRE(dst.decimationTransition_Hz() == Approx(20e6));

    AdcEngine legacy(10, graph);
    legacy.deserialize(nlohmann::json{{"sample_rate_Hz", kFs}, {"decimation", 4}});
    REQUIRE(legacy.decimation() == 4.0);
    REQUIRE_FALSE(legacy.decimationFilterEnabled());
}
