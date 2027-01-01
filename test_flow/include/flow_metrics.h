#pragma once

#include "flow_types.h"
#include "spectrum.h"
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

class IComponentEngine;
class NodeGraphEngine;

struct MetricSample {
    std::string name;   // metric name, e.g. "power_dBm"
    int component = -1; // IComponentEngine::id() the reading came from
    int port = 0;       // output port index
    double value = 0.0; // meaningless unless `valid`
    std::string unit;
    bool valid = false;
    std::optional<double> snr_bandwidth_Hz;
    std::string snr_basis;
    std::string unavailable_reason;
};

// One row's circuit-aware measurement inputs: the selected port's spectrum plus the
// live circuit and the measurement's source/settings. Contextual metrics run the
// existing analyzer, receiver, channel-power, OBW, harmonic and IM3 engines through
// this context instead of reimplementing their math on a single spectrum.
struct MetricContext {
    const Spectrum &spectrum;
    const Measurement &measurement;
    const NodeGraphEngine &graph;
    std::span<IComponentEngine *const> components;
    std::string *unavailable_reason = nullptr;
};

struct MetricDefinition {
    std::string unit;
    // Value of the metric for `spec`. Returns NaN when the metric is not
    // computable, and may return -inf for a well-formed but silent spectrum.
    std::function<double(const Spectrum &)> compute;
    // Band-limited variant over [start_Hz, stop_Hz], inclusive. Null for a metric
    // that ignores a band; `acceptsBand()` reports which.
    std::function<double(const Spectrum &, double start_Hz, double stop_Hz)> compute_band;
    // SNR using a band of this width centered on the strongest tone.
    std::function<double(const Spectrum &, double bandwidth_Hz)> compute_snr_bandwidth;
    // Circuit-aware variant for metrics that need the measured port's spectrum plus the
    // circuit, a cross-point source, or measurement settings. When set it is called
    // instead of the spectrum callbacks above.
    std::function<double(const MetricContext &)> compute_context;
    // Metric-specific validation of source/settings; returns an empty string when
    // valid or an error naming the offending field.
    std::function<std::string(const Measurement &)> validate;
    // True when the metric reads from `source_component`/`source_port`.
    bool uses_source = false;
    // True for contextual metrics that accept the optional static band as their
    // frequency span.
    bool accepts_context_band = false;

    bool acceptsBand() const { return static_cast<bool>(compute_band) || accepts_context_band; }
    bool isContextual() const { return static_cast<bool>(compute_context); }
};

// Name -> metric. Adding a spectrum metric is one function in flow_metrics.cpp plus
// one registration; context-aware metrics live in flow_cascade_metrics.cpp.
class MetricRegistry {
  public:
    static MetricRegistry &instance();
    const MetricDefinition *find(const std::string &name) const;
    std::vector<std::string> names() const;

  private:
    MetricRegistry();
    std::unordered_map<std::string, MetricDefinition> m_defs;
};

// Checks the metric-specific part of a measurement: source fields and the metric's
// `settings` object. Shared by the flow-file loader, ValidateFlow() and the agent
// parser so all three accept and refuse the same measurement shapes.
std::string validateMeasurementContext(const MetricDefinition &definition,
                                       const Measurement &measurement);
