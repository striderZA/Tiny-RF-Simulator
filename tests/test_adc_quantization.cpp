// ADC non-ideality contract, part 1:
// - Quantization noise uses the ideal SNR 6.02*ENOB + 1.76 dB, spread one-sided across the
//   ADC's real Nyquist band Fs/2. ENOB overrides the resolution bits when positive.
// - Aperture jitter adds per-tone noise (2*pi*f*t_j)^2 times the tone power, so its SNR limit
//   falls by 6.02 dB per doubling of the input frequency.
// - The parameters serialize with the component; a file without them keeps them off.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <numbers>

#include "adc_engine.h"
#include "node_graph_engine.h"

using Catch::Approx;

namespace {

constexpr double kFs = 1e9;

// A flat input grid with no noise of its own, so every measured noise watt comes from an
// ADC non-ideality.
Spectrum makeQuietInput(int n_bins, double f_start, double f_stop) {
    Spectrum s;
    s.frequencies.resize(n_bins);
    const double df = (f_stop - f_start) / (n_bins - 1);
    for (int i = 0; i < n_bins; ++i)
        s.frequencies[i] = f_start + i * df;
    s.noise_W.assign(n_bins, 0.0);
    s.noise_added_W.assign(n_bins, 0.0);
    s.noise_total_W.assign(n_bins, 0.0);
    return s;
}

double toneWatts(const Spectrum &s) {
    double total = 0.0;
    for (const auto &t : s.tones)
        total += 0.001 * std::pow(10.0, t.power_dBm / 10.0);
    return total;
}

double integratedNoiseWatts(const Spectrum &s) {
    if (s.frequencies.size() < 2)
        return 0.0;
    const double df = s.frequencies[1] - s.frequencies[0];
    double total = 0.0;
    for (double density : s.noise_total_W)
        total += density * df;
    return total;
}

} // namespace

TEST_CASE("ADC quantization noise gives the ideal 6.02N + 1.76 dB SNR", "[adc][nonideality]") {
    NodeGraphEngine graph;
    AdcEngine adc(60, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(1);
    adc.setNcoFsFraction(0.0);
    adc.setFullScale_dBm(0.0); // a 0 dBm sine is exactly full scale
    adc.setBits(12);
    adc.setEnob(0.0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(0.0);
    adc.setNsd_dBm_per_Hz(-300.0);

    Spectrum in = makeQuietInput(101, 0.0, kFs / 2.0);
    in.tones.push_back({100e6, 0.0, 0.0});

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    // Both real-tone images survive at decimation 1, so the summed tone power is the input
    // sine power. The flat noise spans the whole complex output band.
    const double snr_dB = 10.0 * std::log10(toneWatts(out) / integratedNoiseWatts(out));
    REQUIRE(snr_dB == Approx(6.02 * 12.0 + 1.76).margin(0.05));
    REQUIRE(adc.idealSnr_dB() == Approx(6.02 * 12.0 + 1.76));
    REQUIRE_FALSE(adc.clipped());

    // ENOB overrides the resolution bits when it is positive.
    adc.setEnob(10.0);
    adc.update(0.0);
    const double enob_snr_dB = 10.0 * std::log10(toneWatts(adc.node().outputs[0]) /
                                                 integratedNoiseWatts(adc.node().outputs[0]));
    REQUIRE(enob_snr_dB == Approx(6.02 * 10.0 + 1.76).margin(0.05));
    REQUIRE(adc.effectiveBits() == Approx(10.0));
}

TEST_CASE("ADC sampler noise is domain-independent for complex input", "[adc][nonideality]") {
    NodeGraphEngine graph;
    AdcEngine adc(61, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(1);
    adc.setNcoFsFraction(0.0);
    adc.setFullScale_dBm(0.0);
    adc.setBits(12);
    adc.setEnob(0.0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(0.0);
    adc.setNsd_dBm_per_Hz(-300.0);

    Spectrum in = makeQuietInput(101, 0.0, kFs / 2.0);
    in.is_complex_baseband = true;
    in.tones.push_back({100e6, 0.0, 0.0}); // one complex tone, not conjugate-expanded

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    // A complex input tone keeps its full power in one output tone. Sampler noise is a real
    // mechanism, so its density is halved independently of the input domain and the SNR is
    // the same 6.02*ENOB + 1.76 dB.
    const double snr_dB = 10.0 * std::log10(toneWatts(out) / integratedNoiseWatts(out));
    REQUIRE(out.tones.size() == 1);
    REQUIRE(snr_dB == Approx(6.02 * 12.0 + 1.76).margin(0.05));
}

TEST_CASE("ADC aperture jitter SNR falls 6.02 dB per input-frequency doubling",
          "[adc][nonideality][jitter]") {
    constexpr double Fs = 4e9;
    constexpr double jitter_s = 1e-12;
    for (const double fin : {500e6, 1e9}) {
        INFO("fin=" << fin);
        NodeGraphEngine graph;
        AdcEngine adc(70, graph);
        adc.setFs_Hz(Fs);
        adc.setDecimation(1);
        adc.setNcoFsFraction(0.0);
        adc.setFullScale_dBm(10.0);
        adc.setBits(0); // quantization disabled
        adc.setApertureJitter_fs(jitter_s * 1e15);
        adc.setNsd_dBm_per_Hz(-300.0);

        Spectrum in = makeQuietInput(101, 0.0, Fs / 2.0);
        in.tones.push_back({fin, -10.0, 0.0});

        adc.node().inputs[0] = &in;
        adc.update(0.0);

        const auto &out = adc.node().outputs[0];
        const double measured_dB = 10.0 * std::log10(toneWatts(out) / integratedNoiseWatts(out));
        const double expected_dB = -20.0 * std::log10(2.0 * std::numbers::pi * fin * jitter_s);
        REQUIRE(measured_dB == Approx(expected_dB).margin(0.05));
        REQUIRE(adc.jitterLimitedSnr_dB(fin) == Approx(expected_dB));
        REQUIRE(adc.jitterLimitedSnr_dB(2.0 * fin) == Approx(expected_dB - 6.0206).margin(1e-3));
    }
}

TEST_CASE("ADC non-ideality parameters serialize and legacy files keep defaults",
          "[adc][nonideality][serialize]") {
    NodeGraphEngine graph;
    AdcEngine adc(100, graph);
    adc.setFs_Hz(kFs);
    adc.setFullScale_dBm(7.5);
    adc.setClippingEnabled(true);
    adc.setBits(14);
    adc.setEnob(11.5);
    adc.setApertureJitter_fs(250.0);
    adc.setSfdr_dBc(72.0);
    adc.setSpurOrder(3);

    const auto saved = adc.serialize();
    REQUIRE(saved.at("full_scale_dBm").get<double>() == Approx(7.5));
    REQUIRE(saved.at("enable_clipping").get<bool>());
    REQUIRE(saved.at("bits").get<int>() == 14);
    REQUIRE(saved.at("enob").get<double>() == Approx(11.5));
    REQUIRE(saved.at("aperture_jitter_fs").get<double>() == Approx(250.0));
    REQUIRE(saved.at("sfdr_dBc").get<double>() == Approx(72.0));
    REQUIRE(saved.at("spur_order").get<int>() == 3);

    AdcEngine restored(101, graph);
    restored.deserialize(saved);
    REQUIRE(restored.fullScale_dBm() == Approx(7.5));
    REQUIRE(restored.clippingEnabled());
    REQUIRE(restored.bits() == 14);
    REQUIRE(restored.enob() == Approx(11.5));
    REQUIRE(restored.apertureJitter_fs() == Approx(250.0));
    REQUIRE(restored.sfdr_dBc() == Approx(72.0));
    REQUIRE(restored.spurOrder() == 3);

    // A pre-non-ideality project has only the DDC keys: quantization, jitter, and spurs stay
    // off and the full-scale default is applied.
    AdcEngine legacy(102, graph);
    legacy.deserialize({{"sample_rate_Hz", kFs},
                        {"nsd_dBm_per_Hz", -155.0},
                        {"decimation", 2},
                        {"nco_fs_fraction", 0.25}});
    REQUIRE(legacy.fullScale_dBm() == Approx(10.0));
    REQUIRE_FALSE(legacy.clippingEnabled());
    REQUIRE(legacy.bits() == 0);
    REQUIRE(legacy.enob() == Approx(0.0));
    REQUIRE(legacy.apertureJitter_fs() == Approx(0.0));
    REQUIRE(legacy.sfdr_dBc() == Approx(0.0));
    REQUIRE(legacy.spurOrder() == 2);
    REQUIRE(legacy.idealSnr_dB() == std::numeric_limits<double>::infinity());
}
