#include "s_parameter_viewer_markers.h"

#include <array>
#include <cmath>

int SParameterMarkerModel::resolveIndex(int index, const std::vector<double> &freq_axis) const {
    if (!enabled(index) || freq_axis.empty())
        return -1;
    const double f = frequency(index);
    int nearest = 0;
    double best = std::abs(freq_axis[0] - f);
    for (std::size_t i = 1; i < freq_axis.size(); ++i) {
        const double distance = std::abs(freq_axis[i] - f);
        if (distance < best) {
            best = distance;
            nearest = static_cast<int>(i);
        }
    }
    return nearest;
}

SParameterMarkerModel::Readout
SParameterMarkerModel::readout(int index, const std::vector<double> &freq_axis,
                               const std::vector<double> &magnitude_dB,
                               const std::vector<double> &phase_deg) const {
    Readout out;
    out.enabled = enabled(index);
    if (!out.enabled)
        return out;
    const int idx = resolveIndex(index, freq_axis);
    if (idx < 0 || static_cast<std::size_t>(idx) >= magnitude_dB.size() ||
        static_cast<std::size_t>(idx) >= phase_deg.size())
        return out;
    out.valid = true;
    out.frequency_Hz = freq_axis[static_cast<std::size_t>(idx)];
    out.magnitude_dB = magnitude_dB[static_cast<std::size_t>(idx)];
    out.phase_deg = phase_deg[static_cast<std::size_t>(idx)];
    return out;
}
