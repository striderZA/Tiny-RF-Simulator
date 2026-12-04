#include "spectrum_analyzer_channel_power.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <vector>

// Channel power / ACLR (tone-model surrogate). The model integrates the selected source's
// stored tones and noise density over three bands, so the ratio is independent of the
// analyzer's RBW/VBW and the display trace. It is an adjacent-channel ratio for the modelled
// multi-tone signal, not an ACPR/EVM measurement of a modulated waveform.

namespace {

constexpr double kMHz = 1.0e6;

Spectrum makeSpectrum(double start_Hz, double step_Hz, size_t n, double density = 0.0) {
    Spectrum spec;
    spec.frequencies.resize(n);
    for (size_t i = 0; i < n; ++i)
        spec.frequencies[i] = start_Hz + static_cast<double>(i) * step_Hz;
    spec.noise_W.assign(n, 0.0);
    spec.noise_added_W.assign(n, 0.0);
    spec.noise_total_W.assign(n, density);
    spec.phase_deg.assign(n, 0.0);
    return spec;
}

void addTone(Spectrum &spec, double frequency_Hz, double power_dBm, double phase_deg = 0.0) {
    spec.tones.push_back({frequency_Hz, power_dBm, phase_deg, false});
}

bool isNegativeInfinity(double value) { return std::isinf(value) && value < 0.0; }

} // namespace

TEST_CASE("channel power starts hidden, auto-centred, with usable defaults") {
    ChannelPowerModel model;
    REQUIRE_FALSE(model.visible());
    REQUIRE(model.autoCentre());
    CHECK(model.mainBandwidth_Hz() > 0.0);
    CHECK(model.adjacentBandwidth_Hz() > 0.0);
    CHECK(model.channelSpacing_Hz() > 0.0);
    model.setVisible(true);
    REQUIRE(model.visible());
}

TEST_CASE("auto centre uses the strongest tone and reports the adjacent channel ratio") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 101);
    addTone(spec, 10.0 * kMHz, -10.0); // carrier
    addTone(spec, 15.0 * kMHz, -40.0); // upper adjacent tone
    std::vector<const Spectrum *> specs{&spec};

    ChannelPowerModel model;
    model.setMainBandwidth_Hz(2.0 * kMHz);
    model.setAdjacentBandwidth_Hz(2.0 * kMHz);
    model.setChannelSpacing_Hz(5.0 * kMHz);
    model.measure(specs, 0.0, 100.0 * kMHz);

    const auto &result = model.result();
    REQUIRE(result.status == ChannelPowerModel::Status::Measured);
    CHECK(result.centre_Hz == Catch::Approx(10.0 * kMHz));
    CHECK(result.main.start_Hz == Catch::Approx(9.0 * kMHz));
    CHECK(result.main.stop_Hz == Catch::Approx(11.0 * kMHz));
    CHECK(result.main.power_dBm == Catch::Approx(-10.0));
    CHECK(result.upper.start_Hz == Catch::Approx(14.0 * kMHz));
    CHECK(result.upper.stop_Hz == Catch::Approx(16.0 * kMHz));
    CHECK(result.upper.power_dBm == Catch::Approx(-40.0));
    CHECK(result.aclr_upper_dBc == Catch::Approx(-30.0));
    // The lower adjacent band is empty.
    CHECK(isNegativeInfinity(result.aclr_lower_dBc));
    CHECK(result.aclr_worst_dBc == Catch::Approx(-30.0));
    CHECK(result.aclr_valid);
}

TEST_CASE("band power is density times bandwidth, independent of any RBW setting") {
    constexpr double density = 1.0e-15; // W/Hz
    Spectrum spec = makeSpectrum(0.0, kMHz, 201, density);
    std::vector<const Spectrum *> specs{&spec};

    ChannelPowerModel model;
    model.setAutoCentre(false);
    model.setCentre_Hz(100.0 * kMHz);
    model.setMainBandwidth_Hz(10.0 * kMHz);
    model.setAdjacentBandwidth_Hz(10.0 * kMHz);
    model.setChannelSpacing_Hz(20.0 * kMHz);
    model.measure(specs, 0.0, 200.0 * kMHz);

    const auto &result = model.result();
    REQUIRE(result.status == ChannelPowerModel::Status::Measured);
    // 10 MHz main band at 1 MHz spacing holds 11 bin centres (95..105 MHz).
    CHECK(result.main.power_dBm == Catch::Approx(10.0 * std::log10(density * 11.0 * kMHz) + 30.0));
    // Both adjacent bands hold the same power, so the ratio is 0 dBc.
    CHECK(result.aclr_lower_dBc == Catch::Approx(0.0).margin(1e-9));
    CHECK(result.aclr_upper_dBc == Catch::Approx(0.0).margin(1e-9));
    CHECK(result.aclr_worst_dBc == Catch::Approx(0.0).margin(1e-9));

    model.setMainBandwidth_Hz(20.0 * kMHz);
    model.setChannelSpacing_Hz(30.0 * kMHz);
    model.measure(specs, 0.0, 200.0 * kMHz);
    // 21 bins (90..110 MHz): twice the 11-bin power, +3.01 dB.
    const double expected = 10.0 * std::log10(density * 21.0 * kMHz) + 30.0;
    CHECK(model.result().main.power_dBm == Catch::Approx(expected).margin(1e-9));
}

TEST_CASE("a manual centre is used when auto-centring is off") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 101);
    addTone(spec, 10.0 * kMHz, -10.0);
    addTone(spec, 50.0 * kMHz, -40.0);
    std::vector<const Spectrum *> specs{&spec};

    ChannelPowerModel model;
    model.setAutoCentre(false);
    model.setCentre_Hz(50.0 * kMHz);
    model.setMainBandwidth_Hz(2.0 * kMHz);
    model.setAdjacentBandwidth_Hz(2.0 * kMHz);
    model.setChannelSpacing_Hz(5.0 * kMHz);
    model.measure(specs, 0.0, 100.0 * kMHz);

    REQUIRE(model.result().status == ChannelPowerModel::Status::Measured);
    CHECK(model.result().centre_Hz == Catch::Approx(50.0 * kMHz));
    CHECK(model.result().main.power_dBm == Catch::Approx(-40.0));
}

TEST_CASE("overlapping main and adjacent bands are refused") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 101);
    std::vector<const Spectrum *> specs{&spec};

    ChannelPowerModel model;
    model.setAutoCentre(false);
    model.setCentre_Hz(50.0 * kMHz);
    model.setMainBandwidth_Hz(10.0 * kMHz);
    model.setAdjacentBandwidth_Hz(10.0 * kMHz);
    model.setChannelSpacing_Hz(5.0 * kMHz); // < (10 + 10) / 2
    model.measure(specs, 0.0, 100.0 * kMHz);

    CHECK(model.result().status == ChannelPowerModel::Status::InvalidBands);
}

TEST_CASE("a channel band outside the span is reported, not clamped") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 101);
    addTone(spec, 10.0 * kMHz, -10.0);
    std::vector<const Spectrum *> specs{&spec};

    ChannelPowerModel model;
    model.setAutoCentre(false);
    model.setCentre_Hz(10.0 * kMHz);
    model.setMainBandwidth_Hz(2.0 * kMHz);
    model.setAdjacentBandwidth_Hz(2.0 * kMHz);
    model.setChannelSpacing_Hz(5.0 * kMHz);
    model.measure(specs, 0.0, 12.0 * kMHz); // upper band ends at 16 MHz

    CHECK(model.result().status == ChannelPowerModel::Status::OutOfSpan);
}

TEST_CASE("missing or silent inputs report a status") {
    ChannelPowerModel model;
    model.measure({}, 0.0, 100.0 * kMHz);
    CHECK(model.result().status == ChannelPowerModel::Status::NeedSpectrum);

    Spectrum noise_only = makeSpectrum(0.0, kMHz, 101);
    std::vector<const Spectrum *> noise_specs{&noise_only};
    model.measure(noise_specs, 0.0, 100.0 * kMHz);
    CHECK(model.result().status == ChannelPowerModel::Status::NoCentre);

    Spectrum silent = makeSpectrum(0.0, kMHz, 101);
    addTone(silent, 90.0 * kMHz, -10.0);
    std::vector<const Spectrum *> silent_specs{&silent};
    model.setAutoCentre(false);
    model.setCentre_Hz(10.0 * kMHz);
    model.setMainBandwidth_Hz(2.0 * kMHz);
    model.setAdjacentBandwidth_Hz(2.0 * kMHz);
    model.setChannelSpacing_Hz(5.0 * kMHz);
    model.measure(silent_specs, 0.0, 100.0 * kMHz);
    CHECK(model.result().status == ChannelPowerModel::Status::NoPower);
}

TEST_CASE("all selected spectra contribute to the band powers") {
    Spectrum first = makeSpectrum(0.0, kMHz, 101);
    addTone(first, 10.0 * kMHz, -10.0); // 0.1 mW = 1e-4 W
    Spectrum second = makeSpectrum(0.0, kMHz, 101);
    addTone(second, 10.0 * kMHz, -10.0, 90.0); // same power, in phase quadrature: no cancellation
    std::vector<const Spectrum *> specs{&first, &second};

    ChannelPowerModel model;
    model.setMainBandwidth_Hz(2.0 * kMHz);
    model.setAdjacentBandwidth_Hz(2.0 * kMHz);
    model.setChannelSpacing_Hz(5.0 * kMHz);
    model.measure(specs, 0.0, 100.0 * kMHz);

    REQUIRE(model.result().status == ChannelPowerModel::Status::Measured);
    // Power sum, not phasor sum: two -10 dBm sources read -6.9897 dBm.
    CHECK(model.result().main.power_dBm == Catch::Approx(-6.9897000434).margin(1e-9));
}
