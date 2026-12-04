#pragma once
#include "spectrum.h"
#include <vector>

// Channel power / adjacent-channel ratio (ACLR) measurement view state for the Spectrum
// Analyzer. UI-free: it owns the show/hide flag, the band parameters, and the measurement
// rules, while the widget owns presentation.
//
// The measurement integrates the selected source's stored power with rf_power::bandPower():
// coherent tone groups plus noise density times bin width. It therefore reads true band
// power, independent of the analyzer's RBW/VBW normalization and the display trace. It is an
// adjacent-channel ratio for the modelled multi-tone signal, explicitly a surrogate: it is
// not a modulated-waveform ACPR and does not produce EVM or a constellation.
//
// The main channel is centred on `centre_Hz` (or the strongest tone in the span when
// auto-centring is on). The lower and upper adjacent channels sit `channelSpacing_Hz` away on
// each side, each `adjacentBandwidth_Hz` wide. The three bands must not overlap and must lie
// inside the displayed span; a band that cannot be measured is reported, never guessed.
class ChannelPowerModel {
  public:
    enum class Status {
        Measured,     // all three bands measured
        NeedSpectrum, // no usable spectrum in the measurement source
        NoCentre,     // auto-centring found no tone inside the span
        InvalidBands, // non-positive width/spacing, or the main and adjacent bands overlap
        OutOfSpan,    // a band lies outside the displayed span
        NoPower,      // the main channel carries no power
    };

    struct Channel {
        double start_Hz = 0.0;
        double stop_Hz = 0.0;
        double power_dBm = 0.0; // -inf for a silent band
        bool valid = false;
    };

    struct Result {
        Status status = Status::NeedSpectrum;
        double centre_Hz = 0.0;
        Channel main;
        Channel lower;
        Channel upper;
        double aclr_lower_dBc = 0.0; // adjacent dBm minus main dBm
        double aclr_upper_dBc = 0.0;
        double aclr_worst_dBc = 0.0; // the less-negative of the two measured ratios
        bool aclr_valid = false;
    };

    bool visible() const { return m_visible; }
    void setVisible(bool visible) { m_visible = visible; }

    bool autoCentre() const { return m_auto_centre; }
    void setAutoCentre(bool auto_centre) { m_auto_centre = auto_centre; }

    double centre_Hz() const { return m_centre_Hz; }
    void setCentre_Hz(double centre_Hz) { m_centre_Hz = centre_Hz; }

    double mainBandwidth_Hz() const { return m_main_bandwidth_Hz; }
    void setMainBandwidth_Hz(double bandwidth_Hz) { m_main_bandwidth_Hz = bandwidth_Hz; }

    double adjacentBandwidth_Hz() const { return m_adjacent_bandwidth_Hz; }
    void setAdjacentBandwidth_Hz(double bandwidth_Hz) { m_adjacent_bandwidth_Hz = bandwidth_Hz; }

    double channelSpacing_Hz() const { return m_channel_spacing_Hz; }
    void setChannelSpacing_Hz(double spacing_Hz) { m_channel_spacing_Hz = spacing_Hz; }

    // Replaces the stored result from the measured source's spectra. `span_start_Hz` and
    // `span_stop_Hz` are the displayed span the bands must lie inside. `specs` are the
    // selected source's displayed spectra (one probe's trace, or every visible trace).
    void measure(const std::vector<const Spectrum *> &specs, double span_start_Hz,
                 double span_stop_Hz);
    const Result &result() const { return m_result; }

  private:
    Result m_result;
    bool m_visible = false;
    bool m_auto_centre = true;
    double m_centre_Hz = 0.0;
    double m_main_bandwidth_Hz = 10.0e6;
    double m_adjacent_bandwidth_Hz = 10.0e6;
    double m_channel_spacing_Hz = 10.0e6;
};
