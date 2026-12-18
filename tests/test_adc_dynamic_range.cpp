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

// Real-valued input on [0, Fs/2] with no noise of its own, so every noise watt at the output
// comes from the ADC non-idealities (and nothing else).
Spectrum makeQuietRealInput(std::size_t n) {
    Spectrum s;
    s.frequencies.resize(n);
    const double df = (kFs / 2.0) / static_cast<double>(n - 1);
    for (std::size_t i = 0; i < n; ++i)
        s.frequencies[i] = static_cast<double>(i) * df;
    s.noise_W.assign(n, 0.0);
    s.noise_added_W.assign(n, 0.0);
    s.noise_total_W.assign(n, 0.0);
    return s;
}

// Independent reference: flat per-Hz density of the ADC's own noise at the output, written
// from the adc/AGENTS.md contract (not from the engine's helpers).
//   quantization: P_FS * 10^(-(6.02*ENOB+1.76)/10) spread over Fs/2, half per complex bin
//   NSD:          real input, NSD scaled by 1/2 per complex bin
//   jitter:       sum over tones of P_tone (2*pi*f*t_j)^2, spread over Fs/2, half per bin
double referenceDensity_W_per_Hz(double full_scale_dBm, double enob, double nsd_dBm_per_Hz,
                                 double jitter_fs, const double (*tones)[2], int n_tones) {
    const double p_fs_W = 0.001 * std::pow(10.0, full_scale_dBm / 10.0);
    const double quant_total_W = p_fs_W * std::pow(10.0, -(6.02 * enob + 1.76) / 10.0);
    const double quant = 0.5 * quant_total_W / (kFs / 2.0);

    const double nsd = 0.5 * 0.001 * std::pow(10.0, nsd_dBm_per_Hz / 10.0);

    double jitter_total_W = 0.0;
    const double t_j = jitter_fs * 1e-15;
    for (int i = 0; i < n_tones; ++i) {
        const double f = tones[i][0];
        const double p_W = 0.001 * std::pow(10.0, tones[i][1] / 10.0);
        const double wt = 2.0 * std::numbers::pi * f * t_j;
        jitter_total_W += p_W * wt * wt;
    }
    const double jitter = 0.5 * jitter_total_W / (kFs / 2.0);
    return quant + nsd + jitter;
}

} // namespace

TEST_CASE("ADC band noise equals an independent integral of the output noise density",
          "[adc][dynamic_range]") {
    // D = 2, ideal filter: the output band is ±Fs/4 and each output bin carries the ADC's own
    // flat density (quantization + NSD + jitter) with no fold. Both tones lie in band.
    constexpr double full_scale_dBm = 10.0;
    constexpr double enob = 10.0;
    constexpr double nsd_dBm_per_Hz = -200.0;
    constexpr double jitter_fs = 100.0;
    const double tones[2][2] = {{50e6, -10.0}, {120e6, 0.0}};

    NodeGraphEngine graph;
    AdcEngine adc(70, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(2);
    adc.setNcoFsFraction(0.0);
    adc.setFullScale_dBm(full_scale_dBm);
    adc.setEnob(enob);
    adc.setNsd_dBm_per_Hz(nsd_dBm_per_Hz);
    adc.setApertureJitter_fs(jitter_fs);
    adc.setSfdr_dBc(0.0);

    Spectrum in = makeQuietRealInput(1001);
    in.tones.push_back({tones[0][0], tones[0][1], 0.0});
    in.tones.push_back({tones[1][0], tones[1][1], 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    const double density =
        referenceDensity_W_per_Hz(full_scale_dBm, enob, nsd_dBm_per_Hz, jitter_fs, tones, 2);

    SECTION("full output band") {
        const double band_width_Hz = kFs / 2.0; // ±Fs/4
        const double expected_W = band_width_Hz * density;
        const auto power = adc.outputBandPower(adc.outputBand());
        REQUIRE(power.valid);
        REQUIRE(power.noise_W == Approx(expected_W).epsilon(1e-3));

        const double expected_DR_dB = full_scale_dBm - 10.0 * std::log10(expected_W / 0.001);
        REQUIRE(adc.dynamicRange_dB(adc.outputBand()) == Approx(expected_DR_dB).margin(1e-6));
    }

    SECTION("sub-band with edges on bin boundaries integrates to width times density") {
        // Output grid: bin k spans [-Fs/4 + k·df, -Fs/4 + (k+1)·df). With edges on bin
        // boundaries the integral is the analytic width times the flat density, and no
        // bin-centre counting is needed.
        const double df = out.fs_Hz / static_cast<double>(out.frequencies.size());
        const double lower_edge_Hz = -kFs / 4.0;
        const rf_power::Band sub{true, -kFs / 8.0, kFs / 8.0};
        REQUIRE(std::abs((sub.start_Hz - lower_edge_Hz) / df -
                         std::round((sub.start_Hz - lower_edge_Hz) / df)) < 1e-9);
        REQUIRE(std::abs((sub.stop_Hz - lower_edge_Hz) / df -
                         std::round((sub.stop_Hz - lower_edge_Hz) / df)) < 1e-9);
        const double expected_W = (sub.stop_Hz - sub.start_Hz) * density;
        const auto power = adc.outputBandPower(sub);
        REQUIRE(power.valid);
        REQUIRE(power.noise_W == Approx(expected_W).epsilon(1e-3));
    }
}

TEST_CASE("ADC measured SNR uses the strongest tone; in-band SFDR spurs are not signal",
          "[adc][dynamic_range]") {
    struct Readout {
        double tone_W;
        double snr_dB;
        double dr_dB;
    };
    auto run = [](double sfdr_dBc) {
        NodeGraphEngine graph;
        AdcEngine adc(75, graph);
        adc.setFs_Hz(kFs);
        adc.setDecimation(2);
        adc.setNcoFsFraction(0.0);
        adc.setFullScale_dBm(10.0);
        adc.setEnob(10.0);
        adc.setNsd_dBm_per_Hz(-300.0);
        adc.setApertureJitter_fs(0.0);
        adc.setSfdr_dBc(sfdr_dBc);

        Spectrum in = makeQuietRealInput(1001);
        in.tones.push_back({60e6, 0.0, 0.0}); // 2nd harmonic at 120 MHz is in band at D = 2
        adc.node().inputs[0] = &in;
        adc.update(0.0);
        const rf_power::Band band = adc.outputBand();
        return Readout{adc.outputBandPower(band).tone_W, adc.measuredSnr_dB(band),
                       adc.dynamicRange_dB(band)};
    };

    const Readout clean = run(0.0);
    const Readout spurred = run(20.0); // spur at 1% of the fundamental's power

    // The spur is in band and adds tone power, so a sum-of-tones SNR would read high.
    REQUIRE(spurred.tone_W > 1.005 * clean.tone_W);
    // The signal is still the fundamental: measured SNR is unchanged by the spur.
    REQUIRE(spurred.snr_dB == Approx(clean.snr_dB).margin(1e-6));
    REQUIRE(spurred.dr_dB == Approx(clean.dr_dB).margin(1e-6));
}

TEST_CASE("ADC quantization-only full-scale DR equals the ideal 6.02N + 1.76 dB",
          "[adc][dynamic_range]") {
    NodeGraphEngine graph;
    AdcEngine adc(71, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(1);
    adc.setNcoFsFraction(0.0);
    adc.setFullScale_dBm(10.0);
    adc.setEnob(12.0);
    adc.setNsd_dBm_per_Hz(-300.0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(0.0);

    Spectrum in = makeQuietRealInput(501);
    in.tones.push_back({100e6, 0.0, 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    REQUIRE(adc.dynamicRange_dB(adc.outputBand()) == Approx(6.02 * 12.0 + 1.76).margin(1e-6));
}

TEST_CASE("ADC quantization-limited SNR improves by 10log10(2) = 3.01 dB from D=1 to D=2",
          "[adc][dynamic_range]") {
    // Controlled case: quantization only, ideal decimation filter, one real tone that lies
    // inside both output bands. The tone power is identical at both D; the flat in-band noise
    // halves because the band halves.
    auto measure = [](double decimation) {
        NodeGraphEngine graph;
        AdcEngine adc(72, graph);
        adc.setFs_Hz(kFs);
        adc.setDecimation(decimation);
        adc.setNcoFsFraction(0.0);
        adc.setFullScale_dBm(10.0);
        adc.setEnob(10.0);
        adc.setNsd_dBm_per_Hz(-300.0);
        adc.setApertureJitter_fs(0.0);
        adc.setSfdr_dBc(0.0);
        adc.setDecimationFilterEnabled(false);

        Spectrum in = makeQuietRealInput(1001);
        in.tones.push_back({100e6, 0.0, 0.0});
        adc.node().inputs[0] = &in;
        adc.update(0.0);
        return adc.measuredSnr_dB(adc.outputBand());
    };

    const double snr_d1 = measure(1.0);
    const double snr_d2 = measure(2.0);
    REQUIRE(snr_d2 - snr_d1 == Approx(10.0 * std::log10(2.0)).margin(1e-6));
}

TEST_CASE("ADC measured SNR of a tone is full-scale DR minus the tone backoff",
          "[adc][dynamic_range]") {
    NodeGraphEngine graph;
    AdcEngine adc(73, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(2);
    adc.setNcoFsFraction(0.0);
    adc.setFullScale_dBm(10.0);
    adc.setEnob(10.0);
    adc.setNsd_dBm_per_Hz(-300.0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(0.0);

    constexpr double tone_dBm = 0.0; // 10 dB below full scale
    Spectrum in = makeQuietRealInput(1001);
    in.tones.push_back({60e6, tone_dBm, 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const rf_power::Band band = adc.outputBand();
    const double backoff_dB = 10.0;
    REQUIRE(adc.measuredSnr_dB(band) ==
            Approx(adc.dynamicRange_dB(band) - backoff_dB).margin(1e-6));
    // D = 2 halves the in-band quantization noise, so full-scale DR is the D = 1 ideal + 3.01 dB.
    REQUIRE(adc.measuredSnr_dB(band) ==
            Approx(6.02 * 10.0 + 1.76 + 10.0 * std::log10(2.0) - backoff_dB).margin(1e-6));
}

TEST_CASE("ADC measured SNR is undefined for a band with no tone", "[adc][dynamic_range]") {
    NodeGraphEngine graph;
    AdcEngine adc(74, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(2);
    adc.setNcoFsFraction(0.0);
    adc.setEnob(10.0);
    adc.setNsd_dBm_per_Hz(-300.0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(0.0);

    Spectrum in = makeQuietRealInput(1001);
    in.tones.push_back({50e6, 0.0, 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const rf_power::Band empty_of_tones{true, 200e6, 240e6};
    REQUIRE(std::isnan(adc.measuredSnr_dB(empty_of_tones)));
    REQUIRE(std::isfinite(adc.dynamicRange_dB(empty_of_tones)));
}

namespace {

struct NcoReadout {
    double snr_dB;
    double dr_dB;
};

// Quantization-only ADC; one real tone at `tone_Hz`, `tone_dBm`. Reads the output band.
NcoReadout readAt(double decimation, double nco_fraction, double tone_Hz, double tone_dBm) {
    NodeGraphEngine graph;
    AdcEngine adc(76, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(decimation);
    adc.setNcoFsFraction(nco_fraction);
    adc.setFullScale_dBm(10.0);
    adc.setEnob(10.0);
    adc.setNsd_dBm_per_Hz(-300.0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(0.0);

    Spectrum in = makeQuietRealInput(1001);
    in.tones.push_back({tone_Hz, tone_dBm, 0.0});
    adc.node().inputs[0] = &in;
    adc.update(0.0);
    const rf_power::Band band = adc.outputBand();
    return {adc.measuredSnr_dB(band), adc.dynamicRange_dB(band)};
}

} // namespace

TEST_CASE("ADC D=1 readouts do not depend on NCO (every alias stays in band)",
          "[adc][dynamic_range][nco]") {
    const NcoReadout reference = readAt(1.0, 0.0, 100e6, 0.0);
    for (double nco : {0.25, -0.3}) {
        const NcoReadout shifted = readAt(1.0, nco, 100e6, 0.0);
        REQUIRE(shifted.snr_dB == Approx(reference.snr_dB).margin(1e-6));
        REQUIRE(shifted.dr_dB == Approx(reference.dr_dB).margin(1e-6));
    }
}

TEST_CASE("ADC DR - measured SNR equals the tone backoff at the default NCO (Fs/4)",
          "[adc][dynamic_range][nco]") {
    constexpr double default_nco = 0.25;
    // Backoff 0 dB: one image of the real tone lands in band, so SNR is the in-band value.
    const NcoReadout full_scale = readAt(2.0, default_nco, 100e6, 10.0);
    REQUIRE(full_scale.dr_dB - full_scale.snr_dB == Approx(0.0).margin(1e-6));
    // Backoff 6 dB.
    const NcoReadout backed_off = readAt(2.0, default_nco, 100e6, 4.0);
    REQUIRE(backed_off.dr_dB - backed_off.snr_dB == Approx(6.0).margin(1e-6));
}

TEST_CASE("ADC at D=2 with default NCO has no 3.01 dB gain over D=1 (one image in band)",
          "[adc][dynamic_range][nco]") {
    // A real tone at 100 MHz with NCO = Fs/4 keeps one image in the complex output band. The noise
    // halves with the band, and so does the tone, so the in-band SNR matches D = 1.
    const NcoReadout d1 = readAt(1.0, 0.0, 100e6, 10.0);
    const NcoReadout d2 = readAt(2.0, 0.25, 100e6, 10.0);
    REQUIRE(d2.snr_dB == Approx(d1.snr_dB).margin(1e-6));
    REQUIRE(d2.snr_dB == Approx(6.02 * 10.0 + 1.76).margin(1e-6));
}

TEST_CASE("ADC D=4 at default NCO: one image in band, DR - SNR is zero at full scale",
          "[adc][dynamic_range][nco]") {
    // 260 MHz with NCO = Fs/4 aliases to 10 MHz (in the ±125 MHz band); its other image is out.
    const NcoReadout r = readAt(4.0, 0.25, 260e6, 10.0);
    REQUIRE(r.snr_dB == Approx(6.02 * 10.0 + 1.76 + 10.0 * std::log10(2.0)).margin(1e-6));
    REQUIRE(r.dr_dB - r.snr_dB == Approx(0.0).margin(1e-6));
}

TEST_CASE(
    "ADC no-tone DR is the real-sine reference, 3.01 dB above a one-image tone at default NCO",
    "[adc][dynamic_range][nco]") {
    // D = 2 at NCO = Fs/4: a full-scale real tone at 100 MHz keeps one image in band, so its SNR
    // is 6.02·ENOB + 1.76 dB. With no tone, DR uses the real-sine reference (both images), which
    // reads 3.01 dB higher. The engine reports which reference applies.
    NodeGraphEngine graph;
    AdcEngine adc(77, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(2);
    adc.setNcoFsFraction(0.25);
    adc.setFullScale_dBm(10.0);
    adc.setEnob(10.0);
    adc.setNsd_dBm_per_Hz(-300.0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(0.0);

    Spectrum silent = makeQuietRealInput(1001);
    adc.node().inputs[0] = &silent;
    adc.update(0.0);
    const rf_power::Band band = adc.outputBand();
    REQUIRE_FALSE(adc.hasFundamentalInBand(band));
    REQUIRE(adc.dynamicRange_dB(band) ==
            Approx(6.02 * 10.0 + 1.76 + 10.0 * std::log10(2.0)).margin(1e-6));

    const NcoReadout tone = readAt(2.0, 0.25, 100e6, 10.0);
    REQUIRE(adc.dynamicRange_dB(band) - tone.snr_dB == Approx(10.0 * std::log10(2.0)).margin(1e-6));
}
