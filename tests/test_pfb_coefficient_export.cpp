#include "pfb_coefficient_export.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

#include "pfb_filter_design.h"

TEST_CASE("PFB coefficient export never changes the design taps", "[pfb_export]") {
    const PfbFilterDesign design(8, 2, 4.0);
    const auto original_taps = design.taps();
    for (const auto format : {PfbCoefficientFormat::Float64, PfbCoefficientFormat::Int16,
                              PfbCoefficientFormat::UInt32}) {
        std::string error;
        const std::string text = formatPfbCoefficients(design.taps(), format, error);
        REQUIRE(error.empty());
        REQUIRE_FALSE(text.empty());
        REQUIRE(design.taps() == original_taps);
    }
}

TEST_CASE("PFB coefficient export preserves indexed order in float64", "[pfb_export]") {
    const std::vector<double> taps{0.25, -0.125, 1.0};
    std::string error;
    const std::string text = formatPfbCoefficients(taps, PfbCoefficientFormat::Float64, error);

    REQUIRE(error.empty());
    REQUIRE(text.find("format=float64") != std::string::npos);
    REQUIRE(text.find("order=index_ascending") != std::string::npos);
    REQUIRE(text.find("0\t0.25\n1\t-0.125\n2\t1\n") != std::string::npos);
}

TEST_CASE("PFB int16 export scales, rounds, and preserves negative taps", "[pfb_export]") {
    const std::vector<double> taps{-1.0, -0.5, 0.0, 0.5, 1.0};
    std::string error;
    const std::string text = formatPfbCoefficients(taps, PfbCoefficientFormat::Int16, error);

    REQUIRE(error.empty());
    REQUIRE(text.find("scale=32767") != std::string::npos);
    REQUIRE(text.find("rounding=nearest_ties_away_from_zero") != std::string::npos);
    REQUIRE(text.find("overflow=error") != std::string::npos);
    REQUIRE(text.find("0\t-32767\n1\t-16384\n2\t0\n3\t16384\n4\t32767\n") != std::string::npos);
}

TEST_CASE("PFB uint32 export uses sign magnitude without discarding sign", "[pfb_export]") {
    const std::vector<double> taps{-1.0, -0.5, 0.0, 0.5, 1.0};
    std::string error;
    const std::string text = formatPfbCoefficients(taps, PfbCoefficientFormat::UInt32, error);

    REQUIRE(error.empty());
    REQUIRE(text.find("scale=2147483647") != std::string::npos);
    REQUIRE(text.find("encoding=sign_magnitude; sign_bit=31") != std::string::npos);
    REQUIRE(text.find("0\t4294967295\n1\t3221225472\n2\t0\n3\t1073741824\n4\t2147483647\n") !=
            std::string::npos);
}

TEST_CASE("PFB integer exports reject coefficients outside normalized range", "[pfb_export]") {
    for (const auto format : {PfbCoefficientFormat::Int16, PfbCoefficientFormat::UInt32}) {
        std::string error;
        REQUIRE(formatPfbCoefficients({1.0001}, format, error).empty());
        REQUIRE_FALSE(error.empty());
        error.clear();
        REQUIRE(formatPfbCoefficients({-1.0001}, format, error).empty());
        REQUIRE_FALSE(error.empty());
    }
}

TEST_CASE("PFB float64 export round-trips the tap value", "[pfb_export]") {
    constexpr double tap = 0.12345678901234566;
    std::string error;
    const std::string text = formatPfbCoefficients({tap}, PfbCoefficientFormat::Float64, error);

    REQUIRE(error.empty());
    const std::size_t row = text.find('\n') + 1;
    const std::size_t value = text.find('\t', row) + 1;
    const std::size_t end = text.find('\n', value);
    REQUIRE(std::stod(text.substr(value, end - value)) == tap);
}

namespace {
// Decodes the indexed text rows written by formatPfbCoefficients back to tap values, using
// the scale and sign convention stated in each format's header line.
std::vector<double> decodeExportText(const std::string &text, PfbCoefficientFormat format) {
    std::vector<double> taps;
    std::size_t pos = text.find('\n') + 1; // skip the header comment
    while (pos < text.size()) {
        const std::size_t tab = text.find('\t', pos);
        const std::size_t end = text.find('\n', pos);
        const std::string value = text.substr(tab + 1, end - tab - 1);
        if (format == PfbCoefficientFormat::Float64) {
            taps.push_back(std::stod(value));
        } else if (format == PfbCoefficientFormat::Int16) {
            taps.push_back(std::stod(value) / 32767.0);
        } else {
            const auto encoded = static_cast<std::uint32_t>(std::stoull(value));
            const double magnitude = static_cast<double>(encoded & 0x7fffffffu) / 2147483647.0;
            taps.push_back((encoded & 0x80000000u) ? -magnitude : magnitude);
        }
        pos = end + 1;
    }
    return taps;
}
} // namespace

TEST_CASE("PFB quantized taps are the values the exported text decodes to", "[pfb_export]") {
    const PfbFilterDesign design(32, 8, 8.0);
    for (const auto format : {PfbCoefficientFormat::Float64, PfbCoefficientFormat::Int16,
                              PfbCoefficientFormat::UInt32}) {
        std::string error;
        const std::string text = formatPfbCoefficients(design.taps(), format, error);
        REQUIRE(error.empty());
        const auto quantized = quantizePfbCoefficients(design.taps(), format, error);
        REQUIRE(error.empty());
        const auto decoded = decodeExportText(text, format);
        REQUIRE(quantized.size() == decoded.size());
        for (std::size_t i = 0; i < quantized.size(); ++i)
            REQUIRE(quantized[i] == Catch::Approx(decoded[i]).margin(1e-15));
    }
}

TEST_CASE("PFB float64 quantization is the identity", "[pfb_export]") {
    const PfbFilterDesign design(8, 2, 4.0);
    std::string error;
    const auto quantized =
        quantizePfbCoefficients(design.taps(), PfbCoefficientFormat::Float64, error);
    REQUIRE(error.empty());
    REQUIRE(quantized == design.taps());
}

TEST_CASE("PFB integer quantization rejects out-of-range taps", "[pfb_export]") {
    for (const auto format : {PfbCoefficientFormat::Int16, PfbCoefficientFormat::UInt32}) {
        std::string error;
        REQUIRE(quantizePfbCoefficients({1.0001}, format, error).empty());
        REQUIRE_FALSE(error.empty());
    }
}

TEST_CASE("PFB int16 quantized far floor agrees with an independent DTFT of the exported taps",
          "[pfb_export]") {
    // M=32, K=8, beta=8: the taps are parsed from the exported text, then the response is a
    // direct DTFT sum (no symmetry folding, no golden-section refinement) on a dense grid.
    const PfbFilterDesign base(32, 8, 8.0);
    std::string error;
    const std::string text = formatPfbCoefficients(base.taps(), PfbCoefficientFormat::Int16, error);
    REQUIRE(error.empty());
    std::vector<double> h;
    for (std::size_t pos = text.find('\n') + 1; pos < text.size();) {
        const std::size_t tab = text.find('\t', pos);
        const std::size_t end = text.find('\n', pos);
        h.push_back(std::stod(text.substr(tab + 1, end - tab - 1)) / 32767.0);
        pos = end + 1;
    }
    REQUIRE(h.size() == 256);

    const auto dtft = [&h](double x) {
        std::complex<double> acc = 0.0;
        for (std::size_t n = 0; n < h.size(); ++n)
            acc += h[n] * std::polar(1.0, -2.0 * M_PI * x * static_cast<double>(n) / 32.0);
        return 20.0 * std::log10(std::abs(acc));
    };
    double far_db = -1e300;
    for (int i = 0; i <= 5000; ++i)
        far_db = std::max(far_db, dtft(1.0 + 0.5 * i / 5000.0));
    const double adjacent_db = dtft(1.0);
    double enbw_integral = 0.0;
    constexpr int kSteps = 40000;
    for (int i = 0; i < kSteps; ++i) {
        const double x = -1.0 + 2.0 * (i + 0.5) / kSteps;
        const double mag = std::pow(10.0, dtft(x) / 20.0);
        enbw_integral += mag * mag * 2.0 / kSteps;
    }

    const auto quantized = quantizePfbCoefficients(base.taps(), PfbCoefficientFormat::Int16, error);
    REQUIRE(error.empty());
    const auto design = base.withTaps(quantized);
    REQUIRE(design.has_value());
    const auto metrics = computePfbMetrics(*design);
    REQUIRE(metrics.far_floor_db == Catch::Approx(far_db).margin(0.05));
    REQUIRE(metrics.adjacent_rejection_db == Catch::Approx(adjacent_db).margin(0.05));
    REQUIRE(metrics.enbw_channels == Catch::Approx(enbw_integral).epsilon(1e-4));
}
