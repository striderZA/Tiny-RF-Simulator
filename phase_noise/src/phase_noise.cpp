#include "phase_noise.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace phase_noise {
namespace {

constexpr double kPi = 3.14159265358979323846;

double linearFromDb(double dB) { return std::pow(10.0, dB / 10.0); }

std::vector<MaskPoint> sortedPoints(const Mask &mask) {
    auto points = mask.points;
    std::sort(points.begin(), points.end(),
              [](const MaskPoint &a, const MaskPoint &b) { return a.offset_Hz < b.offset_Hz; });
    return points;
}

double interpolateWithin(const MaskPoint &a, const MaskPoint &b, double offset_Hz) {
    const double t = std::log(offset_Hz / a.offset_Hz) / std::log(b.offset_Hz / a.offset_Hz);
    return a.level_dBcPerHz + t * (b.level_dBcPerHz - a.level_dBcPerHz);
}

double segmentIntegral(const MaskPoint &a, const MaskPoint &b, double low_Hz, double high_Hz) {
    const double linear_a = linearFromDb(a.level_dBcPerHz);
    const double linear_b = linearFromDb(b.level_dBcPerHz);
    const double alpha = std::log(linear_b / linear_a) / std::log(b.offset_Hz / a.offset_Hz);
    const double level_low = linearFromDb(interpolateWithin(a, b, low_Hz));
    const double level_high = linearFromDb(interpolateWithin(a, b, high_Hz));
    if (std::abs(alpha + 1.0) < 1e-9)
        return low_Hz * level_low * std::log(high_Hz / low_Hz);
    return (high_Hz * level_high - low_Hz * level_low) / (alpha + 1.0);
}

double linearIntegral(const Mask &mask, double low_Hz, double high_Hz) {
    if (!(high_Hz > low_Hz) || !std::isfinite(low_Hz) || !std::isfinite(high_Hz))
        return 0.0;
    if (low_Hz < 0.0)
        return std::numeric_limits<double>::quiet_NaN();

    const auto points = sortedPoints(mask);
    if (points.empty())
        return std::numeric_limits<double>::quiet_NaN();

    double total = 0.0;
    const double first_offset = points.front().offset_Hz;
    const double last_offset = points.back().offset_Hz;

    if (low_Hz < first_offset) {
        const double end = std::min(high_Hz, first_offset);
        total += linearFromDb(points.front().level_dBcPerHz) * (end - low_Hz);
    }
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        const double begin = std::max(low_Hz, points[i].offset_Hz);
        const double end = std::min(high_Hz, points[i + 1].offset_Hz);
        if (end > begin)
            total += segmentIntegral(points[i], points[i + 1], begin, end);
    }
    if (high_Hz > last_offset) {
        const double begin = std::max(low_Hz, last_offset);
        total += linearFromDb(points.back().level_dBcPerHz) * (high_Hz - begin);
    }
    return total;
}

} // namespace

bool Mask::valid(std::string *error) const {
    const auto fail = [error](const char *message) {
        if (error)
            *error = message;
        return false;
    };
    if (points.empty())
        return fail("Add at least one L(f) point.");
    const auto sorted = sortedPoints(*this);
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        if (!std::isfinite(sorted[i].offset_Hz) || sorted[i].offset_Hz <= 0.0)
            return fail("Every L(f) offset must be finite and greater than zero.");
        if (!std::isfinite(sorted[i].level_dBcPerHz))
            return fail("Every L(f) level must be finite.");
        if (i > 0 && sorted[i].offset_Hz == sorted[i - 1].offset_Hz)
            return fail("Two L(f) points share an offset.");
    }
    return true;
}

double spotNoise_dBcPerHz(const Mask &mask, double offset_Hz) {
    if (!std::isfinite(offset_Hz) || offset_Hz <= 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    const auto points = sortedPoints(mask);
    if (points.empty())
        return std::numeric_limits<double>::quiet_NaN();
    if (offset_Hz <= points.front().offset_Hz)
        return points.front().level_dBcPerHz;
    if (offset_Hz >= points.back().offset_Hz)
        return points.back().level_dBcPerHz;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        if (offset_Hz <= points[i + 1].offset_Hz)
            return interpolateWithin(points[i], points[i + 1], offset_Hz);
    }
    return points.back().level_dBcPerHz;
}

double integratedNoisePower_dBc(const Mask &mask, double low_Hz, double high_Hz) {
    const double linear = linearIntegral(mask, low_Hz, high_Hz);
    if (!(linear > 0.0))
        return std::numeric_limits<double>::quiet_NaN();
    return 10.0 * std::log10(linear);
}

double integratedPhaseRad2(const Mask &mask, double low_Hz, double high_Hz) {
    return 2.0 * linearIntegral(mask, low_Hz, high_Hz);
}

double integratedPhaseDegrees(const Mask &mask, double low_Hz, double high_Hz) {
    return std::sqrt(integratedPhaseRad2(mask, low_Hz, high_Hz)) * 180.0 / kPi;
}

double integratedJitter_s(const Mask &mask, double low_Hz, double high_Hz, double carrier_Hz) {
    if (!(carrier_Hz > 0.0) || !std::isfinite(carrier_Hz))
        return std::numeric_limits<double>::quiet_NaN();
    return std::sqrt(integratedPhaseRad2(mask, low_Hz, high_Hz)) / (2.0 * kPi * carrier_Hz);
}

double phaseNoiseLimitedSnr_dB(const Mask &mask, double low_Hz, double high_Hz) {
    const double phase_rad2 = integratedPhaseRad2(mask, low_Hz, high_Hz);
    if (!(phase_rad2 > 0.0))
        return std::numeric_limits<double>::infinity();
    return -10.0 * std::log10(phase_rad2);
}

double jitterLimitedSnr_dB(double input_Hz, double rms_jitter_s) {
    if (!(input_Hz > 0.0) || !(rms_jitter_s > 0.0) || !std::isfinite(input_Hz) ||
        !std::isfinite(rms_jitter_s))
        return std::numeric_limits<double>::infinity();
    return -20.0 * std::log10(2.0 * kPi * input_Hz * rms_jitter_s);
}

} // namespace phase_noise
