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
        if (!std::isfinite(coefficient)) {
            error = "PFB coefficient at index " + std::to_string(index) + " is not finite";
            return {};
        }
        if (isIntegerFormat(format) && std::abs(coefficient) > 1.0) {
            error = "PFB coefficient at index " + std::to_string(index) +
                    " is outside the integer export range [-1, 1]";
            return {};
        }

        output << index << '\t';
        switch (format) {
        case PfbCoefficientFormat::Float64:
            output << coefficient;
            break;
        case PfbCoefficientFormat::Int16:
            output << static_cast<std::int32_t>(std::round(coefficient * kInt16Scale));
            break;
        case PfbCoefficientFormat::UInt32: {
            const auto magnitude = static_cast<std::uint32_t>(
                std::round(std::abs(coefficient) * kUInt32MagnitudeScale));
            const auto encoded = magnitude | (coefficient < 0.0 ? kUInt32SignBit : 0u);
            output << encoded;
            break;
        }
        }
        output << '\n';
    }

    return output.str();
}
