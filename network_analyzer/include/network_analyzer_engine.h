#pragma once

#include "measurement_chain_runner.h"
#include "spectrum.h"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

class NodeGraphEngine;

// Idealized two-port instrument presented as a singleton floating panel (like
// the Spectrum Analyzer). Not an IComponentEngine: no graph node, no pins, no
// ComponentRegistry row. Two probe points (Point A = reference/upstream,
// Point B = measured/downstream) are stored as output pin ids but used
// asymmetrically: Point A selects the source component whose output the
// stimulus replaces, while Point B selects the exact output port read as the
// response. findMeasurementChainPath() collects every component on a forward
// path between them, including branches that rejoin at a switch, combiner, or
// multi-port passive (see measurement_chain_runner.h for the rejected
// topologies), and IsolatedChainRunner runs that circuit on private clones fed
// a synthetic tone-comb stimulus ("cheat" mode — the real, live simulation and
// every real component's state are never read for signal purposes and never
// written to).
//
// Gain_dB at a sweep point is the FIRST output tone at that frequency (NaN when
// that tone is more than 100 dB below the stimulus, even if a stronger tone
// follows it), and NF_dB = 10*log10(P_noise,out / (G_linear * kT)) with
// G_linear = 10^(Gain_dB/10), so NF inherits Gain's tone choice. Same-frequency
// tones are not summed, because harmonics/IMD from a nonlinear stage can land
// on another sweep point. A 2:1 switch emits its selected throw's tones first,
// so through a filter bank Gain is the selected throw's tone where that throw
// carries one, else the other throw's leakage if that throw carries one (a
// non-S-parameter IdealFilter drops out-of-passband tones), else NaN. Where
// both throws carry a tone, Gain omits the unselected one, while P_noise,out
// still includes both throws' noise.
//
// v3 replaces the v1/v2 wired-pin engine entirely: no ComponentEngineBase, no
// outputPinId()/inputPinId(), no writing to outputs[0] of a real graph node.
class NetworkAnalyzerEngine {
  public:
    // How the analyzer derives noise figure from its sweep.
    //   kT      — output noise referred to the input against kT at 290 K through the measured
    //             gain.
    //   YFactor — the synthetic source is run cold (290 K) and hot (ENR over 290 K), and
    //             NF = ENR - 10*log10(Y - 1) with Y = P_hot / P_cold at each point.
    enum class NoiseFigureMode { kT, YFactor };
    enum class MeasurementMode { SamePlane, SingleConversion };
    enum class ConversionProduct { Difference, Sum };

    void setMeasurementMode(MeasurementMode mode) { m_measurement_mode = mode; }
    MeasurementMode measurementMode() const { return m_measurement_mode; }
    void setConversionProduct(ConversionProduct product) { m_conversion_product = product; }
    ConversionProduct conversionProduct() const { return m_conversion_product; }
    nlohmann::json conversionSettings() const;
    void restoreConversionSettings(const nlohmann::json &settings);

    NetworkAnalyzerEngine(const NodeGraphEngine &graph, const IMeasurementChainHost &host);

    void setStartFrequency(double hz);
    void setStopFrequency(double hz);
    void setPoints(int n); // clamped to [2, 2001]
    void setStimulusPower(double dBm);

    void setNoiseFigureMode(NoiseFigureMode mode) { m_noise_figure_mode = mode; }
    NoiseFigureMode noiseFigureMode() const { return m_noise_figure_mode; }
    // Excess noise ratio of the Y-factor synthetic source, over the 290 K cold state.
    void setSourceEnrDb(double enr_db) { m_source_enr_dB = enr_db; }
    double sourceEnrDb() const { return m_source_enr_dB; }

    // Point A/B are output pin ids — the same identifier space NodeGraphEngine's
    // probe mechanism uses (resolved to a SignalNode+output_index via the same
    // pin lookup); -1 = unset.
    void setPointA(int pin_id);
    void setPointB(int pin_id);
    int pointAPin() const { return m_point_a_pin; }
    int pointBPin() const { return m_point_b_pin; }

    double startFrequency() const { return m_start_freq; }
    double stopFrequency() const { return m_stop_freq; }
    int points() const { return m_points; }
    double stimulusPower() const { return m_stimulus_power_dBm; }

    // Results for the widget. NaN at an index = no path, an unsupported topology, no matching tone
    // found at Point B on the isolated clones, a first matching tone more than 100 dB below the
    // stimulus, or a tone/bin an S-parameter block flagged out of band (its value is a held edge).
    const std::vector<double> &sweepFrequencies() const { return m_stimulus_freqs; }
    const std::vector<double> &gainDb() const { return m_gain_dB; }
    const std::vector<double> &noiseFigureDb() const { return m_nf_dB; }
    const std::string &sweepIssue() const { return m_sweep_issue; }
    const std::vector<double> &convertedFrequencies() const { return m_converted_freqs; }
    std::string_view conversionGainIssue(std::size_t i) const;
    std::string_view conversionNoiseIssue(std::size_t i) const;
    // dy/dx of the unwrapped response phase: tau(f) = -(1/360)*d(phase_deg)/df, in seconds.
    // In Single Conversion the phase is the coherent selected-product response and f is the
    // converted output frequency tracked through the mixers' plane map.
    const std::vector<double> &groupDelayS() const { return m_group_delay_s; }

    // Called each frame while visible: path discovery and the component-state
    // signature are cheap; the clone-and-cascade is skipped when the path or
    // sweep parameters have not changed.
    void update();

    // Project-level state (this class is not an IComponentEngine).
    nlohmann::json serialize() const;
    void deserialize(const nlohmann::json &);

  private:
    const NodeGraphEngine &m_graph;

    const IMeasurementChainHost &m_host; // resolves live engines + builds clone passes

    double m_start_freq = 1e9;
    double m_stop_freq = 6e9;
    int m_points = 201;
    double m_stimulus_power_dBm = -30.0; // small-signal/linear by default
    NoiseFigureMode m_noise_figure_mode = NoiseFigureMode::kT;
    MeasurementMode m_measurement_mode = MeasurementMode::SamePlane;
    ConversionProduct m_conversion_product = ConversionProduct::Difference;
    double m_source_enr_dB = 15.0; // typical noise-source ENR; only used in Y-factor mode
    int m_point_a_pin = -1;
    int m_point_b_pin = -1;
    bool m_sweep_params_dirty = true;

    std::vector<double> m_stimulus_freqs; // == m_stimulus.frequencies
    std::vector<double> m_gain_dB;
    std::vector<double> m_nf_dB;
    std::vector<double> m_group_delay_s;
    std::vector<double> m_converted_freqs;
    std::vector<double> m_cached_conversion_grid;
    std::vector<std::string_view> m_conversion_gain_issues;
    std::vector<std::string_view> m_conversion_noise_issues;
    std::string_view m_conversion_path_issue;
    std::string m_sweep_issue;
    std::string m_cached_signature; // see computeMeasurement()'s dirty-check
    Spectrum m_stimulus;            // private tone-comb stimulus, not attached to any node

    void rebuildStimulus();
    void computeMeasurement();
    void computeConversion(const MeasurementChainPath &path, const Spectrum &source_grid);
    void clearConversionResult();
};
