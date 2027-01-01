#include "mismatch_analysis.h"
#include "s_parameter_data.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <numbers>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using Catch::Approx;

namespace {

namespace fs = std::filesystem;

struct Matrix {
    std::complex<double> s11;
    std::complex<double> s21;
    std::complex<double> s12;
    std::complex<double> s22;
};

std::string touchstoneText(const std::vector<double> &frequencies_Hz,
                           const std::vector<Matrix> &matrices) {
    std::ostringstream out;
    out << "# Hz S RI R 50\n";
    out << std::fixed << std::setprecision(12);
    for (std::size_t i = 0; i < frequencies_Hz.size(); ++i) {
        const Matrix &m = matrices[i];
        out << frequencies_Hz[i] << " " << m.s11.real() << " " << m.s11.imag() << " "
            << m.s21.real() << " " << m.s21.imag() << " " << m.s12.real() << " " << m.s12.imag()
            << " " << m.s22.real() << " " << m.s22.imag() << "\n";
    }
    return out.str();
}

mismatch_analysis::Block
makeTestBlock(const std::string &label, const std::vector<double> &frequencies_Hz,
              const std::vector<Matrix> &matrices,
              std::vector<mismatch_analysis::NoiseParameterPoint> noise = {},
              bool has_reflection = true) {
    SParameterData data;
    REQUIRE(data.loadBytes(touchstoneText(frequencies_Hz, matrices), label + ".s2p"));
    return mismatch_analysis::makeBlock(label, label + ".s2p", data, has_reflection,
                                        std::move(noise));
}

struct NoisePoint {
    double fmin_dB;
    double gamma_mag;
    double gamma_angle_deg;
    double rn_ohm;
};

mismatch_analysis::NoiseParameterPoint noiseRow(double frequency_Hz, const NoisePoint &n) {
    mismatch_analysis::NoiseParameterPoint point;
    point.frequency_Hz = frequency_Hz;
    point.fmin_dB = n.fmin_dB;
    point.gamma_opt_magnitude = n.gamma_mag;
    point.gamma_opt_angle_deg = n.gamma_angle_deg;
    point.rn_ohm = n.rn_ohm;
    return point;
}

// Standard noise-factor formula in reflection-coefficient form.
double expectedNoiseFactor(const NoisePoint &n, double source_R, double source_X) {
    const std::complex<double> source_impedance(source_R, source_X);
    const std::complex<double> gamma_s = (source_impedance - 50.0) / (source_impedance + 50.0);
    const double radians = n.gamma_angle_deg * std::numbers::pi / 180.0;
    const std::complex<double> gamma_opt(n.gamma_mag * std::cos(radians),
                                         n.gamma_mag * std::sin(radians));
    const double fmin = std::pow(10.0, n.fmin_dB / 10.0);
    const double term = 4.0 * n.rn_ohm / 50.0 * std::norm(gamma_s - gamma_opt) /
                        ((1.0 - std::norm(gamma_s)) * std::norm(1.0 + gamma_opt));
    return fmin + term;
}

struct TempDir {
    TempDir()
        : path(fs::temp_directory_path() / ("mismatch_analysis_" + test_temp_paths::processTag() +
                                            "_" + std::to_string(++s_counter))) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    void write(const std::string &name, const std::string &contents) const {
        std::ofstream out(path / name, std::ios::binary);
        out << contents;
    }
    fs::path path;
    static inline int s_counter = 0;
};

} // namespace

TEST_CASE("Mismatch cascade reports single-block 50-ohm gain and port match", "[mismatch]") {
    const std::vector<double> frequencies = {1.0e9, 2.0e9};
    const Matrix s{{0.2, 0.0}, {0.8, 0.0}, {0.05, 0.0}, {0.1, 0.0}};
    const mismatch_analysis::Block block = makeTestBlock("DUT", frequencies, {s, s}, {}, true);
    REQUIRE(block.loaded());

    const auto result = mismatch_analysis::cascade({block}, frequencies);
    REQUIRE(result.computable);
    REQUIRE(result.points.size() == 2);
    for (const auto &point : result.points) {
        CHECK(point.transducer_gain_dB == Approx(20.0 * std::log10(0.8)).margin(1e-9));
        CHECK(point.input_return_loss_dB == Approx(-20.0 * std::log10(0.2)).margin(1e-9));
        CHECK(point.output_return_loss_dB == Approx(20.0).margin(1e-9));
        CHECK(point.input_vswr == Approx(1.5).margin(1e-9));
        CHECK(point.output_vswr == Approx(1.1 / 0.9).margin(1e-9));
        const double mismatch_loss = -10.0 * std::log10(1.0 - 0.1 * 0.1);
        CHECK(point.mismatch_loss_dB == Approx(mismatch_loss).margin(1e-9));
        CHECK(point.available_gain_dB ==
              Approx(point.transducer_gain_dB + mismatch_loss).margin(1e-9));
        CHECK(point.forward_gain_sum_dB == Approx(point.transducer_gain_dB).margin(1e-9));
        CHECK(point.interstage_mismatch_dB == Approx(0.0).margin(1e-9));
        CHECK_FALSE(point.flags.missing_s11);
        CHECK_FALSE(point.flags.missing_s22);
        CHECK_FALSE(point.flags.out_of_band);
        CHECK(point.flags.noise_parameters_missing);
        CHECK(std::isnan(point.noise_figure_dB));
    }
    REQUIRE(result.warnings.size() == 1);
    CHECK(result.warnings.front().find("Noise parameters are missing") != std::string::npos);
}

TEST_CASE("Mismatch cascade power-wave star product includes interstage mismatch", "[mismatch]") {
    const std::vector<double> frequencies = {1.0e9};
    const double r = 0.2;
    const double t = 0.8;
    const Matrix s{{r, 0.0}, {t, 0.0}, {t, 0.0}, {r, 0.0}};
    const auto result = mismatch_analysis::cascade(
        {makeTestBlock("A", frequencies, {s}), makeTestBlock("B", frequencies, {s})}, frequencies);
    REQUIRE(result.computable);
    REQUIRE(result.points.size() == 1);
    const auto &point = result.points.front();
    const double denominator = 1.0 - r * r;
    const double s21_total = t * t / denominator;
    const double s11_total = r + t * r * t / denominator;
    const double expected_gain = 20.0 * std::log10(s21_total);
    CHECK(point.transducer_gain_dB == Approx(expected_gain).margin(1e-9));
    CHECK(point.forward_gain_sum_dB == Approx(2.0 * 20.0 * std::log10(t)).margin(1e-9));
    CHECK(point.interstage_mismatch_dB ==
          Approx(point.transducer_gain_dB - point.forward_gain_sum_dB).margin(1e-9));
    CHECK(point.input_return_loss_dB == Approx(-20.0 * std::log10(s11_total)).margin(1e-9));
    CHECK(point.output_return_loss_dB == Approx(-20.0 * std::log10(s11_total)).margin(1e-9));
    CHECK(point.input_vswr == Approx((1.0 + s11_total) / (1.0 - s11_total)).margin(1e-9));
    const double expected_loss = -10.0 * std::log10(1.0 - s11_total * s11_total);
    CHECK(point.mismatch_loss_dB == Approx(expected_loss).margin(1e-9));
    CHECK(point.available_gain_dB == Approx(point.transducer_gain_dB + expected_loss).margin(1e-9));
}

TEST_CASE("Mismatch cascade flags out-of-band points and missing reflection data", "[mismatch]") {
    const Matrix s{{0.2, 0.0}, {0.8, 0.0}, {0.05, 0.0}, {0.1, 0.0}};
    const mismatch_analysis::Block band_block = makeTestBlock("Band", {1.0e9, 2.0e9}, {s, s});
    const auto result = mismatch_analysis::cascade({band_block}, {0.5e9, 1.5e9, 2.5e9});
    REQUIRE(result.computable);
    REQUIRE(result.points.size() == 3);
    CHECK(result.points[0].flags.out_of_band);
    CHECK_FALSE(result.points[1].flags.out_of_band);
    CHECK(result.points[2].flags.out_of_band);
    // Edge-held values are still reported; the flag is the warning.
    CHECK(std::isfinite(result.points[0].transducer_gain_dB));
    CHECK(std::isfinite(result.points[2].transducer_gain_dB));
    bool has_out_of_band_warning = false;
    for (const std::string &warning : result.warnings)
        has_out_of_band_warning = has_out_of_band_warning ||
                                  warning.find("outside at least one stage") != std::string::npos;
    CHECK(has_out_of_band_warning);

    // A gain-only block (S11/S12/S22 placeholders) is flagged for missing reflection data.
    const mismatch_analysis::Block gain_only =
        mismatch_analysis::makeGainBlock("Gain", "(idealized)", {1.0e9}, {2.0});
    const auto gain_result = mismatch_analysis::cascade({gain_only}, {1.0e9});
    REQUIRE(gain_result.computable);
    const auto &point = gain_result.points.front();
    CHECK(point.transducer_gain_dB == Approx(20.0 * std::log10(2.0)).margin(1e-9));
    CHECK(point.available_gain_dB == Approx(point.transducer_gain_dB).margin(1e-9));
    CHECK(point.mismatch_loss_dB == Approx(0.0).margin(1e-9));
    CHECK(std::isinf(point.input_return_loss_dB));
    CHECK(std::isinf(point.output_return_loss_dB));
    CHECK(point.input_vswr == Approx(1.0));
    CHECK(point.output_vswr == Approx(1.0));
    CHECK(point.flags.missing_s11);
    CHECK(point.flags.missing_s22);
    CHECK(point.flags.noise_parameters_missing);
    CHECK(gain_result.stages.front().has_s11 == false);
    CHECK(gain_result.stages.front().has_s22 == false);
}

TEST_CASE("Mismatch cascade loads part JSON data files and noise tables", "[mismatch]") {
    TempDir dir;
    const Matrix s{{0.1, 0.0}, {0.7, 0.0}, {0.02, 0.0}, {0.15, 0.0}};
    dir.write("part.s2p", touchstoneText({1.0e9, 2.0e9}, {s, s}));
    dir.write("part.json", R"({
      "schema_version": 2,
      "type": "amplifier",
      "part_number": "TEST-AMP",
      "parameters": {"gain_dB": 16.9, "nf_dB": 1.2},
      "data_files": [{"type": "s_parameters", "path": "part.s2p"}],
      "noise_parameters": [
        {"frequency_Hz": 2e9, "fmin_dB": 1.4, "gamma_opt_mag": 0.3, "gamma_opt_angle_deg": -30, "rn_ohm": 12},
        {"frequency_Hz": 1e9, "fmin_dB": 1.0, "gamma_opt_mag": 0.2, "gamma_opt_angle_deg": 20, "rn_ohm": 10}
      ]
    })");
    const mismatch_analysis::Block block =
        mismatch_analysis::loadBlock((dir.path / "part.json").string());
    REQUIRE(block.loaded());
    CHECK(block.label == "TEST-AMP");
    CHECK(block.from_part_json);
    CHECK(block.source_path == (dir.path / "part.json").string());
    CHECK(block.data_path == (dir.path / "part.s2p").string());
    CHECK(block.has_s11);
    CHECK(block.has_s22);
    REQUIRE(block.noise_parameters.size() == 2);
    CHECK(block.noise_parameters[0].frequency_Hz == Approx(1.0e9));
    CHECK(block.noise_parameters[1].frequency_Hz == Approx(2.0e9));

    // The Touchstone path loads directly with the file stem as its default label.
    const mismatch_analysis::Block direct =
        mismatch_analysis::loadBlock((dir.path / "part.s2p").string());
    REQUIRE(direct.loaded());
    CHECK_FALSE(direct.from_part_json);
    CHECK(direct.label == "part");

    // Missing data file, missing s_parameters entry, and escaping paths are errors.
    dir.write("no_data.json", R"({"type":"amplifier","part_number":"NODATA","parameters":{}})");
    const mismatch_analysis::Block no_data =
        mismatch_analysis::loadBlock((dir.path / "no_data.json").string());
    CHECK_FALSE(no_data.loaded());
    CHECK(no_data.error.find("s_parameters") != std::string::npos);

    dir.write("escape.json",
              R"({"type":"amplifier","part_number":"ESC","parameters":{},"data_files":[
                  {"type":"s_parameters","path":"../outside.s2p"}]})");
    const mismatch_analysis::Block escape =
        mismatch_analysis::loadBlock((dir.path / "escape.json").string());
    CHECK_FALSE(escape.loaded());
    CHECK(escape.error.find("outside") != std::string::npos);

    dir.write("broken.json", "{ not valid json");
    const mismatch_analysis::Block broken =
        mismatch_analysis::loadBlock((dir.path / "broken.json").string());
    CHECK_FALSE(broken.loaded());
    CHECK_FALSE(broken.error.empty());
}

TEST_CASE("Mismatch cascade noise figure follows Fmin/Gamma_opt/Rn and source impedance",
          "[mismatch]") {
    const std::vector<double> frequencies = {1.0e9};
    const Matrix s{{0.1, 0.0}, {0.7, 0.0}, {0.02, 0.0}, {0.15, 0.0}};
    const NoisePoint noise{1.2, 0.35, -45.0, 20.0};
    const mismatch_analysis::Block block =
        makeTestBlock("LNA", frequencies, {s}, {noiseRow(1.0e9, noise)});

    // 50-ohm source.
    const auto fifty = mismatch_analysis::cascade({block}, frequencies, 50.0, 0.0);
    REQUIRE(fifty.computable);
    const double expected_50 = 10.0 * std::log10(expectedNoiseFactor(noise, 50.0, 0.0));
    CHECK(fifty.points[0].noise_figure_dB == Approx(expected_50).margin(1e-9));
    CHECK_FALSE(fifty.points[0].flags.noise_parameters_missing);

    // Arbitrary complex source impedances.
    for (const auto &[resistance, reactance] :
         {std::pair{30.0, 10.0}, {80.0, -25.0}, {150.0, 40.0}}) {
        const auto result = mismatch_analysis::cascade({block}, frequencies, resistance, reactance);
        REQUIRE(result.computable);
        const double expected =
            10.0 * std::log10(expectedNoiseFactor(noise, resistance, reactance));
        CHECK(result.points[0].noise_figure_dB == Approx(expected).margin(1e-9));
    }

    // The optimum source impedance gives Fmin; Gamma_opt is in the 50-ohm plane.
    const double radians = noise.gamma_angle_deg * std::numbers::pi / 180.0;
    const std::complex<double> gamma_opt(noise.gamma_mag * std::cos(radians),
                                         noise.gamma_mag * std::sin(radians));
    const std::complex<double> z_opt = 50.0 * (1.0 + gamma_opt) / (1.0 - gamma_opt);
    const auto optimum =
        mismatch_analysis::cascade({block}, frequencies, z_opt.real(), z_opt.imag());
    REQUIRE(optimum.computable);
    CHECK(optimum.points[0].noise_figure_dB == Approx(noise.fmin_dB).margin(1e-7));
}

TEST_CASE("Mismatch cascade noise figure cascades with Friis and flags missing tables",
          "[mismatch]") {
    const std::vector<double> frequencies = {1.0e9};
    const Matrix matched{{0.0, 0.0}, {0.5, 0.0}, {0.0, 0.0}, {0.0, 0.0}}; // |S21|^2 = 0.25
    const NoisePoint noiseless{0.0, 0.0, 0.0, 0.0};
    const NoisePoint noisy{3.0102999566, 0.0, 0.0, 0.0}; // F = 2
    const auto result = mismatch_analysis::cascade(
        {makeTestBlock("Attenuator", frequencies, {matched}, {noiseRow(1.0e9, noiseless)}),
         makeTestBlock("Amp", frequencies, {matched}, {noiseRow(1.0e9, noisy)})},
        frequencies);
    REQUIRE(result.computable);
    // F = 1 + (2 - 1) / 0.25 = 5.
    CHECK(result.points[0].noise_figure_dB == Approx(10.0 * std::log10(5.0)).margin(1e-7));
    CHECK_FALSE(result.points[0].flags.noise_out_of_band);
    CHECK_FALSE(result.points[0].flags.noise_unavailable);

    // Noise table outside the requested grid still computes edge-held values and flags them.
    const auto out_of_band = mismatch_analysis::cascade(
        {makeTestBlock("Amp", {1.0e9, 2.0e9}, {matched, matched},
                       {noiseRow(1.0e9, noisy), noiseRow(2.0e9, noisy)})},
        {3.0e9});
    REQUIRE(out_of_band.computable);
    CHECK(out_of_band.points[0].flags.noise_out_of_band);
    CHECK(std::isfinite(out_of_band.points[0].noise_figure_dB));

    // A stage without noise parameters makes the whole cascade noise figure unavailable.
    const auto missing = mismatch_analysis::cascade(
        {makeTestBlock("Attenuator", frequencies, {matched}),
         makeTestBlock("Amp", frequencies, {matched}, {noiseRow(1.0e9, noisy)})},
        frequencies);
    REQUIRE(missing.computable);
    CHECK(missing.points[0].flags.noise_parameters_missing);
    CHECK(std::isnan(missing.points[0].noise_figure_dB));
}

TEST_CASE("Mismatch cascade marks unstable ports and singular cascades", "[mismatch]") {
    const std::vector<double> frequencies = {1.0e9};
    const Matrix active{{0.2, 0.0}, {2.0, 0.0}, {0.01, 0.0}, {1.2, 0.0}};
    const auto unstable =
        mismatch_analysis::cascade({makeTestBlock("Active", frequencies, {active})}, frequencies);
    REQUIRE(unstable.computable);
    const auto &point = unstable.points.front();
    CHECK(point.flags.unstable);
    CHECK(std::isnan(point.available_gain_dB));
    CHECK(std::isnan(point.mismatch_loss_dB));
    CHECK(std::isinf(point.output_vswr));
    CHECK(point.output_return_loss_dB < 0.0);

    const Matrix reflection_wall{{0.0, 0.0}, {0.5, 0.0}, {0.0, 0.0}, {1.0, 0.0}};
    const Matrix feedback_wall{{1.0, 0.0}, {0.5, 0.0}, {0.0, 0.0}, {0.0, 0.0}};
    const auto singular =
        mismatch_analysis::cascade({makeTestBlock("A", frequencies, {reflection_wall}),
                                    makeTestBlock("B", frequencies, {feedback_wall})},
                                   frequencies);
    REQUIRE(singular.computable);
    CHECK(singular.points[0].flags.cascade_singular);
    CHECK(std::isnan(singular.points[0].transducer_gain_dB));
    CHECK(std::isnan(singular.points[0].input_vswr));

    const Matrix blocked{{0.1, 0.0}, {0.0, 0.0}, {0.0, 0.0}, {0.1, 0.0}};
    const auto zero = mismatch_analysis::cascade(
        {makeTestBlock("Stopband", frequencies, {blocked},
                       {noiseRow(1.0e9, NoisePoint{1.0, 0.0, 0.0, 5.0})})},
        frequencies);
    REQUIRE(zero.computable);
    CHECK(std::isinf(zero.points[0].transducer_gain_dB));
    CHECK(zero.points[0].transducer_gain_dB < 0.0);
    CHECK(std::isnan(zero.points[0].interstage_mismatch_dB));
    CHECK(zero.points[0].flags.noise_unavailable);
    CHECK(std::isnan(zero.points[0].noise_figure_dB));
}

TEST_CASE("Mismatch cascade rejects unusable blocks and invalid grids", "[mismatch]") {
    const auto empty = mismatch_analysis::cascade({}, {1.0e9});
    CHECK_FALSE(empty.computable);
    CHECK_FALSE(empty.warnings.empty());

    mismatch_analysis::Block bad;
    bad.label = "Bad";
    bad.error = "file missing";
    const auto failed = mismatch_analysis::cascade({bad}, {1.0e9});
    CHECK_FALSE(failed.computable);
    REQUIRE(failed.warnings.size() == 1);
    CHECK(failed.warnings[0].find("file missing") != std::string::npos);

    const mismatch_analysis::Block good =
        mismatch_analysis::makeGainBlock("Gain", "(idealized)", {1.0e9}, {1.0});
    const auto bad_grid = mismatch_analysis::cascade({good}, {0.0, -1.0});
    CHECK_FALSE(bad_grid.computable);
    CHECK(mismatch_analysis::linearGrid(1.0e9, 2.0e9, 3).size() == 3);
    CHECK(mismatch_analysis::linearGrid(2.0e9, 1.0e9, 3).empty());
}
