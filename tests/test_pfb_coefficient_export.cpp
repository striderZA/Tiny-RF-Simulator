#include "pfb_coefficient_export.h"

#include <catch2/catch_test_macros.hpp>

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
