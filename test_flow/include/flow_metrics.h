#pragma once

#include "spectrum.h"
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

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

    bool acceptsBand() const { return static_cast<bool>(compute_band); }
};

// Name -> metric. Adding a metric is one function in flow_metrics.cpp plus one
// registration in the constructor below.
class MetricRegistry {
  public:
    static MetricRegistry &instance();
    const MetricDefinition *find(const std::string &name) const;
    std::vector<std::string> names() const;

  private:
    MetricRegistry();
    std::unordered_map<std::string, MetricDefinition> m_defs;
};
