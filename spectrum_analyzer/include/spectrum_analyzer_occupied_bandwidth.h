#pragma once
#include "spectrum.h"
#include <vector>

// Occupied-bandwidth measurement view state for the Spectrum Analyzer. UI-free: it owns the
// show/hide flag, the requested power fraction, and the measurement rules, while the widget
// owns presentation.
//
// The measurement builds a power-vs-frequency point list from the selected source's stored
// tones (coherent groups) and noise density times bin width, restricted to the displayed
// span, then finds the narrowest contiguous band that holds the requested fraction of the
// total power. It therefore reads true power, independent of the analyzer's RBW/VBW
// normalization and the display trace. A real-domain source's mirrored +-f content is two
// point clusters; the narrowest qualifying window is reported as it lies on the frequency
// axis (set the span around the cluster you want to read).
class OccupiedBandwidthModel {
  public:
    enum class Status {
        Measured,
        NeedSpectrum,    // no usable spectrum in the measurement source
        InvalidFraction, // the fraction is not in (0, 1]
        InvalidSpan,     // the span start is not below its stop
        NoPower,         // the span holds no power
    };

    struct Result {
        Status status = Status::NeedSpectrum;
        double fraction = 0.99;
        double total_power_dBm = 0.0;
        double contained_power_dBm = 0.0;
        double lower_edge_Hz = 0.0;
        double upper_edge_Hz = 0.0;
        double occupied_bandwidth_Hz = 0.0;
    };

    bool visible() const { return m_visible; }
    void setVisible(bool visible) { m_visible = visible; }

    // Requested contained power fraction, in (0, 1]. The default is 0.99 (99% OBW).
    double fraction() const { return m_fraction; }
    void setFraction(double fraction) { m_fraction = fraction; }

    // Replaces the stored result from the measured source's spectra. `span_start_Hz` and
    // `span_stop_Hz` bound the points considered. `specs` are the selected source's displayed
    // spectra (one probe's trace, or every visible trace).
    void measure(const std::vector<const Spectrum *> &specs, double span_start_Hz,
                 double span_stop_Hz);
    const Result &result() const { return m_result; }

  private:
    Result m_result;
    bool m_visible = false;
    double m_fraction = 0.99;
};
