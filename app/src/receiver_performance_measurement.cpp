#include "receiver_performance_measurement.h"

#include "band_power.h"
#include "common.h"
#include "component_interface.h"
#include "measurement_chain_runner.h"
#include "node_graph_engine.h"
#include "output_snr.h"
#include "signal_generator_engine.h"
#include "sweep_response.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr double kUnavailable = std::numeric_limits<double>::quiet_NaN();

bool closeFrequency(double actual, double expected,
                    double maximum_tolerance = std::numeric_limits<double>::infinity()) {
    if (!std::isfinite(actual) || !std::isfinite(expected) || !(maximum_tolerance > 0.0))
        return false;
    const double tolerance =
        std::min(std::max(1.0, std::abs(expected) * 1.0e-12), maximum_tolerance);
    return std::abs(actual - expected) <= tolerance;
}

// The analyzer sweep grid doubles as the noise grid for a single-tone SNR run so the output
// spectrum has the same bin spacing and mechanism; a one-point or non-uniform test grid gets a
// local band around the tone instead.
std::vector<double> snrNoiseGrid(const std::vector<double> &sweep, double center,
                                 double bandwidth_Hz) {
    if (rf_power::validFrequencyGrid(sweep))
        return sweep;
    const double half = bandwidth_Hz / 2.0;
    if (std::isfinite(half) && half > 0.0 && center - half < center && center < center + half &&
        center - half >= MIN_FREQ && center + half <= MAX_FREQ)
        return {center - half, center, center + half};
    if (std::isfinite(center + bandwidth_Hz) && center + bandwidth_Hz > center &&
        center + bandwidth_Hz <= MAX_FREQ)
        return {center, center + bandwidth_Hz};
    if (std::isfinite(center - bandwidth_Hz) && center - bandwidth_Hz < center &&
        center - bandwidth_Hz >= MIN_FREQ)
        return {center - bandwidth_Hz, center};
    return {};
}

std::optional<double>
tonePower(const Spectrum *spectrum, double frequency_Hz,
          double maximum_tolerance = std::numeric_limits<double>::infinity()) {
    if (!spectrum || !std::isfinite(frequency_Hz))
        return std::nullopt;

    double reference_dBm = -std::numeric_limits<double>::infinity();
    std::vector<const Spectrum::Tone *> matches;
    for (const auto &tone : spectrum->tones) {
        if (!closeFrequency(tone.freq_Hz, frequency_Hz, maximum_tolerance))
            continue;
        if (!std::isfinite(tone.power_dBm) || !std::isfinite(tone.phase_deg))
            return std::nullopt;
        reference_dBm = std::max(reference_dBm, tone.power_dBm);
        matches.push_back(&tone);
    }
    if (matches.empty())
        return std::nullopt;

    // Normalize against the strongest record to avoid overflow/underflow while
    // adding RMS-voltage phasors. Power ratios become voltage ratios in dB.
    double in_phase = 0.0;
    double quadrature = 0.0;
    double amplitude_sum = 0.0;
    for (const auto *tone : matches) {
        const double amplitude = std::pow(10.0, (tone->power_dBm - reference_dBm) / 20.0);
        const double phase = tone->phase_deg * (std::acos(-1.0) / 180.0);
        in_phase += amplitude * std::cos(phase);
        quadrature += amplitude * std::sin(phase);
        amplitude_sum += amplitude;
    }
    const double resultant = std::hypot(in_phase, quadrature);
    if (!(resultant > kCoherentCancelRelTol * amplitude_sum) || !std::isfinite(resultant))
        return std::nullopt;
    const double power_dBm = reference_dBm + 20.0 * std::log10(resultant);
    return std::isfinite(power_dBm) ? std::optional<double>(power_dBm) : std::nullopt;
}

struct LineFit {
    double slope;
    double intercept;
    double rms_error;
};

std::optional<LineFit> fitLine(const std::vector<std::pair<double, double>> &points) {
    if (points.size() < 3)
        return std::nullopt;
    double mean_x = 0.0;
    double mean_y = 0.0;
    for (const auto &[x, y] : points) {
        if (!std::isfinite(x) || !std::isfinite(y))
            return std::nullopt;
        mean_x += x;
        mean_y += y;
    }
    mean_x /= static_cast<double>(points.size());
    mean_y /= static_cast<double>(points.size());
    double xx = 0.0;
    double xy = 0.0;
    for (const auto &[x, y] : points) {
        xx += (x - mean_x) * (x - mean_x);
        xy += (x - mean_x) * (y - mean_y);
    }
    if (!(xx > 0.0))
        return std::nullopt;
    const double slope = xy / xx;
    const double intercept = mean_y - slope * mean_x;
    double squared_error = 0.0;
    for (const auto &[x, y] : points) {
        const double residual = y - (slope * x + intercept);
        squared_error += residual * residual;
    }
    const double rms_error = std::sqrt(squared_error / static_cast<double>(points.size()));
    if (!std::isfinite(slope) || !std::isfinite(intercept) || !std::isfinite(rms_error))
        return std::nullopt;
    return LineFit{slope, intercept, rms_error};
}

std::optional<double> estimateIIP3(const std::vector<std::pair<double, double>> &fundamental,
                                   const std::vector<std::pair<double, double>> &im3) {
    const auto fundamental_fit = fitLine(fundamental);
    const auto im3_fit = fitLine(im3);
    if (!fundamental_fit || !im3_fit)
        return std::nullopt;

    // The analytic single-stage and cascade fixtures have fundamental and IM3
    // slopes of 1 and 3 dB/dB in their uncompressed region. The ±0.35 slope
    // window and 1 dB RMS residual ceiling admit their measured model deviations
    // while rejecting the compressed/non-cubic -20..20 dBm fixture.
    if (std::abs(fundamental_fit->slope - 1.0) > 0.35 || std::abs(im3_fit->slope - 3.0) > 0.35 ||
        fundamental_fit->rms_error > 1.0 || im3_fit->rms_error > 1.0)
        return std::nullopt;
    const double denominator = im3_fit->slope - fundamental_fit->slope;
    if (!(denominator > 0.0))
        return std::nullopt;
    const double intercept = (fundamental_fit->intercept - im3_fit->intercept) / denominator;
    if (!std::isfinite(intercept))
        return std::nullopt;
    return intercept;
}

// Finds the first 1 dB gain-compression crossing on an ascending input-power sweep. The
// small-signal gain is the gain at the lowest valid input level; compression(P) is that gain
// minus the gain at P. The crossing is linearly interpolated in input dBm between the last valid
// sample below 1 dB compression and the first valid sample at or above it. Returns
// {input_p1db_dBm, output_p1db_dBm}, where output P1dB is the small-signal output level at
// compression (input P1dB + small-signal gain), matching RF Budget's P1dB-out convention.
// nullopt when no valid crossing exists: no compression was reached in the sweep, the first
// sample was invalid, or there are too few valid samples.
std::optional<std::pair<double, double>> estimateP1dB(const std::vector<double> &levels_dBm,
                                                      const std::vector<double> &gain_dB) {
    const std::size_t count = std::min(levels_dBm.size(), gain_dB.size());
    std::optional<double> small_signal_gain;
    std::optional<double> previous_level;
    std::optional<double> previous_compression;
    for (std::size_t i = 0; i < count; ++i) {
        const double level = levels_dBm[i];
        const double gain = gain_dB[i];
        if (!std::isfinite(level) || !std::isfinite(gain))
            continue;
        if (!small_signal_gain) {
            small_signal_gain = gain;
            previous_level = level;
            previous_compression = 0.0;
            continue;
        }
        const double compression = *small_signal_gain - gain;
        if (compression >= 1.0) {
            if (!previous_level || !previous_compression)
                return std::nullopt;
            const double denominator = compression - *previous_compression;
            const double fraction =
                denominator > 0.0 ? (1.0 - *previous_compression) / denominator : 0.0;
            const double clamped = std::clamp(fraction, 0.0, 1.0);
            const double input_p1db = *previous_level + clamped * (level - *previous_level);
            if (!std::isfinite(input_p1db))
                return std::nullopt;
            return std::pair{input_p1db, input_p1db + *small_signal_gain};
        }
        previous_level = level;
        previous_compression = compression;
    }
    return std::nullopt;
}

// The cache key holds only inputs that change measured samples. Pass/fail
// limits and the band are re-evaluated against retained samples every frame,
// links off the measured path never reach the scratch clones, and the path
// signature already serializes every path component (including Point A's
// generator) and every link between them, so a switched filter bank's throws
// and wiring are covered. Conditions of a disabled metric are omitted because
// update() never reads them.
std::string requestKey(const ReceiverMeasurementRequest &request, int point_a_pin, int point_b_pin,
                       const std::vector<double> &sweep,
                       const std::optional<MeasurementChainPath> &path) {
    nlohmann::json key;
    key["point_a"] = point_a_pin;
    key["point_b"] = point_b_pin;
    key["grid"] = sweep;
    key["output_enabled"] = request.output_power;
    key["tone_selector"] = request.output_power && request.reference_tone_Hz
                               ? nlohmann::json(*request.reference_tone_Hz)
                               : nlohmann::json(nullptr);
    key["input_level"] = (request.output_power || request.snr) && request.input_level_dBm
                             ? nlohmann::json(*request.input_level_dBm)
                             : nlohmann::json(nullptr);
    key["snr_enabled"] = request.snr;
    key["snr_bandwidth"] = request.snr && request.snr_bandwidth_Hz
                               ? nlohmann::json(*request.snr_bandwidth_Hz)
                               : nlohmann::json(nullptr);
    key["iip3_enabled"] = request.iip3;
    if (request.iip3 && request.iip3_settings) {
        const auto &settings = *request.iip3_settings;
        key["iip3_settings"] = {{"spacing", settings.tone_spacing_Hz},
                                {"start", settings.input_start_dBm},
                                {"stop", settings.input_stop_dBm},
                                {"step", settings.input_step_dB}};
    } else {
        key["iip3_settings"] = nullptr;
    }
    key["p1db_enabled"] = request.p1db;
    if (request.p1db && request.p1db_settings) {
        const auto &settings = *request.p1db_settings;
        key["p1db_settings"] = {{"start", settings.input_start_dBm},
                                {"stop", settings.input_stop_dBm},
                                {"step", settings.input_step_dB}};
    } else {
        key["p1db_settings"] = nullptr;
    }
    key["oob_frequencies"] = request.oob_frequencies_Hz;
    key["oob_stimulus"] = request.oob_frequencies_Hz.empty()
                              ? nlohmann::json(nullptr)
                              : nlohmann::json(request.oob_stimulus_power_dBm);
    key["path"] = path ? nlohmann::json(path->signature()) : nlohmann::json(nullptr);
    return key.dump();
}
} // namespace

ReceiverPerformanceMeasurementEngine::ReceiverPerformanceMeasurementEngine(
    const NodeGraphEngine &graph, const IMeasurementChainHost &host)
    : m_graph(graph), m_host(host) {}

ReceiverPerformanceMeasurementEngine::~ReceiverPerformanceMeasurementEngine() = default;

void ReceiverPerformanceMeasurementEngine::update(const ReceiverRequirementsConfig &config,
                                                  int point_a_pin, int point_b_pin,
                                                  const std::vector<double> &sweep_frequencies_Hz,
                                                  double oob_stimulus_power_dBm) {
    const auto &conditions = config.measurement_conditions;
    ReceiverMeasurementRequest request;
    request.output_power =
        config.output_power.has_value() && conditions.input_level_dBm.has_value();
    request.snr = config.snr.has_value();
    if (request.snr)
        request.snr_bandwidth_Hz = config.snr->bandwidth_Hz;
    if ((request.output_power || request.snr) && conditions.input_level_dBm)
        request.input_level_dBm = conditions.input_level_dBm;
    request.iip3 = config.iip3_min_dBm.has_value() && conditions.iip3.has_value();
    if (request.iip3)
        request.iip3_settings = conditions.iip3;
    request.p1db = config.input_p1db_min_dBm.has_value() && conditions.p1db.has_value();
    if (request.p1db)
        request.p1db_settings = conditions.p1db;
    if (config.gain && !config.oob_suppression.empty() && !sweep_frequencies_Hz.empty()) {
        request.oob_frequencies_Hz = receiverOOBSuppressionFrequencies(config);
        request.oob_stimulus_power_dBm = oob_stimulus_power_dBm;
    }
    update(request, point_a_pin, point_b_pin, sweep_frequencies_Hz);
}

void ReceiverPerformanceMeasurementEngine::update(const ReceiverMeasurementRequest &request,
                                                  int point_a_pin, int point_b_pin,
                                                  const std::vector<double> &sweep_frequencies_Hz) {
    const auto path = findMeasurementChainPath(m_graph, m_host, point_a_pin, point_b_pin);
    // An explicit input level supplies the source power, so Point A's generator is
    // neither required nor read.
    SignalGeneratorEngine *generator = nullptr;
    if (request.output_power && !request.input_level_dBm) {
        const int source_node = m_graph.nodeIdForPin(point_a_pin);
        IComponentEngine *source =
            source_node >= 0 ? m_host.componentForNode(source_node) : nullptr;
        if (source && source->type_name() == "generator")
            generator = dynamic_cast<SignalGeneratorEngine *>(source);
    }
    const std::string key =
        requestKey(request, point_a_pin, point_b_pin, sweep_frequencies_Hz, path);
    const bool same_request = m_has_cached_request && key == m_cached_request;
    if (same_request && !m_in_progress)
        return;

    const auto has_supported_iip3_center = [this](double center) {
        if (!m_iip3_settings || !m_iip3_level_count || !std::isfinite(center))
            return false;
        const double spacing = m_iip3_settings->tone_spacing_Hz;
        if (!std::isfinite(spacing) || !(spacing > 0.0))
            return false;
        const double low = center - spacing / 2.0;
        const double high = center + spacing / 2.0;
        const double lower_im3 = 2.0 * low - high;
        const double upper_im3 = 2.0 * high - low;
        if (!(low > 0.0))
            return false;
        const double frequencies[] = {low, high, lower_im3, upper_im3};
        for (double frequency : frequencies) {
            if (!std::isfinite(frequency) || frequency < MIN_FREQ || frequency > MAX_FREQ)
                return false;
        }
        for (std::size_t i = 0; i < 4; ++i) {
            for (std::size_t j = i + 1; j < 4; ++j) {
                if (frequencies[i] == frequencies[j])
                    return false;
            }
        }
        return true;
    };

    const auto has_supported_p1db_center = [](double center) {
        return std::isfinite(center) && center > 0.0 && center >= MIN_FREQ && center <= MAX_FREQ;
    };

    if (!same_request) {
        m_runner.reset();
        m_cached_request = key;
        m_has_cached_request = true;
        m_measurements.output_power_dBm.assign(sweep_frequencies_Hz.size(), kUnavailable);
        m_measurements.iip3_dBm.assign(sweep_frequencies_Hz.size(), kUnavailable);
        m_measurements.snr_dB.assign(request.snr ? sweep_frequencies_Hz.size() : 0, kUnavailable);
        m_measurements.oob_gain_dB.assign(request.oob_frequencies_Hz.size(), kUnavailable);
        m_measurements.input_p1db_dBm.assign(sweep_frequencies_Hz.size(), kUnavailable);
        m_measurements.output_p1db_dBm.assign(sweep_frequencies_Hz.size(), kUnavailable);
        m_measurements.p1db_input_levels_dBm.clear();
        m_measurements.p1db_gain_dB.clear();
        m_measurements.frequencies_Hz = sweep_frequencies_Hz;
        m_sweep_frequencies_Hz = sweep_frequencies_Hz;
        m_output_tone_power_phase.reset();
        m_measure_output_power = request.output_power;
        m_measure_snr = request.snr;
        m_snr_has_level =
            request.snr && request.input_level_dBm && std::isfinite(*request.input_level_dBm);
        m_snr_bandwidth_Hz = request.snr_bandwidth_Hz.value_or(0.0);
        m_oob_frequencies_Hz = request.oob_frequencies_Hz;
        m_oob_order.clear();
        m_oob_stimulus_power_dBm = request.oob_stimulus_power_dBm;
        m_oob_pending = false;
        m_iip3_settings.reset();
        m_iip3_level_count.reset();
        m_p1db_settings.reset();
        m_p1db_level_count.reset();
        m_current_center = 0;
        m_current_iip3_level = 0;
        m_current_p1db_level = 0;
        m_center_stage = CenterStage::OutputTone;
        m_lower_fundamental.clear();
        m_upper_fundamental.clear();
        m_lower_im3.clear();
        m_upper_im3.clear();
        m_in_progress = false;

        m_measurements.unavailable_reason = path ? path->unavailableReason() : std::string{};
        if (!path || !m_measurements.unavailable_reason.empty())
            return;
        auto runner = std::make_unique<IsolatedChainRunner>(m_host);
        if (!runner->prepare(*path))
            return;
        m_runner = std::move(runner);

        if (request.output_power || m_snr_has_level) {
            if (request.input_level_dBm) {
                m_output_tone_power_phase = std::pair{*request.input_level_dBm, 0.0};
            } else if (generator) {
                const auto &tones = generator->tones();
                const auto selector = request.reference_tone_Hz;
                const Spectrum::Tone *selected_tone = nullptr;
                if (selector || tones.size() == 1) {
                    const double frequency = selector ? *selector : tones.front().freq_Hz;
                    for (const auto &tone : tones) {
                        if (tone.freq_Hz != frequency)
                            continue;
                        if (selected_tone) {
                            selected_tone = nullptr;
                            break;
                        }
                        selected_tone = &tone;
                    }
                }
                if (selected_tone)
                    m_output_tone_power_phase =
                        std::pair{selected_tone->power_dBm, selected_tone->phase_deg};
            }
        }

        if (request.iip3 && request.iip3_settings) {
            m_iip3_settings = request.iip3_settings;
            m_iip3_level_count = receiverIIP3LevelCount(*m_iip3_settings);
        }
        if (m_iip3_level_count) {
            m_lower_fundamental.reserve(*m_iip3_level_count);
            m_upper_fundamental.reserve(*m_iip3_level_count);
            m_lower_im3.reserve(*m_iip3_level_count);
            m_upper_im3.reserve(*m_iip3_level_count);
        }
        if (request.p1db && request.p1db_settings) {
            m_p1db_settings = request.p1db_settings;
            m_p1db_level_count = receiverP1dBLevelCount(*m_p1db_settings);
        }
        if (m_p1db_level_count) {
            const std::size_t count = *m_p1db_level_count;
            m_measurements.p1db_input_levels_dBm.resize(count);
            for (std::size_t level = 0; level < count; ++level) {
                m_measurements.p1db_input_levels_dBm[level] =
                    m_p1db_settings->input_start_dBm +
                    static_cast<double>(level) * m_p1db_settings->input_step_dB;
            }
            m_measurements.p1db_gain_dB.assign(sweep_frequencies_Hz.size(),
                                               std::vector<double>(count, kUnavailable));
        }

        if (!m_oob_frequencies_Hz.empty() && std::isfinite(m_oob_stimulus_power_dBm)) {
            for (std::size_t i = 0; i < m_oob_frequencies_Hz.size(); ++i) {
                const double frequency = m_oob_frequencies_Hz[i];
                if (std::isfinite(frequency) && frequency > 0.0 && frequency >= MIN_FREQ &&
                    frequency <= MAX_FREQ)
                    m_oob_order.push_back(i);
            }
            std::sort(m_oob_order.begin(), m_oob_order.end(),
                      [this](std::size_t left, std::size_t right) {
                          if (m_oob_frequencies_Hz[left] != m_oob_frequencies_Hz[right])
                              return m_oob_frequencies_Hz[left] < m_oob_frequencies_Hz[right];
                          return left < right;
                      });
            m_oob_pending = !m_oob_order.empty();
        }

        const bool snr_ready = m_measure_snr && m_snr_has_level &&
                               std::isfinite(m_snr_bandwidth_Hz) && m_snr_bandwidth_Hz > 0.0;
        const bool has_tone_work = (m_measure_output_power || snr_ready) &&
                                   m_output_tone_power_phase &&
                                   std::isfinite(m_output_tone_power_phase->first);
        const bool has_output_work =
            has_tone_work &&
            std::any_of(m_sweep_frequencies_Hz.begin(), m_sweep_frequencies_Hz.end(),
                        [](double center) { return std::isfinite(center) && center > 0.0; });
        const bool has_iip3_work = m_iip3_level_count && std::any_of(m_sweep_frequencies_Hz.begin(),
                                                                     m_sweep_frequencies_Hz.end(),
                                                                     has_supported_iip3_center);
        const bool has_p1db_work = m_p1db_level_count && std::any_of(m_sweep_frequencies_Hz.begin(),
                                                                     m_sweep_frequencies_Hz.end(),
                                                                     has_supported_p1db_center);
        m_in_progress = has_output_work || has_iip3_work || has_p1db_work || m_oob_pending;
        if (!m_in_progress)
            return;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
    std::size_t runs = 0;
    const auto budget_spent = [&]() {
        return (m_max_runs_per_update && runs >= *m_max_runs_per_update) ||
               std::chrono::steady_clock::now() >= deadline;
    };
    const auto finish_p1db = [this]() {
        if (m_p1db_settings && m_p1db_level_count &&
            m_current_center < m_measurements.p1db_gain_dB.size() &&
            m_current_center < m_measurements.input_p1db_dBm.size()) {
            const auto &levels = m_measurements.p1db_input_levels_dBm;
            const auto &gains = m_measurements.p1db_gain_dB[m_current_center];
            if (const auto p1db = estimateP1dB(levels, gains)) {
                m_measurements.input_p1db_dBm[m_current_center] = p1db->first;
                m_measurements.output_p1db_dBm[m_current_center] = p1db->second;
            }
        }
        m_current_p1db_level = 0;
    };
    const auto finish_center = [this]() {
        if (m_iip3_settings && m_iip3_level_count) {
            const auto lower = estimateIIP3(m_lower_fundamental, m_lower_im3);
            const auto upper = estimateIIP3(m_upper_fundamental, m_upper_im3);
            if (lower && upper)
                m_measurements.iip3_dBm[m_current_center] = std::min(*lower, *upper);
        }
        m_lower_fundamental.clear();
        m_upper_fundamental.clear();
        m_lower_im3.clear();
        m_upper_im3.clear();
        m_current_iip3_level = 0;
        m_current_p1db_level = 0;
        m_center_stage = CenterStage::OutputTone;
        ++m_current_center;
        if (m_current_center == m_sweep_frequencies_Hz.size() && !m_oob_pending)
            m_in_progress = false;
    };

    const bool snr_ready = m_measure_snr && m_snr_has_level && std::isfinite(m_snr_bandwidth_Hz) &&
                           m_snr_bandwidth_Hz > 0.0;
    while (m_in_progress) {
        if (m_current_center < m_sweep_frequencies_Hz.size()) {
            const double center = m_sweep_frequencies_Hz[m_current_center];
            if (m_center_stage == CenterStage::OutputTone) {
                const bool tone_usable = m_output_tone_power_phase &&
                                         std::isfinite(m_output_tone_power_phase->first) &&
                                         std::isfinite(center) && center > 0.0;
                const bool measure_power = tone_usable && m_measure_output_power;
                const bool measure_snr = tone_usable && snr_ready;
                if (measure_power || measure_snr) {
                    if (budget_spent())
                        break;
                    ++runs;
                    Spectrum stimulus;
                    stimulus.generation = ++m_spectrum_generation;
                    const double tone_power = m_output_tone_power_phase->first;
                    const double tone_phase = m_output_tone_power_phase->second;
                    if (measure_snr) {
                        const auto noise_grid =
                            snrNoiseGrid(m_sweep_frequencies_Hz, center, m_snr_bandwidth_Hz);
                        if (!noise_grid.empty()) {
                            stimulus.frequencies = noise_grid;
                            stimulus.tones.push_back({center, tone_power, tone_phase});
                            stimulus.noise_W.assign(noise_grid.size(), k * T);
                            stimulus.noise_added_W.assign(noise_grid.size(), 0.0);
                            stimulus.phase_deg.assign(noise_grid.size(), 0.0);
                            stimulus.computeTotalNoise();
                            stimulus.fs_Hz = 0.0;
                            stimulus.is_complex_baseband = false;
                        } else {
                            stimulus.frequencies = {center};
                            stimulus.tones.push_back({center, tone_power, tone_phase});
                        }
                    } else {
                        stimulus.frequencies = {center};
                        stimulus.tones.push_back({center, tone_power, tone_phase});
                    }
                    const Spectrum *output = m_runner->run(stimulus);
                    if (output) {
                        if (measure_power) {
                            if (const auto power = tonePower(output, center))
                                m_measurements.output_power_dBm[m_current_center] = *power;
                        }
                        if (measure_snr && stimulus.frequencies.size() >= 2) {
                            if (const auto snr =
                                    computeSpectrumSnrAtBandwidthdB(*output, m_snr_bandwidth_Hz))
                                m_measurements.snr_dB[m_current_center] = *snr;
                        }
                    }
                }
                m_center_stage = CenterStage::IIP3;
                continue;
            }

            if (m_center_stage == CenterStage::IIP3) {
                if (!has_supported_iip3_center(center) ||
                    m_current_iip3_level >= m_iip3_level_count.value_or(0)) {
                    m_center_stage = CenterStage::P1dB;
                    continue;
                }
                if (budget_spent())
                    break;
                ++runs;

                const auto &settings = *m_iip3_settings;
                const double low = center - settings.tone_spacing_Hz / 2.0;
                const double high = center + settings.tone_spacing_Hz / 2.0;
                const double input_dBm =
                    settings.input_start_dBm +
                    static_cast<double>(m_current_iip3_level) * settings.input_step_dB;
                Spectrum stimulus;
                stimulus.generation = ++m_spectrum_generation;
                stimulus.frequencies = {center};
                stimulus.tones = {{low, input_dBm, 0.0}, {high, input_dBm, 0.0}};
                const Spectrum *output = m_runner->run(stimulus);
                const double frequency_tolerance = settings.tone_spacing_Hz * 0.25;
                if (const auto power = tonePower(output, low, frequency_tolerance))
                    m_lower_fundamental.emplace_back(input_dBm, *power);
                if (const auto power = tonePower(output, high, frequency_tolerance))
                    m_upper_fundamental.emplace_back(input_dBm, *power);
                if (const auto power = tonePower(output, 2.0 * low - high, frequency_tolerance))
                    m_lower_im3.emplace_back(input_dBm, *power);
                if (const auto power = tonePower(output, 2.0 * high - low, frequency_tolerance))
                    m_upper_im3.emplace_back(input_dBm, *power);
                ++m_current_iip3_level;
                continue;
            }

            if (!has_supported_p1db_center(center) ||
                m_current_p1db_level >= m_p1db_level_count.value_or(0)) {
                finish_p1db();
                finish_center();
                continue;
            }
            if (budget_spent())
                break;
            ++runs;

            const auto &settings = *m_p1db_settings;
            const double input_dBm =
                settings.input_start_dBm +
                static_cast<double>(m_current_p1db_level) * settings.input_step_dB;
            Spectrum stimulus;
            stimulus.generation = ++m_spectrum_generation;
            stimulus.frequencies = {center};
            stimulus.tones = {{center, input_dBm, 0.0}};
            const Spectrum *output = m_runner->run(stimulus);
            double gain_dB = kUnavailable;
            if (output) {
                const auto responses = readSweepResponse({center}, *output);
                if (!responses.empty() && responses[0].tone_dBm && !responses[0].tone_out_of_band) {
                    const double candidate = *responses[0].tone_dBm - input_dBm;
                    if (std::isfinite(candidate) && candidate >= -100.0)
                        gain_dB = candidate;
                }
            }
            if (m_current_center < m_measurements.p1db_gain_dB.size()) {
                auto &curve = m_measurements.p1db_gain_dB[m_current_center];
                if (m_current_p1db_level < curve.size())
                    curve[m_current_p1db_level] = gain_dB;
            }
            ++m_current_p1db_level;
            continue;
        }

        if (m_oob_pending) {
            if (budget_spent())
                break;
            ++runs;
            std::vector<double> frequencies;
            frequencies.reserve(m_oob_order.size());
            for (const std::size_t index : m_oob_order) {
                const double frequency = m_oob_frequencies_Hz[index];
                if (frequencies.empty() || frequencies.back() != frequency)
                    frequencies.push_back(frequency);
            }
            Spectrum stimulus = sweepStimulus(frequencies, m_oob_stimulus_power_dBm);
            stimulus.generation = ++m_spectrum_generation;
            const Spectrum *output = m_runner->run(stimulus);
            if (output) {
                const auto responses = readSweepResponse(frequencies, *output);
                for (const std::size_t index : m_oob_order) {
                    const double frequency = m_oob_frequencies_Hz[index];
                    const auto at =
                        std::lower_bound(frequencies.begin(), frequencies.end(), frequency);
                    if (at == frequencies.end() || *at != frequency)
                        continue;
                    const std::size_t position = static_cast<std::size_t>(at - frequencies.begin());
                    if (position >= responses.size())
                        continue;
                    const SweepPointResponse &point = responses[position];
                    if (!point.tone_dBm || point.tone_out_of_band)
                        continue;
                    const double gain_dB = *point.tone_dBm - m_oob_stimulus_power_dBm;
                    if (std::isfinite(gain_dB) && gain_dB >= -100.0)
                        m_measurements.oob_gain_dB[index] = gain_dB;
                }
            }
            m_oob_pending = false;
            continue;
        }

        m_in_progress = false;
        break;
    }
}
