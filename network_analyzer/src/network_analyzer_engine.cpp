#include "network_analyzer_engine.h"

#include "common.h"
#include "component_interface.h"
#include "group_delay.h"
#include "sweep_response.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>

NetworkAnalyzerEngine::NetworkAnalyzerEngine(const NodeGraphEngine &graph,
                                             const IMeasurementChainHost &host)
    : m_graph(graph), m_host(host) {}

void NetworkAnalyzerEngine::setStartFrequency(double hz) {
    if (hz != m_start_freq) {
        m_start_freq = hz;
        m_sweep_params_dirty = true;
    }
}

void NetworkAnalyzerEngine::setStopFrequency(double hz) {
    if (hz != m_stop_freq) {
        m_stop_freq = hz;
        m_sweep_params_dirty = true;
    }
}

void NetworkAnalyzerEngine::setPoints(int n) {
    int clamped = std::clamp(n, 2, 2001);
    if (clamped != m_points) {
        m_points = clamped;
        m_sweep_params_dirty = true;
    }
}

void NetworkAnalyzerEngine::setStimulusPower(double dBm) {
    if (dBm != m_stimulus_power_dBm) {
        m_stimulus_power_dBm = dBm;
        m_sweep_params_dirty = true;
    }
}

void NetworkAnalyzerEngine::setPointA(int pin_id) { m_point_a_pin = pin_id; }
void NetworkAnalyzerEngine::setPointB(int pin_id) { m_point_b_pin = pin_id; }

void NetworkAnalyzerEngine::rebuildStimulus() {
    m_stimulus_freqs = linearSweepFrequencies(m_start_freq, m_stop_freq, m_points);
    m_stimulus = sweepStimulus(m_stimulus_freqs, m_stimulus_power_dBm);
    m_gain_dB.assign(m_stimulus_freqs.size(), std::numeric_limits<double>::quiet_NaN());
    m_nf_dB.assign(m_stimulus_freqs.size(), std::numeric_limits<double>::quiet_NaN());
    m_group_delay_s.assign(m_stimulus_freqs.size(), std::numeric_limits<double>::quiet_NaN());
}

void NetworkAnalyzerEngine::computeMeasurement() {
    const size_t N = m_stimulus_freqs.size();
    const double nan = std::numeric_limits<double>::quiet_NaN();

    const bool conversion = m_measurement_mode == MeasurementMode::SingleConversion;
    auto path = findMeasurementChainPath(m_graph, m_host, m_point_a_pin, m_point_b_pin);
    if (!path || path->components.size() < 2) {
        m_gain_dB.assign(N, nan);
        m_nf_dB.assign(N, nan);
        m_group_delay_s.assign(N, nan);
        m_cached_signature.clear();
        m_sweep_issue.clear();
        clearConversionResult();
        if (conversion)
            m_conversion_path_issue = "No supported path from Point A to Point B.";
        return;
    }

    std::string signature = path->signature();
    char sweep_buf[224];
    std::snprintf(sweep_buf, sizeof(sweep_buf), "%.17g,%.17g,%d,%.17g,%d,%d,%d,%.17g", m_start_freq,
                  m_stop_freq, m_points, m_stimulus_power_dBm, m_point_a_pin, m_point_b_pin,
                  static_cast<int>(m_noise_figure_mode), m_source_enr_dB);
    signature += sweep_buf;
    const Spectrum *source_grid = nullptr;
    if (conversion) {
        const auto port = static_cast<std::size_t>(path->edges.front().output_port);
        source_grid = &path->components.front()->node().outputs[port];
        signature += m_conversion_product == ConversionProduct::Sum ? ",sum" : ",difference";
        signature += source_grid->is_complex_baseband ? ",complex" : ",real";
    }
    if (signature == m_cached_signature &&
        (!source_grid || source_grid->frequencies == m_cached_conversion_grid))
        return;
    m_cached_signature = std::move(signature);

    m_gain_dB.assign(N, std::numeric_limits<double>::quiet_NaN());
    m_nf_dB.assign(N, std::numeric_limits<double>::quiet_NaN());
    m_group_delay_s.assign(N, nan);
    clearConversionResult();
    m_sweep_issue = path->unavailableReason();
    if (!m_sweep_issue.empty())
        return;
    if (conversion) {
        m_cached_conversion_grid = source_grid->frequencies;
        computeConversion(*path, *source_grid);
        return;
    }
    IsolatedChainRunner runner(m_host);
    if (!runner.prepare(*path))
        return;

    // The cold run always runs: it sets gain, the response phase, and the kT noise figure. Gain
    // reads the first matching tone at f (see the header): at a 2:1 switch that is the selected
    // throw's tone when present, otherwise the other throw's leakage if any, and never a sum of
    // throws.
    const Spectrum *cold_response = runner.run(m_stimulus);
    if (!cold_response)
        return;
    const auto cold_points = readSweepResponse(m_stimulus_freqs, *cold_response);
    std::vector<double> response_phase(N, nan);
    for (size_t i = 0; i < N; ++i) {
        const SweepPointResponse &point = cold_points[i];
        // A tone an S-parameter block flagged out of band carries a held edge value, not a
        // measurement: leave the point NaN.
        if (!point.tone_dBm || point.tone_out_of_band)
            continue;
        const double gain_dB = *point.tone_dBm - m_stimulus_power_dBm;
        if (gain_dB < -100.0)
            continue; // indistinguishable from noise floor -> no data
        m_gain_dB[i] = gain_dB;
        if (point.tone_phase_deg)
            response_phase[i] = *point.tone_phase_deg;
    }

    if (m_noise_figure_mode == NoiseFigureMode::kT) {
        for (size_t i = 0; i < N; ++i) {
            // A bin flagged out of band leaves NF NaN.
            const SweepPointResponse &point = cold_points[i];
            if (!std::isfinite(m_gain_dB[i]) || !point.noise_total_W || point.noise_out_of_band)
                continue;
            m_nf_dB[i] = sweepNoiseFigure_dB(*point.noise_total_W, m_gain_dB[i]);
        }
    } else if (m_source_enr_dB > 0.0 && std::isfinite(m_source_enr_dB)) {
        // Y-factor: source hot temperature = T * (1 + ENR_linear) over the 290 K cold run.
        const double hot_temperature = T * (1.0 + std::pow(10.0, m_source_enr_dB / 10.0));
        Spectrum hot_stimulus =
            sweepStimulus(m_stimulus_freqs, m_stimulus_power_dBm, hot_temperature);
        const Spectrum *hot_response = runner.run(hot_stimulus);
        if (hot_response) {
            const auto hot_points = readSweepResponse(m_stimulus_freqs, *hot_response);
            for (size_t i = 0; i < N; ++i) {
                const SweepPointResponse &cold = cold_points[i];
                const SweepPointResponse &hot = hot_points[i];
                if (!std::isfinite(m_gain_dB[i]) || !cold.noise_total_W || cold.noise_out_of_band ||
                    !hot.noise_total_W || hot.noise_out_of_band)
                    continue;
                m_nf_dB[i] =
                    yFactorNoiseFigure_dB(*hot.noise_total_W, *cold.noise_total_W, m_source_enr_dB);
            }
        }
    }

    // Group delay follows the same measured points; an absent point carries a NaN into the
    // derivative.
    m_group_delay_s = rf_dsp::groupDelaySeconds(m_stimulus_freqs, response_phase);
}

void NetworkAnalyzerEngine::update() {
    if (m_sweep_params_dirty) {
        rebuildStimulus();
        m_sweep_params_dirty = false;
    }
    computeMeasurement();
}

nlohmann::json NetworkAnalyzerEngine::serialize() const {
    auto settings = conversionSettings();
    settings.update(nlohmann::json{
        {"start_freq_hz", m_start_freq},
        {"stop_freq_hz", m_stop_freq},
        {"points", m_points},
        {"stimulus_power_dBm", m_stimulus_power_dBm},
        {"noise_figure_mode", m_noise_figure_mode == NoiseFigureMode::YFactor ? "yfactor" : "kt"},
        {"source_enr_dB", m_source_enr_dB},
        {"point_a_pin", m_point_a_pin},
        {"point_b_pin", m_point_b_pin}});
    return settings;
}

void NetworkAnalyzerEngine::deserialize(const nlohmann::json &j) {
    restoreConversionSettings(j);
    m_start_freq = j.value("start_freq_hz", 1e9);
    m_stop_freq = j.value("stop_freq_hz", 6e9);
    m_points = std::clamp(j.value("points", 201), 2, 2001);
    m_stimulus_power_dBm = j.value("stimulus_power_dBm", -30.0);
    m_noise_figure_mode = j.value("noise_figure_mode", std::string("kt")) == "yfactor"
                              ? NoiseFigureMode::YFactor
                              : NoiseFigureMode::kT;
    const double enr_dB = j.value("source_enr_dB", 15.0);
    m_source_enr_dB = std::isfinite(enr_dB) ? enr_dB : 15.0;
    m_point_a_pin = j.value("point_a_pin", -1);
    m_point_b_pin = j.value("point_b_pin", -1);
    m_sweep_params_dirty = true;
}
