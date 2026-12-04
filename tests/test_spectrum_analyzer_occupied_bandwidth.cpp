#include "spectrum_analyzer_occupied_bandwidth.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

// Occupied bandwidth: the narrowest band that holds the chosen fraction of the selected
// source's stored power. Tones are coherent groups; noise is density times bin width, so
// the result does not depend on the analyzer's RBW-normalized display trace.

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

void addTone(Spectrum &spec, double frequency_Hz, double power_dBm) {
    spec.tones.push_back({frequency_Hz, power_dBm, 0.0, false});
}

} // namespace

TEST_CASE("occupied bandwidth starts hidden at 99 percent") {
    OccupiedBandwidthModel model;
    REQUIRE_FALSE(model.visible());
    CHECK(model.fraction() == Catch::Approx(0.99));
    model.setVisible(true);
    REQUIRE(model.visible());
}

TEST_CASE("two equal tones give the band between them") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 51);
    addTone(spec, 10.0 * kMHz, -10.0);
    addTone(spec, 20.0 * kMHz, -10.0);
    std::vector<const Spectrum *> specs{&spec};

    OccupiedBandwidthModel model;
    model.measure(specs, 0.0, 50.0 * kMHz);

    const auto &result = model.result();
    REQUIRE(result.status == OccupiedBandwidthModel::Status::Measured);
    CHECK(result.lower_edge_Hz == Catch::Approx(10.0 * kMHz));
    CHECK(result.upper_edge_Hz == Catch::Approx(20.0 * kMHz));
    CHECK(result.occupied_bandwidth_Hz == Catch::Approx(10.0 * kMHz));
    CHECK(result.total_power_dBm == Catch::Approx(-6.9897000434).margin(1e-9));
}

TEST_CASE("a single tone has zero occupied bandwidth") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 51);
    addTone(spec, 25.0 * kMHz, -10.0);
    std::vector<const Spectrum *> specs{&spec};

    OccupiedBandwidthModel model;
    model.measure(specs, 0.0, 50.0 * kMHz);

    REQUIRE(model.result().status == OccupiedBandwidthModel::Status::Measured);
    CHECK(model.result().occupied_bandwidth_Hz == Catch::Approx(0.0).margin(1e-9));
    CHECK(model.result().lower_edge_Hz == Catch::Approx(25.0 * kMHz));
    CHECK(model.result().upper_edge_Hz == Catch::Approx(25.0 * kMHz));
}

TEST_CASE("a uniform noise band reads the fraction of bins it must contain") {
    // 101 equal bins (0..100 MHz). 99% needs 100 of them, so the width is 99 MHz.
    Spectrum spec = makeSpectrum(0.0, kMHz, 101, 1.0e-15);
    std::vector<const Spectrum *> specs{&spec};

    OccupiedBandwidthModel model;
    model.measure(specs, 0.0, 100.0 * kMHz);

    REQUIRE(model.result().status == OccupiedBandwidthModel::Status::Measured);
    CHECK(model.result().occupied_bandwidth_Hz == Catch::Approx(99.0 * kMHz));
    CHECK(model.result().lower_edge_Hz == Catch::Approx(0.0).margin(1e-6));
    CHECK(model.result().upper_edge_Hz == Catch::Approx(99.0 * kMHz));
}

TEST_CASE("the requested fraction selects the narrowing window") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 51);
    addTone(spec, 10.0 * kMHz, -10.0);
    addTone(spec, 20.0 * kMHz, -10.0);
    addTone(spec, 30.0 * kMHz, -10.0);
    addTone(spec, 40.0 * kMHz, -10.0);
    std::vector<const Spectrum *> specs{&spec};

    OccupiedBandwidthModel model;
    model.setFraction(0.5);
    model.measure(specs, 0.0, 50.0 * kMHz);
    REQUIRE(model.result().status == OccupiedBandwidthModel::Status::Measured);
    // Half of four equal tones is two tones: the width is one 10 MHz step.
    CHECK(model.result().occupied_bandwidth_Hz == Catch::Approx(10.0 * kMHz));

    model.setFraction(1.0);
    model.measure(specs, 0.0, 50.0 * kMHz);
    CHECK(model.result().occupied_bandwidth_Hz == Catch::Approx(30.0 * kMHz));
}

TEST_CASE("the span excludes content outside it") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 101);
    addTone(spec, 10.0 * kMHz, -10.0);
    addTone(spec, 90.0 * kMHz, -10.0);
    std::vector<const Spectrum *> specs{&spec};

    OccupiedBandwidthModel model;
    model.measure(specs, 0.0, 50.0 * kMHz);

    REQUIRE(model.result().status == OccupiedBandwidthModel::Status::Measured);
    CHECK(model.result().occupied_bandwidth_Hz == Catch::Approx(0.0).margin(1e-9));
    CHECK(model.result().total_power_dBm == Catch::Approx(-10.0));
}

TEST_CASE("invalid fractions, spans, and silent inputs report a status") {
    Spectrum spec = makeSpectrum(0.0, kMHz, 51);
    addTone(spec, 10.0 * kMHz, -10.0);
    std::vector<const Spectrum *> specs{&spec};

    OccupiedBandwidthModel model;
    model.measure({}, 0.0, 50.0 * kMHz);
    CHECK(model.result().status == OccupiedBandwidthModel::Status::NeedSpectrum);

    model.setFraction(0.0);
    model.measure(specs, 0.0, 50.0 * kMHz);
    CHECK(model.result().status == OccupiedBandwidthModel::Status::InvalidFraction);

    model.setFraction(1.5);
    model.measure(specs, 0.0, 50.0 * kMHz);
    CHECK(model.result().status == OccupiedBandwidthModel::Status::InvalidFraction);

    model.setFraction(0.99);
    model.measure(specs, 50.0 * kMHz, 10.0 * kMHz);
    CHECK(model.result().status == OccupiedBandwidthModel::Status::InvalidSpan);

    Spectrum silent = makeSpectrum(0.0, kMHz, 51);
    std::vector<const Spectrum *> silent_specs{&silent};
    model.measure(silent_specs, 0.0, 50.0 * kMHz);
    CHECK(model.result().status == OccupiedBandwidthModel::Status::NoPower);
}

TEST_CASE("all selected spectra contribute their power") {
    Spectrum first = makeSpectrum(0.0, kMHz, 51);
    addTone(first, 10.0 * kMHz, -10.0);
    Spectrum second = makeSpectrum(0.0, kMHz, 51);
    addTone(second, 10.0 * kMHz, -10.0);
    std::vector<const Spectrum *> specs{&first, &second};

    OccupiedBandwidthModel model;
    model.measure(specs, 0.0, 50.0 * kMHz);

    REQUIRE(model.result().status == OccupiedBandwidthModel::Status::Measured);
    CHECK(model.result().occupied_bandwidth_Hz == Catch::Approx(0.0).margin(1e-9));
    CHECK(model.result().total_power_dBm == Catch::Approx(-6.9897000434).margin(1e-9));
}
