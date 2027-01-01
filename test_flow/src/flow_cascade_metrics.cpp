#include "flow_cascade_metrics.h"

#include "band_power.h"
#include "component_interface.h"
#include "component_registry.h"
#include "component_type_registry.h"
#include "measurement_chain_runner.h"
#include "network_analyzer_engine.h"
#include "node_graph_engine.h"
#include "receiver_performance_measurement.h"
#include "receiver_requirements.h"
#include "spectrum_analyzer_channel_power.h"
#include "spectrum_analyzer_engine.h"
#include "spectrum_analyzer_harmonics.h"
#include "spectrum_analyzer_im3.h"
#include "spectrum_analyzer_occupied_bandwidth.h"
#include "spectrum_analyzer_trace.h"
#include "view_manager.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

double nan() { return std::numeric_limits<double>::quiet_NaN(); }

void setReason(std::string *reason, std::string text) {
    if (reason)
        *reason = std::move(text);
}

class SettingsReader {
  public:
    explicit SettingsReader(const nlohmann::json &settings)
        : m_settings(settings.is_object() ? settings : nlohmann::json::object()) {}

    // False on error (error() explains). Absent optional settings take `fallback` and
    // clear *present; present settings validate type, finiteness and sign.
    bool number(const char *key, double &out, bool required, bool positive, double fallback = 0.0,
                bool *present = nullptr) {
        if (present)
            *present = false;
        if (!m_settings.contains(key) || m_settings.at(key).is_null()) {
            if (required) {
                m_error = std::string("settings.") + key + " is required";
                return false;
            }
            out = fallback;
            return true;
        }
        if (!m_settings.at(key).is_number()) {
            m_error = std::string("settings.") + key + " must be a number";
            return false;
        }
        const double value = m_settings.at(key).get<double>();
        if (!std::isfinite(value)) {
            m_error = std::string("settings.") + key + " must be finite";
            return false;
        }
        if (positive && !(value > 0.0)) {
            m_error = std::string("settings.") + key + " must be positive";
            return false;
        }
        out = value;
        if (present)
            *present = true;
        return true;
    }

    bool string(const char *key, std::string &out, bool required, const char *fallback) {
        if (!m_settings.contains(key) || m_settings.at(key).is_null()) {
            if (required) {
                m_error = std::string("settings.") + key + " is required";
                return false;
            }
            out = fallback ? fallback : "";
            return true;
        }
        if (!m_settings.at(key).is_string()) {
            m_error = std::string("settings.") + key + " must be a string";
            return false;
        }
        out = m_settings.at(key).get<std::string>();
        return true;
    }

    const std::string &error() const { return m_error; }

  private:
    nlohmann::json m_settings;
    std::string m_error;
};

std::string rejectUnknownSettings(const nlohmann::json &settings,
                                  std::initializer_list<const char *> allowed) {
    if (!settings.is_object() && !settings.is_null())
        return "'settings' must be an object";
    if (settings.is_null())
        return {};
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        bool found = false;
        for (const char *key : allowed) {
            if (it.key() == key) {
                found = true;
                break;
            }
        }
        if (!found)
            return "unknown setting '" + it.key() + "'";
    }
    return {};
}

std::string validateFrequencyAndStimulus(const Measurement &measurement,
                                         std::initializer_list<const char *> allowed) {
    std::string error = rejectUnknownSettings(measurement.settings, allowed);
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double value = 0.0;
    if (!reader.number("frequency_Hz", value, true, true))
        return reader.error();
    if (!reader.number("stimulus_power_dBm", value, false, false, -30.0))
        return reader.error();
    return {};
}

std::string validateGainOrGroupDelay(const Measurement &measurement) {
    return validateFrequencyAndStimulus(measurement, {"frequency_Hz", "stimulus_power_dBm"});
}

std::string validateNoiseFigure(const Measurement &measurement) {
    std::string error =
        rejectUnknownSettings(measurement.settings, {"frequency_Hz", "stimulus_power_dBm",
                                                     "noise_figure_mode", "source_enr_dB"});
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double value = 0.0;
    if (!reader.number("frequency_Hz", value, true, true))
        return reader.error();
    if (!reader.number("stimulus_power_dBm", value, false, false, -30.0))
        return reader.error();
    std::string mode;
    if (!reader.string("noise_figure_mode", mode, false, "kt"))
        return reader.error();
    if (mode != "kt" && mode != "yfactor")
        return "settings.noise_figure_mode must be 'kt' or 'yfactor'";
    if (!reader.number("source_enr_dB", value, false, true, 15.0))
        return reader.error();
    return {};
}

std::string validateOutputPower(const Measurement &measurement) {
    std::string error = rejectUnknownSettings(
        measurement.settings, {"frequency_Hz", "input_level_dBm", "reference_tone_Hz"});
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double value = 0.0;
    if (!reader.number("frequency_Hz", value, true, true))
        return reader.error();
    if (!reader.number("input_level_dBm", value, false, false))
        return reader.error();
    if (!reader.number("reference_tone_Hz", value, false, true))
        return reader.error();
    return {};
}

std::string validateIip3(const Measurement &measurement) {
    std::string error = rejectUnknownSettings(
        measurement.settings,
        {"frequency_Hz", "tone_spacing_Hz", "input_start_dBm", "input_stop_dBm", "input_step_dB"});
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double frequency = 0.0;
    double spacing = 0.0;
    double start = 0.0;
    double stop = 0.0;
    double step = 0.0;
    if (!reader.number("frequency_Hz", frequency, true, true))
        return reader.error();
    if (!reader.number("tone_spacing_Hz", spacing, true, true))
        return reader.error();
    if (!reader.number("input_start_dBm", start, true, false))
        return reader.error();
    if (!reader.number("input_stop_dBm", stop, true, false))
        return reader.error();
    if (!reader.number("input_step_dB", step, true, false))
        return reader.error();
    const ReceiverIIP3TestSettings settings{spacing, start, stop, step};
    if (!receiverIIP3LevelCount(settings))
        return "settings input sweep must have 3-101 finite, advancing levels";
    return {};
}

std::string validateP1db(const Measurement &measurement) {
    std::string error =
        rejectUnknownSettings(measurement.settings, {"frequency_Hz", "input_start_dBm",
                                                     "input_stop_dBm", "input_step_dB"});
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double frequency = 0.0;
    double start = 0.0;
    double stop = 0.0;
    double step = 0.0;
    if (!reader.number("frequency_Hz", frequency, true, true))
        return reader.error();
    if (!reader.number("input_start_dBm", start, true, false))
        return reader.error();
    if (!reader.number("input_stop_dBm", stop, true, false))
        return reader.error();
    if (!reader.number("input_step_dB", step, true, false))
        return reader.error();
    const ReceiverP1dBTestSettings settings{start, stop, step};
    if (!receiverP1dBLevelCount(settings))
        return "settings input sweep must have 3-101 finite, advancing levels";
    return {};
}

std::string validateChannel(const Measurement &measurement) {
    std::string error = rejectUnknownSettings(
        measurement.settings,
        {"centre_Hz", "main_bandwidth_Hz", "adjacent_bandwidth_Hz", "channel_spacing_Hz"});
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double centre = 0.0;
    double main_bandwidth = 0.0;
    double adjacent_bandwidth = 0.0;
    double spacing = 0.0;
    if (!reader.number("centre_Hz", centre, false, true))
        return reader.error();
    if (!reader.number("main_bandwidth_Hz", main_bandwidth, true, true))
        return reader.error();
    if (!reader.number("adjacent_bandwidth_Hz", adjacent_bandwidth, true, true))
        return reader.error();
    if (!reader.number("channel_spacing_Hz", spacing, true, true))
        return reader.error();
    if (spacing < 0.5 * (main_bandwidth + adjacent_bandwidth))
        return "settings.channel_spacing_Hz must be at least half the main plus adjacent bandwidth";
    return {};
}

std::string validateOccupiedBandwidth(const Measurement &measurement) {
    std::string error = rejectUnknownSettings(measurement.settings, {"occupied_fraction"});
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double fraction = 0.99;
    if (!reader.number("occupied_fraction", fraction, false, true, 0.99))
        return reader.error();
    if (!(fraction <= 1.0))
        return "settings.occupied_fraction must be in (0, 1]";
    return {};
}

std::string validateHarmonic(const Measurement &measurement) {
    std::string error = rejectUnknownSettings(measurement.settings, {"fundamental_Hz", "rbw_Hz"});
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double fundamental = 0.0;
    double rbw = 0.0;
    bool has_fundamental = false;
    if (!reader.number("fundamental_Hz", fundamental, false, false, 0.0, &has_fundamental))
        return reader.error();
    if (has_fundamental && fundamental == 0.0)
        return "settings.fundamental_Hz must not be zero";
    if (!reader.number("rbw_Hz", rbw, false, true))
        return reader.error();
    return {};
}

std::string validateIm3(const Measurement &measurement) {
    std::string error =
        rejectUnknownSettings(measurement.settings, {"tone1_Hz", "tone2_Hz", "rbw_Hz"});
    if (!error.empty())
        return error;
    SettingsReader reader(measurement.settings);
    double tone1 = 0.0;
    double tone2 = 0.0;
    double rbw = 0.0;
    bool has_tone1 = false;
    bool has_tone2 = false;
    if (!reader.number("tone1_Hz", tone1, false, false, 0.0, &has_tone1))
        return reader.error();
    if (!reader.number("tone2_Hz", tone2, false, false, 0.0, &has_tone2))
        return reader.error();
    if (has_tone1 != has_tone2)
        return "settings.tone1_Hz and settings.tone2_Hz must be given together";
    if (has_tone1 && (tone1 == 0.0 || tone2 == 0.0))
        return "settings.tone1_Hz and settings.tone2_Hz must not be zero";
    if (has_tone1 && tone1 == tone2)
        return "settings.tone1_Hz and settings.tone2_Hz must differ";
    if (!reader.number("rbw_Hz", rbw, false, true))
        return reader.error();
    return {};
}

IComponentEngine *componentById(std::span<IComponentEngine *const> components, int id) {
    for (IComponentEngine *component : components) {
        if (component && component->id() == id)
            return component;
    }
    return nullptr;
}

struct ChainEndpoints {
    const IComponentEngine *source = nullptr;
    const IComponentEngine *destination = nullptr;
    int source_pin = -1;
    int destination_pin = -1;
};

bool resolveChainEndpoints(const MetricContext &ctx, ChainEndpoints &out, std::string *reason) {
    const Measurement &measurement = ctx.measurement;
    const IComponentEngine *source = componentById(ctx.components, measurement.source_component);
    const IComponentEngine *destination = componentById(ctx.components, measurement.component);
    if (!source) {
        setReason(reason, "Source component " + std::to_string(measurement.source_component) +
                              " is not available.");
        return false;
    }
    if (!destination) {
        setReason(reason, "Measured component " + std::to_string(measurement.component) +
                              " is not available.");
        return false;
    }
    const auto source_outputs = source->node().outputs.size();
    if (measurement.source_port < 0 ||
        static_cast<size_t>(measurement.source_port) >= source_outputs) {
        setReason(reason, "Source component " + std::to_string(measurement.source_component) +
                              " has no output port " + std::to_string(measurement.source_port) +
                              ".");
        return false;
    }
    const auto destination_outputs = destination->node().outputs.size();
    if (measurement.port < 0 || static_cast<size_t>(measurement.port) >= destination_outputs) {
        setReason(reason, "Measured component " + std::to_string(measurement.component) +
                              " has no output port " + std::to_string(measurement.port) + ".");
        return false;
    }
    out.source = source;
    out.destination = destination;
    out.source_pin = source->outputPinId(measurement.source_port);
    out.destination_pin = destination->outputPinId(measurement.port);
    if (out.source_pin < 0) {
        setReason(reason, "Source component " + std::to_string(measurement.source_component) +
                              " output port " + std::to_string(measurement.source_port) +
                              " has no graph pin.");
        return false;
    }
    if (out.destination_pin < 0) {
        setReason(reason, "Measured component " + std::to_string(measurement.component) +
                              " output port " + std::to_string(measurement.port) +
                              " has no graph pin.");
        return false;
    }
    return true;
}

// A scratch graph/registry pass for chain measurements inside a flow. Clones are created
// through the same ComponentTypeRegistry factory the app uses, so IsolatedChainRunner
// never touches the live circuit.
class FlowChainScratch final : public IMeasurementChainScratch {
  public:
    IComponentEngine *createClone(std::string_view type, int id) override {
        const ComponentTypeDescriptor *descriptor = ComponentTypeRegistry::instance().find(type);
        if (!descriptor || !descriptor->create)
            return nullptr;
        return descriptor->create(m_registry, m_graph, id);
    }

  private:
    NodeGraphEngine m_graph;
    ViewManager m_view;
    ComponentRegistry m_registry{m_graph, m_view};
};

class FlowChainHost final : public IMeasurementChainHost {
  public:
    explicit FlowChainHost(std::span<IComponentEngine *const> components)
        : m_components(components) {}

    IComponentEngine *componentForNode(int graph_node_id) const override {
        for (IComponentEngine *component : m_components) {
            if (component && component->graphNodeId() == graph_node_id)
                return component;
        }
        return nullptr;
    }

    std::unique_ptr<IMeasurementChainScratch> beginScratchPass() const override {
        return std::make_unique<FlowChainScratch>();
    }

  private:
    std::span<IComponentEngine *const> m_components;
};

struct AnalyzerResult {
    double gain_dB = nan();
    double noise_figure_dB = nan();
    double group_delay_s = nan();
};

AnalyzerResult runAnalyzer(const MetricContext &ctx, bool want_group_delay,
                           NetworkAnalyzerEngine::NoiseFigureMode mode, double source_enr_dB,
                           double stimulus_power_dBm, std::string *reason) {
    AnalyzerResult out;
    ChainEndpoints endpoints;
    if (!resolveChainEndpoints(ctx, endpoints, reason))
        return out;

    SettingsReader reader(ctx.measurement.settings);
    double frequency = 0.0;
    if (!reader.number("frequency_Hz", frequency, true, true)) {
        setReason(reason, reader.error());
        return out;
    }

    double start = frequency;
    double stop = frequency;
    int points = 2;
    int index = 0;
    if (want_group_delay) {
        const double delta = frequency * 1e-3;
        if (!(delta > 0.0) || !std::isfinite(delta)) {
            setReason(reason, "settings.frequency_Hz is too small for a group-delay sweep.");
            return out;
        }
        start = frequency - delta;
        stop = frequency + delta;
        points = 3;
        index = 1;
        if (!(start > 0.0) || !(stop > start)) {
            setReason(reason, "settings.frequency_Hz is too small for a group-delay sweep.");
            return out;
        }
    } else {
        const double delta = frequency * 1e-6;
        if (!(delta > 0.0) || !std::isfinite(delta)) {
            setReason(reason, "settings.frequency_Hz is too small for a sweep point.");
            return out;
        }
        stop = frequency + delta;
        if (!(stop > frequency) || !std::isfinite(stop))
            stop = std::nextafter(frequency, std::numeric_limits<double>::infinity());
        if (!(stop > frequency)) {
            setReason(reason, "settings.frequency_Hz is too large for a sweep point.");
            return out;
        }
    }

    FlowChainHost host(ctx.components);
    NetworkAnalyzerEngine engine(ctx.graph, host);
    engine.setStartFrequency(start);
    engine.setStopFrequency(stop);
    engine.setPoints(points);
    engine.setStimulusPower(stimulus_power_dBm);
    engine.setPointA(endpoints.source_pin);
    engine.setPointB(endpoints.destination_pin);
    engine.setNoiseFigureMode(mode);
    engine.setSourceEnrDb(source_enr_dB);
    engine.update();

    if (!engine.sweepIssue().empty()) {
        setReason(reason, engine.sweepIssue());
        return out;
    }
    const auto &frequencies = engine.sweepFrequencies();
    if (static_cast<size_t>(index) >= frequencies.size()) {
        setReason(reason, "The network analyzer produced no sweep point.");
        return out;
    }
    if (engine.gainDb().size() > static_cast<size_t>(index))
        out.gain_dB = engine.gainDb()[static_cast<size_t>(index)];
    if (engine.noiseFigureDb().size() > static_cast<size_t>(index))
        out.noise_figure_dB = engine.noiseFigureDb()[static_cast<size_t>(index)];
    if (engine.groupDelayS().size() > static_cast<size_t>(index))
        out.group_delay_s = engine.groupDelayS()[static_cast<size_t>(index)];
    return out;
}

double gainMetric(const MetricContext &ctx) {
    SettingsReader reader(ctx.measurement.settings);
    double stimulus = -30.0;
    if (!reader.number("stimulus_power_dBm", stimulus, false, false, -30.0)) {
        setReason(ctx.unavailable_reason, reader.error());
        return nan();
    }
    const AnalyzerResult result =
        runAnalyzer(ctx, false, NetworkAnalyzerEngine::NoiseFigureMode::kT, 15.0, stimulus,
                    ctx.unavailable_reason);
    if (!std::isfinite(result.gain_dB)) {
        if (ctx.unavailable_reason && ctx.unavailable_reason->empty())
            *ctx.unavailable_reason = "Gain is not measurable at the requested frequency.";
        return nan();
    }
    return result.gain_dB;
}

double noiseFigureMetric(const MetricContext &ctx) {
    SettingsReader reader(ctx.measurement.settings);
    double stimulus = -30.0;
    std::string mode;
    double source_enr = 15.0;
    if (!reader.number("stimulus_power_dBm", stimulus, false, false, -30.0) ||
        !reader.string("noise_figure_mode", mode, false, "kt") ||
        !reader.number("source_enr_dB", source_enr, false, true, 15.0)) {
        setReason(ctx.unavailable_reason, reader.error());
        return nan();
    }
    const NetworkAnalyzerEngine::NoiseFigureMode figure_mode =
        mode == "yfactor" ? NetworkAnalyzerEngine::NoiseFigureMode::YFactor
                          : NetworkAnalyzerEngine::NoiseFigureMode::kT;
    const AnalyzerResult result =
        runAnalyzer(ctx, false, figure_mode, source_enr, stimulus, ctx.unavailable_reason);
    if (!std::isfinite(result.noise_figure_dB)) {
        if (ctx.unavailable_reason && ctx.unavailable_reason->empty())
            *ctx.unavailable_reason = "Noise figure is not measurable at the requested frequency.";
        return nan();
    }
    return result.noise_figure_dB;
}

double groupDelayMetric(const MetricContext &ctx) {
    SettingsReader reader(ctx.measurement.settings);
    double stimulus = -30.0;
    if (!reader.number("stimulus_power_dBm", stimulus, false, false, -30.0)) {
        setReason(ctx.unavailable_reason, reader.error());
        return nan();
    }
    const AnalyzerResult result = runAnalyzer(ctx, true, NetworkAnalyzerEngine::NoiseFigureMode::kT,
                                              15.0, stimulus, ctx.unavailable_reason);
    if (!std::isfinite(result.group_delay_s)) {
        if (ctx.unavailable_reason && ctx.unavailable_reason->empty())
            *ctx.unavailable_reason = "Group delay is not measurable at the requested frequency.";
        return nan();
    }
    return result.group_delay_s;
}

enum class ReceiverMetricKind { OutputPower, Iip3, InputP1dB, OutputP1dB };

double receiverMetric(const MetricContext &ctx, ReceiverMetricKind kind) {
    ChainEndpoints endpoints;
    if (!resolveChainEndpoints(ctx, endpoints, ctx.unavailable_reason))
        return nan();
    SettingsReader reader(ctx.measurement.settings);
    double frequency = 0.0;
    if (!reader.number("frequency_Hz", frequency, true, true)) {
        setReason(ctx.unavailable_reason, reader.error());
        return nan();
    }

    ReceiverMeasurementRequest request;
    if (kind == ReceiverMetricKind::OutputPower) {
        request.output_power = true;
        double input_level = 0.0;
        double reference_tone = 0.0;
        bool has_input_level = false;
        bool has_reference_tone = false;
        if (!reader.number("input_level_dBm", input_level, false, false, 0.0, &has_input_level) ||
            !reader.number("reference_tone_Hz", reference_tone, false, true, 0.0,
                           &has_reference_tone)) {
            setReason(ctx.unavailable_reason, reader.error());
            return nan();
        }
        if (has_input_level)
            request.input_level_dBm = input_level;
        if (has_reference_tone)
            request.reference_tone_Hz = reference_tone;
    } else if (kind == ReceiverMetricKind::Iip3) {
        double spacing = 0.0;
        double start = 0.0;
        double stop = 0.0;
        double step = 0.0;
        if (!reader.number("tone_spacing_Hz", spacing, true, true) ||
            !reader.number("input_start_dBm", start, true, false) ||
            !reader.number("input_stop_dBm", stop, true, false) ||
            !reader.number("input_step_dB", step, true, false)) {
            setReason(ctx.unavailable_reason, reader.error());
            return nan();
        }
        request.iip3 = true;
        request.iip3_settings = ReceiverIIP3TestSettings{spacing, start, stop, step};
    } else {
        double start = 0.0;
        double stop = 0.0;
        double step = 0.0;
        if (!reader.number("input_start_dBm", start, true, false) ||
            !reader.number("input_stop_dBm", stop, true, false) ||
            !reader.number("input_step_dB", step, true, false)) {
            setReason(ctx.unavailable_reason, reader.error());
            return nan();
        }
        request.p1db = true;
        request.p1db_settings = ReceiverP1dBTestSettings{start, stop, step};
    }

    FlowChainHost host(ctx.components);
    ReceiverPerformanceMeasurementEngine engine(ctx.graph, host);
    const std::vector<double> grid{frequency};
    engine.update(request, endpoints.source_pin, endpoints.destination_pin, grid);
    constexpr int kMaxCompletionUpdates = 100000;
    for (int update = 0; engine.isInProgress() && update < kMaxCompletionUpdates; ++update)
        engine.update(request, endpoints.source_pin, endpoints.destination_pin, grid);
    if (engine.isInProgress()) {
        setReason(ctx.unavailable_reason, "The receiver measurement did not complete.");
        return nan();
    }
    const ReceiverPerformanceMeasurements &measured = engine.measurements();
    if (!measured.unavailable_reason.empty()) {
        setReason(ctx.unavailable_reason, measured.unavailable_reason);
        return nan();
    }
    const std::vector<double> *series = nullptr;
    switch (kind) {
    case ReceiverMetricKind::OutputPower:
        series = &measured.output_power_dBm;
        break;
    case ReceiverMetricKind::Iip3:
        series = &measured.iip3_dBm;
        break;
    case ReceiverMetricKind::InputP1dB:
        series = &measured.input_p1db_dBm;
        break;
    case ReceiverMetricKind::OutputP1dB:
        series = &measured.output_p1db_dBm;
        break;
    }
    if (!series || series->empty() || !std::isfinite(series->front())) {
        if (ctx.unavailable_reason && ctx.unavailable_reason->empty())
            *ctx.unavailable_reason = "The receiver measurement is not available at the "
                                      "requested frequency.";
        return nan();
    }
    return series->front();
}

bool measurementSpan(const Measurement &measurement, const Spectrum &spectrum, double &start,
                     double &stop, std::string *reason) {
    if (measurement.has_band) {
        if (!std::isfinite(measurement.band_start_Hz) || !std::isfinite(measurement.band_stop_Hz) ||
            !(measurement.band_start_Hz < measurement.band_stop_Hz)) {
            setReason(reason, "The measurement band must have a finite start below its stop.");
            return false;
        }
        start = measurement.band_start_Hz;
        stop = measurement.band_stop_Hz;
        return true;
    }
    if (!rf_power::validFrequencyGrid(spectrum.frequencies)) {
        setReason(reason, "The measured spectrum has no usable frequency grid.");
        return false;
    }
    start = spectrum.frequencies.front();
    stop = spectrum.frequencies.back();
    return true;
}

const char *channelStatusText(ChannelPowerModel::Status status) {
    switch (status) {
    case ChannelPowerModel::Status::Measured:
        return "";
    case ChannelPowerModel::Status::NeedSpectrum:
        return "No usable spectrum for channel power.";
    case ChannelPowerModel::Status::NoCentre:
        return "No tone in the span to centre the channel on.";
    case ChannelPowerModel::Status::InvalidBands:
        return "Channel bandwidths and spacing are invalid.";
    case ChannelPowerModel::Status::OutOfSpan:
        return "The channel bands lie outside the measured span.";
    case ChannelPowerModel::Status::NoPower:
        return "The main channel carries no power.";
    }
    return "Channel power is not measurable.";
}

const char *occupiedBandwidthStatusText(OccupiedBandwidthModel::Status status) {
    switch (status) {
    case OccupiedBandwidthModel::Status::Measured:
        return "";
    case OccupiedBandwidthModel::Status::NeedSpectrum:
        return "No usable spectrum for occupied bandwidth.";
    case OccupiedBandwidthModel::Status::InvalidFraction:
        return "The occupied-bandwidth fraction must be in (0, 1].";
    case OccupiedBandwidthModel::Status::InvalidSpan:
        return "The occupied-bandwidth span needs a finite start below its stop.";
    case OccupiedBandwidthModel::Status::NoPower:
        return "The measured span holds no power.";
    }
    return "Occupied bandwidth is not measurable.";
}

const char *harmonicStatusText(HarmonicModel::Status status) {
    switch (status) {
    case HarmonicModel::Status::Measured:
        return "";
    case HarmonicModel::Status::NoFundamental:
        return "The measured spectrum has no clear fundamental tone.";
    case HarmonicModel::Status::FundamentalOutOfSpan:
        return "The fundamental frequency lies outside the measured span.";
    case HarmonicModel::Status::OutOfSpan:
        return "The harmonic frequency lies outside the measured span.";
    case HarmonicModel::Status::Unresolved:
        return "The harmonic is not resolved by the span's resolution.";
    case HarmonicModel::Status::NotFound:
        return "No harmonic peak stands clear of the noise floor.";
    }
    return "Harmonic is not measurable.";
}

const char *im3StatusText(Im3Model::Status status) {
    switch (status) {
    case Im3Model::Status::Measured:
        return "";
    case Im3Model::Status::NeedTwoTones:
        return "The measured spectrum has fewer than two clear tones.";
    case Im3Model::Status::TonesOutOfSpan:
        return "A fundamental tone lies outside the measured span.";
    case Im3Model::Status::OutOfSpan:
        return "The IM3 product lies outside the measured span.";
    case Im3Model::Status::Unresolved:
        return "The IM3 product is not resolved by the span's resolution.";
    case Im3Model::Status::NotFound:
        return "No IM3 product stands clear of the noise floor.";
    }
    return "IM3 is not measurable.";
}

enum class ChannelMetricKind { ChannelPower, Aclr };

double channelMetric(const MetricContext &ctx, ChannelMetricKind kind) {
    const Measurement &measurement = ctx.measurement;
    double span_start = 0.0;
    double span_stop = 0.0;
    if (!measurementSpan(measurement, ctx.spectrum, span_start, span_stop, ctx.unavailable_reason))
        return nan();

    SettingsReader reader(measurement.settings);
    double centre = 0.0;
    double main_bandwidth = 0.0;
    double adjacent_bandwidth = 0.0;
    double spacing = 0.0;
    bool has_centre = false;
    if (!reader.number("centre_Hz", centre, false, true, 0.0, &has_centre) ||
        !reader.number("main_bandwidth_Hz", main_bandwidth, true, true) ||
        !reader.number("adjacent_bandwidth_Hz", adjacent_bandwidth, true, true) ||
        !reader.number("channel_spacing_Hz", spacing, true, true)) {
        setReason(ctx.unavailable_reason, reader.error());
        return nan();
    }

    ChannelPowerModel model;
    model.setAutoCentre(!has_centre);
    if (has_centre)
        model.setCentre_Hz(centre);
    model.setMainBandwidth_Hz(main_bandwidth);
    model.setAdjacentBandwidth_Hz(adjacent_bandwidth);
    model.setChannelSpacing_Hz(spacing);
    model.measure({&ctx.spectrum}, span_start, span_stop);
    const ChannelPowerModel::Result &result = model.result();
    if (result.status != ChannelPowerModel::Status::Measured) {
        setReason(ctx.unavailable_reason, channelStatusText(result.status));
        return nan();
    }
    if (kind == ChannelMetricKind::ChannelPower) {
        if (!std::isfinite(result.main.power_dBm)) {
            setReason(ctx.unavailable_reason, "The main channel carries no power.");
            return nan();
        }
        return result.main.power_dBm;
    }
    if (!result.aclr_valid) {
        setReason(ctx.unavailable_reason, "The adjacent channels could not be measured.");
        return nan();
    }
    return result.aclr_worst_dBc;
}

double occupiedBandwidthMetric(const MetricContext &ctx) {
    double span_start = 0.0;
    double span_stop = 0.0;
    if (!measurementSpan(ctx.measurement, ctx.spectrum, span_start, span_stop,
                         ctx.unavailable_reason))
        return nan();
    SettingsReader reader(ctx.measurement.settings);
    double fraction = 0.99;
    if (!reader.number("occupied_fraction", fraction, false, true, 0.99)) {
        setReason(ctx.unavailable_reason, reader.error());
        return nan();
    }
    OccupiedBandwidthModel model;
    model.setFraction(fraction);
    model.measure({&ctx.spectrum}, span_start, span_stop);
    const OccupiedBandwidthModel::Result &result = model.result();
    if (result.status != OccupiedBandwidthModel::Status::Measured) {
        setReason(ctx.unavailable_reason, occupiedBandwidthStatusText(result.status));
        return nan();
    }
    return result.occupied_bandwidth_Hz;
}

bool buildReadoutTrace(const Spectrum &spectrum, std::vector<double> &axis,
                       std::vector<double> &trace, std::string *reason) {
    if (!rf_power::validFrequencyGrid(spectrum.frequencies)) {
        setReason(reason, "The measured spectrum has no usable frequency grid.");
        return false;
    }
    SpectrumAnalyzerEngine analyzer;
    analyzer.setResBw(0.0);
    analyzer.setVideoBw(0.0);
    analyzer.setTraceMode(TraceMode::ClearWrite);
    analyzer.setSpectrumSides(SpectrumSides::DoubleSided);
    axis = analyzer.combinedReadoutAxis({&spectrum});
    trace = analyzer.renderCombinedReadoutSpectrum({&spectrum});
    if (axis.size() < 2 || trace.size() != axis.size()) {
        setReason(reason, "The measured spectrum has no usable readout trace.");
        return false;
    }
    return true;
}

double harmonicMetric(const MetricContext &ctx, int order) {
    const Measurement &measurement = ctx.measurement;
    double span_start = 0.0;
    double span_stop = 0.0;
    if (!measurementSpan(measurement, ctx.spectrum, span_start, span_stop, ctx.unavailable_reason))
        return nan();
    std::vector<double> axis;
    std::vector<double> trace;
    if (!buildReadoutTrace(ctx.spectrum, axis, trace, ctx.unavailable_reason))
        return nan();

    SettingsReader reader(measurement.settings);
    double fundamental = 0.0;
    double rbw = 0.0;
    bool has_fundamental = false;
    bool has_rbw = false;
    if (!reader.number("fundamental_Hz", fundamental, false, false, 0.0, &has_fundamental) ||
        !reader.number("rbw_Hz", rbw, false, true, 0.0, &has_rbw)) {
        setReason(ctx.unavailable_reason, reader.error());
        return nan();
    }
    const double width = spectrum_trace::binWidth(axis);
    const double rbw_hz = has_rbw ? rbw : width;
    if (!std::isfinite(rbw_hz) || !(rbw_hz > 0.0)) {
        setReason(ctx.unavailable_reason, "The spectrum bin width is not usable.");
        return nan();
    }

    HarmonicModel model;
    model.measure(axis, trace, span_start, span_stop, rbw_hz,
                  has_fundamental ? std::optional<double>(fundamental) : std::nullopt);
    const HarmonicModel::Result &result = model.result();
    if (result.fundamental_status != HarmonicModel::Status::Measured) {
        setReason(ctx.unavailable_reason, harmonicStatusText(result.fundamental_status));
        return nan();
    }
    const HarmonicModel::Entry &entry = result.harmonics[static_cast<size_t>(order - 2)];
    if (entry.status != HarmonicModel::Status::Measured) {
        setReason(ctx.unavailable_reason, harmonicStatusText(entry.status));
        return nan();
    }
    return entry.relative_dBc;
}

double im3Metric(const MetricContext &ctx) {
    const Measurement &measurement = ctx.measurement;
    double span_start = 0.0;
    double span_stop = 0.0;
    if (!measurementSpan(measurement, ctx.spectrum, span_start, span_stop, ctx.unavailable_reason))
        return nan();
    std::vector<double> axis;
    std::vector<double> trace;
    if (!buildReadoutTrace(ctx.spectrum, axis, trace, ctx.unavailable_reason))
        return nan();

    SettingsReader reader(measurement.settings);
    double tone1 = 0.0;
    double tone2 = 0.0;
    double rbw = 0.0;
    bool has_tone1 = false;
    bool has_tone2 = false;
    bool has_rbw = false;
    if (!reader.number("tone1_Hz", tone1, false, false, 0.0, &has_tone1) ||
        !reader.number("tone2_Hz", tone2, false, false, 0.0, &has_tone2) ||
        !reader.number("rbw_Hz", rbw, false, true, 0.0, &has_rbw)) {
        setReason(ctx.unavailable_reason, reader.error());
        return nan();
    }
    const double width = spectrum_trace::binWidth(axis);
    const double rbw_hz = has_rbw ? rbw : width;
    if (!std::isfinite(rbw_hz) || !(rbw_hz > 0.0)) {
        setReason(ctx.unavailable_reason, "The spectrum bin width is not usable.");
        return nan();
    }
    std::optional<std::pair<double, double>> tones;
    if (has_tone1 && has_tone2)
        tones = std::pair<double, double>{tone1, tone2};

    Im3Model model;
    model.measure(axis, trace, span_start, span_stop, rbw_hz, tones);
    const Im3Model::Result &result = model.result();
    if (result.tone_status != Im3Model::Status::Measured) {
        setReason(ctx.unavailable_reason, im3StatusText(result.tone_status));
        return nan();
    }
    double worst = nan();
    bool any = false;
    for (const Im3Model::Product &product : result.products) {
        if (product.status != Im3Model::Status::Measured || !std::isfinite(product.relative_dBc))
            continue;
        worst = any ? std::max(worst, product.relative_dBc) : product.relative_dBc;
        any = true;
    }
    if (!any) {
        setReason(ctx.unavailable_reason, "No IM3 product was measured.");
        return nan();
    }
    return worst;
}

MetricDefinition contextual(const char *unit, std::function<double(const MetricContext &)> compute,
                            bool uses_source, bool accepts_band,
                            std::function<std::string(const Measurement &)> validate) {
    MetricDefinition definition;
    definition.unit = unit;
    definition.compute_context = std::move(compute);
    definition.validate = std::move(validate);
    definition.uses_source = uses_source;
    definition.accepts_context_band = accepts_band;
    return definition;
}

} // namespace

namespace flow_cascade {

void registerMetrics(std::unordered_map<std::string, MetricDefinition> &defs) {
    auto registerMetric = [&defs](const char *name, const char *unit,
                                  std::function<double(const MetricContext &)> compute,
                                  bool uses_source, bool accepts_band,
                                  std::function<std::string(const Measurement &)> validate) {
        defs.emplace(name, contextual(unit, std::move(compute), uses_source, accepts_band,
                                      std::move(validate)));
    };

    registerMetric(
        "gain_dB", "dB", [](const MetricContext &ctx) { return gainMetric(ctx); }, true, false,
        validateGainOrGroupDelay);
    registerMetric(
        "noise_figure_dB", "dB", [](const MetricContext &ctx) { return noiseFigureMetric(ctx); },
        true, false, validateNoiseFigure);
    registerMetric(
        "group_delay_s", "s", [](const MetricContext &ctx) { return groupDelayMetric(ctx); }, true,
        false, validateGainOrGroupDelay);
    registerMetric(
        "output_power_dBm", "dBm",
        [](const MetricContext &ctx) {
            return receiverMetric(ctx, ReceiverMetricKind::OutputPower);
        },
        true, false, validateOutputPower);
    registerMetric(
        "iip3_dBm", "dBm",
        [](const MetricContext &ctx) { return receiverMetric(ctx, ReceiverMetricKind::Iip3); },
        true, false, validateIip3);
    registerMetric(
        "input_p1db_dBm", "dBm",
        [](const MetricContext &ctx) { return receiverMetric(ctx, ReceiverMetricKind::InputP1dB); },
        true, false, validateP1db);
    registerMetric(
        "output_p1db_dBm", "dBm",
        [](const MetricContext &ctx) {
            return receiverMetric(ctx, ReceiverMetricKind::OutputP1dB);
        },
        true, false, validateP1db);
    registerMetric(
        "channel_power_dBm", "dBm",
        [](const MetricContext &ctx) {
            return channelMetric(ctx, ChannelMetricKind::ChannelPower);
        },
        false, true, validateChannel);
    registerMetric(
        "aclr_dBc", "dBc",
        [](const MetricContext &ctx) { return channelMetric(ctx, ChannelMetricKind::Aclr); }, false,
        true, validateChannel);
    registerMetric(
        "occupied_bandwidth_Hz", "Hz",
        [](const MetricContext &ctx) { return occupiedBandwidthMetric(ctx); }, false, true,
        validateOccupiedBandwidth);
    registerMetric(
        "harmonic_2_dBc", "dBc", [](const MetricContext &ctx) { return harmonicMetric(ctx, 2); },
        false, true, validateHarmonic);
    registerMetric(
        "harmonic_3_dBc", "dBc", [](const MetricContext &ctx) { return harmonicMetric(ctx, 3); },
        false, true, validateHarmonic);
    registerMetric(
        "im3_dBc", "dBc", [](const MetricContext &ctx) { return im3Metric(ctx); }, false, true,
        validateIm3);
}

} // namespace flow_cascade
