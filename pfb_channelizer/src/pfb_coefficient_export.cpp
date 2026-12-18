#include "pfb_coefficient_export.h"

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace {
constexpr double kInt16Scale = 32767.0;
constexpr double kUInt32MagnitudeScale = 2147483647.0;
constexpr std::uint32_t kUInt32SignBit = 0x80000000u;

bool isIntegerFormat(PfbCoefficientFormat format) {
    return format == PfbCoefficientFormat::Int16 || format == PfbCoefficientFormat::UInt32;
}

// Checks one coefficient against its format. Sets error and returns false when it cannot be
// written in that format.
bool checkCoefficient(double coefficient, std::size_t index, PfbCoefficientFormat format,
                      std::string &error) {
    if (!std::isfinite(coefficient)) {
        error = "PFB coefficient at index " + std::to_string(index) + " is not finite";
        return false;
    }
    if (isIntegerFormat(format) && std::abs(coefficient) > 1.0) {
        error = "PFB coefficient at index " + std::to_string(index) +
                " is outside the integer export range [-1, 1]";
        return false;
    }
    return true;
}

// Integer code of a coefficient in int16: nearest, ties away from zero.
std::int32_t int16Code(double coefficient) {
    return static_cast<std::int32_t>(std::round(coefficient * kInt16Scale));
}

// uint32 word: bit 31 is the sign, bits 0..30 the nearest magnitude.
std::uint32_t uint32Word(double coefficient) {
    const auto magnitude =
        static_cast<std::uint32_t>(std::round(std::abs(coefficient) * kUInt32MagnitudeScale));
    return magnitude | (coefficient < 0.0 ? kUInt32SignBit : 0u);
}

double decodeUInt32Word(std::uint32_t word) {
    const double magnitude = static_cast<double>(word & ~kUInt32SignBit) / kUInt32MagnitudeScale;
    return (word & kUInt32SignBit) ? -magnitude : magnitude;
}
} // namespace

std::string formatPfbCoefficients(const std::vector<double> &coefficients,
                                  PfbCoefficientFormat format, std::string &error) {
    error.clear();
    std::ostringstream output;
    output.imbue(std::locale::classic());

    switch (format) {
    case PfbCoefficientFormat::Float64:
        output << "# format=float64; order=index_ascending; precision=max_digits10; "
                  "overflow=not_applicable\n"
               << std::setprecision(std::numeric_limits<double>::max_digits10);
        break;
    case PfbCoefficientFormat::Int16:
        output << "# format=int16; order=index_ascending; scale=32767; "
                  "rounding=nearest_ties_away_from_zero; overflow=error\n";
        break;
    case PfbCoefficientFormat::UInt32:
        output << "# format=uint32; order=index_ascending; scale=2147483647; "
                  "rounding=nearest_ties_away_from_zero; overflow=error; "
                  "encoding=sign_magnitude; sign_bit=31\n";
        break;
    default:
        error = "unsupported PFB coefficient format";
        return {};
    }

    for (std::size_t index = 0; index < coefficients.size(); ++index) {
        const double coefficient = coefficients[index];
        if (!checkCoefficient(coefficient, index, format, error))
            return {};

        output << index << '\t';
        switch (format) {
        case PfbCoefficientFormat::Float64:
            output << coefficient;
            break;
        case PfbCoefficientFormat::Int16:
            output << int16Code(coefficient);
            break;
        case PfbCoefficientFormat::UInt32:
            output << uint32Word(coefficient);
            break;
        }
        output << '\n';
    }

    return output.str();
}

std::vector<double> quantizePfbCoefficients(const std::vector<double> &coefficients,
                                            PfbCoefficientFormat format, std::string &error) {
    error.clear();
    std::vector<double> taps;
    taps.reserve(coefficients.size());
    for (std::size_t index = 0; index < coefficients.size(); ++index) {
        const double coefficient = coefficients[index];
        if (!checkCoefficient(coefficient, index, format, error))
            return {};
        switch (format) {
        case PfbCoefficientFormat::Float64:
            taps.push_back(coefficient);
            break;
        case PfbCoefficientFormat::Int16:
            taps.push_back(int16Code(coefficient) / kInt16Scale);
            break;
        case PfbCoefficientFormat::UInt32:
            taps.push_back(decodeUInt32Word(uint32Word(coefficient)));
            break;
        }
    }
    return taps;
}
