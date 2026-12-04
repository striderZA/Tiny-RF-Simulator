#include "spectrum_analyzer_occupied_bandwidth.h"
#include "band_power.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {

double toDbm(double watts) {
    if (!(watts > 0.0))
        return -std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(watts) + 30.0;
}

struct Point {
    double frequency_Hz = 0.0;
    double watts = 0.0;
};

// True when a spectrum's stored data can be integrated: a uniform grid and a matching,
// finite, non-negative noise array. Tones are checked where they are read.
bool usableSpectrum(const Spectrum &spec) {
    if (!rf_power::validFrequencyGrid(spec.frequencies))
        return false;
    if (!spec.noise_total_W.empty() && spec.noise_total_W.size() != spec.frequencies.size())
        return false;
    for (double density : spec.noise_total_W) {
        if (!std::isfinite(density) || density < 0.0)
            return false;
    }
    return true;
}

void collectPoints(const Spectrum &spec, double span_start_Hz, double span_stop_Hz,
                   std::vector<Point> &points) {
    const double bin_width = spec.frequencies[1] - spec.frequencies[0];
    for (const auto &[frequency_Hz, watts] : coherentToneWatts(spec.tones)) {
        if (!std::isfinite(frequency_Hz) || !std::isfinite(watts))
            continue;
        if (frequency_Hz < span_start_Hz || frequency_Hz > span_stop_Hz || !(watts > 0.0))
            continue;
        points.push_back({frequency_Hz, watts});
    }
    for (size_t i = 0; i < spec.noise_total_W.size(); ++i) {
        const double frequency_Hz = spec.frequencies[i];
        if (frequency_Hz < span_start_Hz || frequency_Hz > span_stop_Hz)
            continue;
        const double watts = spec.noise_total_W[i] * bin_width;
        if (!(watts > 0.0))
            continue;
        points.push_back({frequency_Hz, watts});
    }
}

} // namespace

void OccupiedBandwidthModel::measure(const std::vector<const Spectrum *> &specs,
                                     double span_start_Hz, double span_stop_Hz) {
    m_result = {};
    m_result.fraction = m_fraction;

    if (!(std::isfinite(m_fraction) && m_fraction > 0.0 && m_fraction <= 1.0)) {
        m_result.status = Status::InvalidFraction;
        return;
    }
    if (!(std::isfinite(span_start_Hz) && std::isfinite(span_stop_Hz) &&
          span_stop_Hz > span_start_Hz)) {
        m_result.status = Status::InvalidSpan;
        return;
    }

    bool any_spectrum = false;
    std::vector<Point> points;
    for (const Spectrum *spec : specs) {
        if (!spec || !usableSpectrum(*spec))
            continue;
        any_spectrum = true;
        collectPoints(*spec, span_start_Hz, span_stop_Hz, points);
    }
    if (!any_spectrum) {
        m_result.status = Status::NeedSpectrum;
        return;
    }
    if (points.empty()) {
        m_result.status = Status::NoPower;
        return;
    }

    std::sort(points.begin(), points.end(),
              [](const Point &a, const Point &b) { return a.frequency_Hz < b.frequency_Hz; });

    std::vector<double> prefix(points.size() + 1, 0.0);
    for (size_t i = 0; i < points.size(); ++i)
        prefix[i + 1] = prefix[i] + points[i].watts;
    const double total = prefix.back();
    if (!(total > 0.0) || !std::isfinite(total)) {
        m_result.status = Status::NoPower;
        return;
    }

    const double target = m_fraction * total;
    const double tolerance = 1e-12 * total;

    // Two pointers over the frequency-sorted points: for each left edge, advance the right
    // edge until the window holds the target. The window width is the distance between the
    // two outer point frequencies. Ties keep the lowest-frequency window.
    double best_width = std::numeric_limits<double>::infinity();
    size_t best_left = 0;
    size_t best_right = 0;
    bool found = false;
    size_t right = 0;
    for (size_t left = 0; left < points.size(); ++left) {
        if (prefix.back() - prefix[left] + tolerance < target)
            break; // even the widest window from here is too small
        if (right < left)
            right = left;
        while (right + 1 < points.size() && prefix[right + 1] - prefix[left] + tolerance < target)
            ++right;
        if (prefix[right + 1] - prefix[left] + tolerance < target)
            break;
        const double width = points[right].frequency_Hz - points[left].frequency_Hz;
        if (!found || width < best_width) {
            found = true;
            best_width = width;
            best_left = left;
            best_right = right;
        }
    }

    if (!found) {
        m_result.status = Status::NoPower;
        return;
    }

    m_result.total_power_dBm = toDbm(total);
    m_result.contained_power_dBm = toDbm(prefix[best_right + 1] - prefix[best_left]);
    m_result.lower_edge_Hz = points[best_left].frequency_Hz;
    m_result.upper_edge_Hz = points[best_right].frequency_Hz;
    m_result.occupied_bandwidth_Hz = best_width;
    m_result.status = Status::Measured;
}
