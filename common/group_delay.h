#pragma once

// Phase-linearity and flatness math shared by the S-parameter viewer, the Network Analyzer, and
// the RF budget. A trace is a frequency grid plus phase in degrees; group delay is
// tau(f) = -(1/360) * d(phi)/df with phi unwrapped first. Non-finite points carry no value and
// propagate a NaN group delay at that point.

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace rf_dsp {

// Unwraps a principal-value phase in degrees into a continuous ramp: each finite point is placed
// within +-180 degrees of the previous finite point. Non-finite points pass through unchanged
// and leave the running offset alone.
inline std::vector<double> unwrapPhaseDeg(const std::vector<double> &phase_deg) {
    std::vector<double> out(phase_deg.size());
    bool have_previous = false;
    double previous_raw = 0.0;
    double previous_unwrapped = 0.0;
    for (std::size_t i = 0; i < phase_deg.size(); ++i) {
        const double raw = phase_deg[i];
        if (!std::isfinite(raw)) {
            out[i] = raw;
            continue;
        }
        if (!have_previous) {
            out[i] = raw;
            previous_raw = raw;
            previous_unwrapped = raw;
            have_previous = true;
            continue;
        }
        double delta = raw - previous_raw;
        while (delta > 180.0)
            delta -= 360.0;
        while (delta < -180.0)
            delta += 360.0;
        previous_unwrapped += delta;
        previous_raw = raw;
        out[i] = previous_unwrapped;
    }
    return out;
}

// Group delay in seconds for each grid point. The phase is unwrapped before differentiating.
// A point reads NaN when its phase or frequency is not finite, or when it has no usable
// neighbour. The edge points use a one-sided difference; interior points use the centred
// difference.
inline std::vector<double> groupDelaySeconds(const std::vector<double> &freqs_Hz,
                                             const std::vector<double> &phase_deg) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    std::vector<double> out(freqs_Hz.size(), nan);
    const std::size_t count = std::min(freqs_Hz.size(), phase_deg.size());
    if (count < 2)
        return out;
    const std::vector<double> phase = unwrapPhaseDeg(phase_deg);

    const auto usable = [&](std::size_t index) {
        return index < count && std::isfinite(freqs_Hz[index]) && std::isfinite(phase[index]);
    };

    for (std::size_t i = 0; i < count; ++i) {
        if (!usable(i))
            continue;
        const bool have_previous = i > 0 && usable(i - 1);
        const bool have_next = i + 1 < count && usable(i + 1);
        double delta_phase = 0.0;
        double delta_freq = 0.0;
        if (have_previous && have_next) {
            delta_phase = phase[i + 1] - phase[i - 1];
            delta_freq = freqs_Hz[i + 1] - freqs_Hz[i - 1];
        } else if (have_next) {
            delta_phase = phase[i + 1] - phase[i];
            delta_freq = freqs_Hz[i + 1] - freqs_Hz[i];
        } else if (have_previous) {
            delta_phase = phase[i] - phase[i - 1];
            delta_freq = freqs_Hz[i] - freqs_Hz[i - 1];
        } else {
            continue;
        }
        if (delta_freq == 0.0)
            continue;
        out[i] = -(delta_phase / delta_freq) / 360.0;
    }
    return out;
}

// Peak-to-peak of the finite values whose frequency lies in [start_Hz, stop_Hz]. NaN when fewer
// than two such points exist.
inline double bandRippleDb(const std::vector<double> &values, const std::vector<double> &freqs_Hz,
                           double start_Hz, double stop_Hz) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    double low = std::numeric_limits<double>::infinity();
    double high = -std::numeric_limits<double>::infinity();
    std::size_t count = 0;
    const std::size_t points = std::min(values.size(), freqs_Hz.size());
    for (std::size_t i = 0; i < points; ++i) {
        const double frequency = freqs_Hz[i];
        const double value = values[i];
        if (!std::isfinite(frequency) || !std::isfinite(value))
            continue;
        if (frequency < start_Hz || frequency > stop_Hz)
            continue;
        low = std::min(low, value);
        high = std::max(high, value);
        ++count;
    }
    if (count < 2)
        return nan;
    return high - low;
}

} // namespace rf_dsp
