#pragma once

#include <array>
#include <string>
#include <vector>

// Marker view state for the S-Parameter Viewer, UI-free so headless tests can drive it. A
// marker resolves its frequency to the nearest point of the axis the widget supplies and reads
// the S-parameter magnitude and phase of one visible trace at that point. Markers are display
// cursors: view state, never project data.
//
// One marker per index across the whole plot; the readout follows the trace the widget passes
// in, so the caller picks which visible trace a marker measures.
class SParameterMarkerModel {
  public:
    static constexpr int kMaxMarkers = 4;

    struct Readout {
        bool enabled = false;      // the marker is switched on
        bool valid = false;        // enabled and the axis had a point for it
        double frequency_Hz = 0.0; // the resolved axis frequency
        double magnitude_dB = 0.0; // trace magnitude at the resolved point
        double phase_deg = 0.0;    // trace phase at the resolved point
    };

    int selected() const { return m_selected; }
    void select(int index) {
        if (validIndex(index))
            m_selected = index;
    }
    bool enabled(int index) const { return validIndex(index) && m_enabled[index]; }
    // Enabling a marker without a position places it at centre when the widget first draws it.
    void setEnabled(int index, bool enabled) {
        if (validIndex(index))
            m_enabled[index] = enabled;
    }
    bool placed(int index) const { return validIndex(index) && m_placed[index]; }
    double frequency(int index) const { return validIndex(index) ? m_frequency_Hz[index] : 0.0; }
    // Stores a raw frequency; the readout resolves it to the nearest axis point.
    void place(int index, double frequency_Hz) {
        if (!validIndex(index))
            return;
        m_frequency_Hz[index] = frequency_Hz;
        m_placed[index] = true;
    }
    int enabledCount() const {
        int count = 0;
        for (int i = 0; i < kMaxMarkers; ++i)
            if (m_enabled[i])
                ++count;
        return count;
    }
    bool anyEnabled() const { return enabledCount() > 0; }

    // Nearest axis point, or -1 when the marker is off or the axis is empty. Ties prefer the
    // lower point, like a stable lower-bound search.
    int resolveIndex(int index, const std::vector<double> &freq_axis) const;
    // Resolves the marker onto the axis and reads the trace values at that point.
    Readout readout(int index, const std::vector<double> &freq_axis,
                    const std::vector<double> &magnitude_dB,
                    const std::vector<double> &phase_deg) const;

  private:
    static bool validIndex(int index) { return index >= 0 && index < kMaxMarkers; }

    std::array<bool, kMaxMarkers> m_enabled{};
    std::array<bool, kMaxMarkers> m_placed{};
    std::array<double, kMaxMarkers> m_frequency_Hz{};
    int m_selected = 0;
};
