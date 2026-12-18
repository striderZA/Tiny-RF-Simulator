#include "adc_engine.h"
#include "common.h"
#include "node_graph_engine.h"
#include "spectrum.h"

#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>

// Dirty-path ADC update with a realistic pre-decimation input: a grid spanning +/-3 Fs (so
// zones m = -3..3 fold into the modeled span), 64 tones and flat input noise. Each timed call
// changes the ADC NSD so the engine recomputes instead of taking the clean early return.
namespace {
constexpr double kBenchFs = 1e9;

Spectrum makeBenchInput() {
    constexpr std::size_t n = 6001;
    Spectrum s;
    s.frequencies.resize(n);
    const double f_lo = -3.0 * kBenchFs;
    const double df = (-2.0 * f_lo) / static_cast<double>(n - 1);
    for (std::size_t i = 0; i < n; ++i)
        s.frequencies[i] = f_lo + static_cast<double>(i) * df;
    s.noise_W.assign(n, 1e-20);
    s.noise_added_W.assign(n, 0.0);
    s.noise_total_W.assign(n, 1e-20);
    for (int t = 0; t < 64; ++t)
        s.tones.push_back({(0.013 + 0.09 * t) * kBenchFs, -30.0, 0.0});
    return s;
}
} // namespace

TEST_CASE("Benchmark: AdcEngine decimation fold cost", "[bench][adc]") {
    const Spectrum input = makeBenchInput();
    NodeGraphEngine graph;
    AdcEngine adc(0, graph);
    adc.setFs_Hz(kBenchFs);
    adc.node().inputs[0] = &input;

    SECTION("D = 2") {
        adc.setDecimation(2);
        bool toggle = false;
        BENCHMARK("ADC update dirty D=2") {
            adc.setNsd_dBm_per_Hz(toggle ? -155.0 : -155.5);
            toggle = !toggle;
            adc.update(0.0);
        };
    }
    SECTION("D = 4") {
        adc.setDecimation(4);
        bool toggle = false;
        BENCHMARK("ADC update dirty D=4") {
            adc.setNsd_dBm_per_Hz(toggle ? -155.0 : -155.5);
            toggle = !toggle;
            adc.update(0.0);
        };
    }
    SECTION("D = 8") {
        adc.setDecimation(8);
        bool toggle = false;
        BENCHMARK("ADC update dirty D=8") {
            adc.setNsd_dBm_per_Hz(toggle ? -155.0 : -155.5);
            toggle = !toggle;
            adc.update(0.0);
        };
    }
}

// Same input, with the finite decimation filter on: every fold k inside the sampled band is
// weighted, so the cost difference against the ideal case above is the decimation fold cost.
TEST_CASE("Benchmark: AdcEngine finite decimation fold cost", "[bench][adc]") {
    const Spectrum input = makeBenchInput();
    NodeGraphEngine graph;
    AdcEngine adc(1, graph);
    adc.setFs_Hz(kBenchFs);
    adc.setDecimationFilterEnabled(true);
    adc.setDecimationTransition_Hz(50e6);
    adc.node().inputs[0] = &input;

    SECTION("D = 2") {
        adc.setDecimation(2.0);
        bool toggle = false;
        BENCHMARK("ADC update dirty finite D=2") {
            adc.setNsd_dBm_per_Hz(toggle ? -155.0 : -155.5);
            toggle = !toggle;
            adc.update(0.0);
        };
    }
    SECTION("D = 4") {
        adc.setDecimation(4.0);
        bool toggle = false;
        BENCHMARK("ADC update dirty finite D=4") {
            adc.setNsd_dBm_per_Hz(toggle ? -155.0 : -155.5);
            toggle = !toggle;
            adc.update(0.0);
        };
    }
    SECTION("D = 8") {
        adc.setDecimation(8.0);
        bool toggle = false;
        BENCHMARK("ADC update dirty finite D=8") {
            adc.setNsd_dBm_per_Hz(toggle ? -155.0 : -155.5);
            toggle = !toggle;
            adc.update(0.0);
        };
    }
}
