// ADC DDC configuration contract:
// decimation is a real ratio in [1, 8] (fractional allowed, stored as given) and sets
// fs_out = Fs/D; the NCO fraction clamps to [-0.5, +0.5] and tunes tones to
// alias(f_in - f_NCO) inside the +/-Fs/(2D) complex passband; input noise is
// sampled from the single-sided [0, Fs/2) grid with negative aliases mirrored.
// Legacy JSON without DDC keys keeps compatibility defaults D=2, NCO=+0.25.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>

#include "adc_engine.h"
#include "node_graph_engine.h"

using Catch::Approx;
static constexpr double Fs = 1e9;

// ---- helpers ----

// Builds a frequency grid over 0..Fs/2 and initializes the noise vectors,
// matching the input shape the ADC's DDC expects.
static Spectrum makeInput(int n_bins) {
    Spectrum s;
    s.frequencies.resize(n_bins);
    double df = (Fs / 2.0) / (n_bins - 1);
    for (int i = 0; i < n_bins; ++i)
        s.frequencies[i] = i * df;
    s.noise_W.assign(n_bins, 1e-20);
    s.noise_added_W.assign(n_bins, 0.0);
    s.noise_total_W.assign(n_bins, 1e-20);
    return s;
}

// ---- tests ----

TEST_CASE("ADC DDC output rate and grid follow decimation", "[adc][config]") {
    NodeGraphEngine graph;
    for (int d : {1, 2, 4, 8}) {
        INFO("decimation=" << d);
        AdcEngine adc(100 + d, graph);
        adc.setFs_Hz(Fs);
        adc.setDecimation(d);
        adc.setNcoFsFraction(0.0);

        Spectrum in = makeInput(101);
        adc.node().inputs[0] = &in;
        adc.update(0.0);

        const auto &out = adc.node().outputs[0];
        REQUIRE(out.fs_Hz == Approx(Fs / d));
        REQUIRE(out.is_complex_baseband);
        REQUIRE(out.frequencies.size() >= 2);
        double df = out.frequencies[1] - out.frequencies[0];
        REQUIRE(out.frequencies.front() == Approx(-Fs / (2.0 * d) + df / 2.0).margin(1e-6));
        REQUIRE(out.frequencies.back() < Fs / (2.0 * d));
    }
}

TEST_CASE("ADC DDC positive NCO tunes complex tone to DC", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(2, graph);
    adc.setFs_Hz(Fs);
    adc.setDecimation(4);
    adc.setNcoFsFraction(0.125); // f_NCO = 125 MHz

    Spectrum in = makeInput(101);
    in.is_complex_baseband = true;
    in.tones.push_back({125e6, -10.0, 30.0});

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == Approx(0.0).margin(1.0));
    REQUIRE(out.tones[0].power_dBm == Approx(-10.0));
    REQUIRE(out.tones[0].phase_deg == Approx(30.0));
}

TEST_CASE("ADC DDC NCO plus decimation drops out-of-band complex tone", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(3, graph);
    adc.setFs_Hz(Fs);
    adc.setDecimation(4);
    adc.setNcoFsFraction(0.125); // passband is [-Fs/8, Fs/8) = [-125, 125) MHz

    Spectrum in = makeInput(101);
    in.is_complex_baseband = true;
    // 300 MHz - f_NCO = 175 MHz, outside the D=4 output Nyquist span.
    in.tones.push_back({300e6, -10.0, 0.0});

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    REQUIRE(out.tones.empty());
}

TEST_CASE("ADC DDC empty input reports decimated fs", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(4, graph);
    adc.setFs_Hz(Fs);
    adc.setDecimation(8);

    adc.node().inputs[0] = nullptr;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    REQUIRE(out.frequencies.empty());
    REQUIRE(out.fs_Hz == Approx(Fs / 8.0));
}

TEST_CASE("ADC decimation setter keeps fractional and integer ratios in [1, 8]", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(5, graph);

    for (double d : {1.0, 1.5, 2.0, 3.0, 4.0, 8.0}) {
        adc.setDecimation(d);
        REQUIRE(adc.decimation() == d);
    }
    adc.setDecimation(0.2);
    REQUIRE(adc.decimation() == 1.0);
    adc.setDecimation(12.0);
    REQUIRE(adc.decimation() == 8.0);
}

TEST_CASE("ADC NCO fraction setter accepts normalized bounds", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(6, graph);

    adc.setNcoFsFraction(-0.5);
    REQUIRE(adc.ncoFsFraction() == Approx(-0.5));

    adc.setNcoFsFraction(0.5);
    REQUIRE(adc.ncoFsFraction() == Approx(0.5));
}

TEST_CASE("ADC DDC configuration serialization round trip", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine src(7, graph);
    src.setFs_Hz(Fs);
    src.setNsd_dBm_per_Hz(-150.0);
    src.setDecimation(8);
    src.setNcoFsFraction(-0.125);

    nlohmann::json j = src.serialize();

    AdcEngine dst(8, graph);
    dst.deserialize(j);
    REQUIRE(dst.fs_Hz() == Approx(Fs));
    REQUIRE(dst.nsd_dBm_per_Hz() == Approx(-150.0));
    REQUIRE(dst.decimation() == 8);
    REQUIRE(dst.ncoFsFraction() == Approx(-0.125));
}

TEST_CASE("ADC DDC legacy JSON gets compatibility defaults", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(9, graph);
    adc.deserialize(nlohmann::json{{"sample_rate_Hz", Fs}, {"nsd_dBm_per_Hz", -150.0}});

    REQUIRE(adc.fs_Hz() == Approx(Fs));
    REQUIRE(adc.nsd_dBm_per_Hz() == Approx(-150.0));
    REQUIRE(adc.decimation() == 2);
    REQUIRE(adc.ncoFsFraction() == Approx(0.25));
}

TEST_CASE("ADC DDC legacy JSON resets compatibility defaults", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(14, graph);
    adc.setDecimation(8);
    adc.setNcoFsFraction(-0.4);

    adc.deserialize(nlohmann::json{{"sample_rate_Hz", Fs}, {"nsd_dBm_per_Hz", -150.0}});

    REQUIRE(adc.decimation() == 2);
    REQUIRE(adc.ncoFsFraction() == Approx(0.25));
}

TEST_CASE("ADC DDC persisted sample rate uses setter validation", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(15, graph);

    adc.deserialize(nlohmann::json{{"sample_rate_Hz", 0.0}});
    REQUIRE(adc.fs_Hz() == Approx(1.0));

    adc.deserialize(nlohmann::json{{"sample_rate_Hz", -1e9}});
    REQUIRE(adc.fs_Hz() == Approx(1.0));
}

TEST_CASE("ADC DDC invalid JSON values normalize", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(10, graph);
    adc.deserialize(nlohmann::json{{"sample_rate_Hz", Fs},
                                   {"nsd_dBm_per_Hz", -150.0},
                                   {"decimation", 6},
                                   {"nco_fs_fraction", 0.7}});

    // D=6 is a valid real ratio in [1, 8] and is kept; NCO=0.7 is clamped to 0.5.
    REQUIRE(adc.decimation() == 6.0);
    REQUIRE(adc.ncoFsFraction() == Approx(0.5));
}

TEST_CASE("ADC DDC wrapped complex tone re-aliases after NCO mixing", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(11, graph);
    adc.setFs_Hz(Fs);
    adc.setDecimation(2);
    adc.setNcoFsFraction(0.4); // f_NCO = 400 MHz

    Spectrum in = makeInput(101);
    in.is_complex_baseband = true;
    // -400 MHz - 400 MHz = -800 MHz wraps to +200 MHz, inside the D=2 passband.
    in.tones.push_back({-400e6, -10.0, 30.0});

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == Approx(200e6).margin(1.0));
    REQUIRE(out.tones[0].power_dBm == Approx(-10.0));
    REQUIRE(out.tones[0].phase_deg == Approx(30.0));
}

TEST_CASE("ADC DDC negative NCO tunes negative tone to DC", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(12, graph);
    adc.setFs_Hz(Fs);
    adc.setDecimation(4);
    adc.setNcoFsFraction(-0.125); // f_NCO = -125 MHz

    Spectrum in = makeInput(101);
    in.is_complex_baseband = true;
    in.tones.push_back({-125e6, -10.0, 30.0});

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == Approx(0.0).margin(1.0));
    REQUIRE(out.tones[0].power_dBm == Approx(-10.0));
    REQUIRE(out.tones[0].phase_deg == Approx(30.0));
}

TEST_CASE("ADC DDC negative alias mirrors single-sided noise lookup", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine adc(13, graph);
    adc.setFs_Hz(Fs);
    adc.setDecimation(2);
    adc.setNcoFsFraction(-0.25); // f_NCO = -250 MHz

    Spectrum in = makeInput(101); // single-sided grid 0..500 MHz, df = 5 MHz
    in.noise_total_W.assign(in.noise_total_W.size(), 1e-20);
    in.noise_total_W[20] = 1e-9; // shaped bump at +100 MHz

    adc.node().inputs[0] = &in;
    adc.update(0.0);

    const auto &out = adc.node().outputs[0];
    // Output bin at +150 MHz samples f_a = 150 - 250 = -100 MHz, mirrored to
    // +100 MHz: it must see the bump. Without the mirror it lands on the 0 Hz bin.
    int bin_150 = 0;
    double best = std::numeric_limits<double>::max();
    for (size_t i = 0; i < out.frequencies.size(); ++i) {
        if (std::abs(out.frequencies[i] - 150e6) < best) {
            best = std::abs(out.frequencies[i] - 150e6);
            bin_150 = static_cast<int>(i);
        }
    }
    REQUIRE(out.noise_W[bin_150] == Approx(0.5e-9));
}

TEST_CASE("ADC decimation keeps integer encoding for integral ratios", "[adc][config]") {
    NodeGraphEngine graph;
    AdcEngine legacy(15, graph);
    legacy.deserialize(nlohmann::json{{"sample_rate_Hz", Fs}, {"decimation", 4}});
    REQUIRE(legacy.decimation() == 4.0);
    const nlohmann::json legacy_out = legacy.serialize();
    REQUIRE(legacy_out.at("decimation").is_number_integer());
    REQUIRE(legacy_out.at("decimation").get<int>() == 4);

    AdcEngine fractional(16, graph);
    fractional.setDecimation(1.5);
    const nlohmann::json fractional_out = fractional.serialize();
    REQUIRE(fractional_out.at("decimation").is_number_float());
    REQUIRE(fractional_out.at("decimation").get<double>() == Approx(1.5));
}
