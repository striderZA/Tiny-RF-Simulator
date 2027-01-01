#pragma once

#include "receiver_requirements.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class IMeasurementChainHost;
class NodeGraphEngine;

class IsolatedChainRunner;

struct ReceiverPerformanceMeasurements {
    std::vector<double> output_power_dBm;
    std::vector<double> iip3_dBm;
    // Strongest-tone SNR at each sweep point over the mode's SNR bandwidth (aligned with the
    // sweep grid); empty when SNR is not requested.
    std::vector<double> snr_dB;
    // Gain at each requested out-of-band point frequency (aligned with the request's
    // oob_frequencies_Hz), measured through the same A/B path and stimulus rule as the analyzer.
    std::vector<double> oob_gain_dB;
    std::string unavailable_reason;
};

// What one sweep measures. update(config, ...) derives it from the requirements config; the agent
// tool builds it directly.
struct ReceiverMeasurementRequest {
    bool output_power = false;               // measure output power
    bool iip3 = false;                       // measure IIP3
    bool snr = false;                        // measure SNR when a bandwidth and input level are set
    std::optional<double> snr_bandwidth_Hz;  // SNR noise bandwidth, used when snr is true
    std::optional<double> input_level_dBm;   // explicit source level; skips the generator
    std::optional<double> reference_tone_Hz; // engaged selector; nullopt picks a sole tone
    std::optional<ReceiverIIP3TestSettings> iip3_settings; // used when iip3 is true
    // Out-of-band gain points measured through the same A/B path at oob_stimulus_power_dBm.
    std::vector<double> oob_frequencies_Hz;
    double oob_stimulus_power_dBm = -30.0; // the analyzer's small-signal stimulus by default
};

class ReceiverPerformanceMeasurementEngine {
  public:
    ReceiverPerformanceMeasurementEngine(const NodeGraphEngine &graph,
                                         const IMeasurementChainHost &host);
    ~ReceiverPerformanceMeasurementEngine();

    void update(const ReceiverRequirementsConfig &config, int point_a_pin, int point_b_pin,
                const std::vector<double> &sweep_frequencies_Hz,
                double oob_stimulus_power_dBm = -30.0);
    void update(const ReceiverMeasurementRequest &request, int point_a_pin, int point_b_pin,
                const std::vector<double> &sweep_frequencies_Hz);
    bool isInProgress() const { return m_in_progress; }
    const ReceiverPerformanceMeasurements &measurements() const { return m_measurements; }

    // Optional cap on the scratch chain runs one update() performs, on top of
    // its 4 ms wall-clock budget; std::nullopt (the default) leaves only the
    // time budget. A cap makes a sweep's progress per call independent of how
    // fast the build runs, which tests rely on to observe it mid-sweep.
    void setMaxRunsPerUpdate(std::optional<std::size_t> max_runs) {
        m_max_runs_per_update = max_runs;
    }

  private:
    const NodeGraphEngine &m_graph;
    const IMeasurementChainHost &m_host;
    ReceiverPerformanceMeasurements m_measurements;
    std::string m_cached_request;
    bool m_has_cached_request = false;
    std::unique_ptr<IsolatedChainRunner> m_runner;
    std::vector<double> m_sweep_frequencies_Hz;
    std::optional<std::pair<double, double>> m_output_tone_power_phase;
    bool m_measure_output_power = false;
    bool m_measure_snr = false;
    bool m_snr_has_level = false;
    double m_snr_bandwidth_Hz = 0.0;
    std::vector<double> m_oob_frequencies_Hz;
    std::vector<std::size_t> m_oob_order;
    double m_oob_stimulus_power_dBm = -30.0;
    bool m_oob_pending = false;
    std::optional<ReceiverIIP3TestSettings> m_iip3_settings;
    std::optional<std::size_t> m_iip3_level_count;
    std::size_t m_current_center = 0;
    std::size_t m_current_iip3_level = 0;
    enum class CenterStage { OutputTone, IIP3 };
    CenterStage m_center_stage = CenterStage::OutputTone;
    std::vector<std::pair<double, double>> m_lower_fundamental;
    std::vector<std::pair<double, double>> m_upper_fundamental;
    std::vector<std::pair<double, double>> m_lower_im3;
    std::vector<std::pair<double, double>> m_upper_im3;
    std::uint64_t m_spectrum_generation = 0;
    bool m_in_progress = false;
    std::optional<std::size_t> m_max_runs_per_update;
};
