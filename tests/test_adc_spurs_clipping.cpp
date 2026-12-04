// ADC non-ideality contract, part 2:
// - SFDR generates one harmonic spur per input tone at the configured order, at the SFDR
//   level below the fundamental, placed by the same alias and DDC mapping as the tone.
// - Full scale is an input sine power (dBm). When clipping is enabled, a tone above it is
//   clamped to full scale and the engine reports clipping; backoff is full scale minus the
//   strongest input tone regardless of the toggle. Clipping is off by default.
// - The setters clamp and snap their ranges.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <optional>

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

// Finds the output tone nearest to f_Hz within the tolerance; nullopt when none is close.
std::optional<Spectrum::Tone> toneNear(const Spectrum &s, double f_Hz, double tolerance_Hz) {
    std::optional<Spectrum::Tone> best;
    double best_distance = tolerance_Hz;
    for (const auto &t : s.tones) {
        const double distance = std::abs(t.freq_Hz - f_Hz);
        if (distance <= best_distance) {
            best_distance = distance;
            best = t;
        }
    }
    return best;
}

} // namespace

TEST_CASE("ADC SFDR spur lands on the aliased harmonic at SFDR below the fundamental",
          "[adc][nonideality][sfdr]") {
    NodeGraphEngine graph;
    AdcEngine adc(80, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(2);
    adc.setNcoFsFraction(0.25);
    adc.setFullScale_dBm(10.0);
    adc.setBits(0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(60.0);
    adc.setNsd_dBm_per_Hz(-300.0);

    Spectrum in = makeQuietInput(101, 0.0, kFs / 2.0);
    in.tones.push_back({100e6, -10.0, 0.0});
    adc.node().inputs[0] = &in;

    // Second harmonic at 200 MHz aliases to -50 MHz for NCO = +250 MHz, D = 2.
    adc.setSpurOrder(2);
    adc.update(0.0);
    auto fundamental = toneNear(adc.node().outputs[0], -150e6, 1.0);
    auto spur = toneNear(adc.node().outputs[0], -50e6, 1.0);
    REQUIRE(fundamental.has_value());
    REQUIRE(spur.has_value());
    REQUIRE(spur->power_dBm == Approx(fundamental->power_dBm - 60.0).margin(1e-6));

    // Third harmonic at 300 MHz aliases to +50 MHz.
    adc.setSpurOrder(3);
    adc.update(0.0);
    fundamental = toneNear(adc.node().outputs[0], -150e6, 1.0);
    spur = toneNear(adc.node().outputs[0], 50e6, 1.0);
    REQUIRE(fundamental.has_value());
    REQUIRE(spur.has_value());
    REQUIRE(spur->power_dBm == Approx(fundamental->power_dBm - 60.0).margin(1e-6));

    // With SFDR disabled no spur tone is present.
    adc.setSfdr_dBc(0.0);
    adc.update(0.0);
    REQUIRE_FALSE(toneNear(adc.node().outputs[0], 50e6, 1.0).has_value());
}

TEST_CASE("ADC over-range input clamps only when clipping is enabled", "[adc][nonideality][clip]") {
    NodeGraphEngine graph;
    AdcEngine adc(90, graph);
    adc.setFs_Hz(kFs);
    adc.setDecimation(2);
    adc.setNcoFsFraction(0.25);
    adc.setFullScale_dBm(10.0);
    adc.setBits(0);
    adc.setApertureJitter_fs(0.0);
    adc.setSfdr_dBc(0.0);
    adc.setNsd_dBm_per_Hz(-300.0);

    Spectrum in = makeQuietInput(101, 0.0, kFs / 2.0);
    in.tones.push_back({100e6, 16.0, 30.0});
    adc.node().inputs[0] = &in;

    // Clipping is off by default: the over-range tone passes at its own level.
    adc.update(0.0);
    auto fundamental = toneNear(adc.node().outputs[0], -150e6, 1.0);
    REQUIRE(fundamental.has_value());
    REQUIRE(fundamental->power_dBm == Approx(16.0 - 10.0 * std::log10(2.0)).margin(1e-6));
    REQUIRE_FALSE(adc.clipped());
    REQUIRE(adc.inputLevel_dBm() == Approx(16.0));
    REQUIRE(adc.inputBackoff_dB() == Approx(-6.0));

    // Levels above and below the +10 dBm full-scale default are equally untouched.
    for (const double level_dBm : {12.0, 20.0}) {
        INFO("level=" << level_dBm);
        in.tones.front().power_dBm = level_dBm;
        in.bumpGeneration();
        adc.update(0.0);
        fundamental = toneNear(adc.node().outputs[0], -150e6, 1.0);
        REQUIRE(fundamental.has_value());
        REQUIRE(fundamental->power_dBm == Approx(level_dBm - 10.0 * std::log10(2.0)).margin(1e-6));
        REQUIRE_FALSE(adc.clipped());
    }

    // Enabling the opt-in clip clamps the tone and raises the flag.
    in.tones.front().power_dBm = 16.0;
    in.bumpGeneration();
    adc.setClippingEnabled(true);
    adc.update(0.0);
    fundamental = toneNear(adc.node().outputs[0], -150e6, 1.0);
    REQUIRE(fundamental.has_value());
    REQUIRE(fundamental->power_dBm == Approx(10.0 - 10.0 * std::log10(2.0)).margin(1e-6));
    REQUIRE(adc.clipped());
    REQUIRE(adc.inputLevel_dBm() == Approx(16.0));
    REQUIRE(adc.inputBackoff_dB() == Approx(-6.0));

    // At full scale there is no clipping; below it the backoff is positive.
    in.tones.front().power_dBm = 10.0;
    in.bumpGeneration();
    adc.node().inputs[0] = &in;
    adc.update(0.0);
    REQUIRE_FALSE(adc.clipped());
    REQUIRE(adc.inputBackoff_dB() == Approx(0.0));

    in.tones.front().power_dBm = -10.0;
    in.bumpGeneration();
    adc.node().inputs[0] = &in;
    adc.update(0.0);
    REQUIRE_FALSE(adc.clipped());
    REQUIRE(adc.inputBackoff_dB() == Approx(20.0));

    // An empty input clears the last-update readouts.
    adc.node().inputs[0] = nullptr;
    adc.update(0.0);
    REQUIRE_FALSE(adc.clipped());
    REQUIRE(std::isnan(adc.inputLevel_dBm()));
    REQUIRE(std::isnan(adc.inputBackoff_dB()));
}

TEST_CASE("ADC non-ideality setters clamp and snap their ranges", "[adc][nonideality]") {
    NodeGraphEngine graph;
    AdcEngine adc(110, graph);

    adc.setBits(-3);
    REQUIRE(adc.bits() == 0);
    adc.setBits(40);
    REQUIRE(adc.bits() == 32);

    adc.setEnob(-1.0);
    REQUIRE(adc.enob() == Approx(0.0));
    adc.setEnob(40.0);
    REQUIRE(adc.enob() == Approx(32.0));

    adc.setApertureJitter_fs(-5.0);
    REQUIRE(adc.apertureJitter_fs() == Approx(0.0));
    adc.setApertureJitter_fs(2e6);
    REQUIRE(adc.apertureJitter_fs() == Approx(1e6));

    adc.setSfdr_dBc(-10.0);
    REQUIRE(adc.sfdr_dBc() == Approx(0.0));
    adc.setSfdr_dBc(500.0);
    REQUIRE(adc.sfdr_dBc() == Approx(200.0));

    adc.setSpurOrder(1);
    REQUIRE(adc.spurOrder() == 2);
    adc.setSpurOrder(9);
    REQUIRE(adc.spurOrder() == 5);

    adc.setFullScale_dBm(1000.0);
    REQUIRE(adc.fullScale_dBm() == Approx(60.0));
    adc.setFullScale_dBm(-1000.0);
    REQUIRE(adc.fullScale_dBm() == Approx(-30.0));
}
