#pragma once

#include "flow_metrics.h"
#include "flow_types.h"
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

struct ConditionValue {
    int component = -1;
    std::string path;
    double value = 0.0;
};

// One check applied to one row: the measurement it judged, the limits, and the
// verdict. `valid` is false when the metric itself had no reading, in which case
// the check fails rather than passing by default.
struct CheckResult {
    std::string metric_ref;
    std::string metric;
    int component = -1;
    int port = 0;
    std::string unit;
    double value = 0.0;
    bool valid = false;
    bool has_min = false;
    double min = 0.0;
    bool has_max = false;
    double max = 0.0;
    bool passed = false;
};

// Applies one limit set to one measurement sample. A value exactly on a limit
// passes; an unreadable metric or a value outside a limit fails.
CheckResult evaluateCheck(const Check &check, const MetricSample &sample);

struct FlowRow {
    std::uint32_t sample = 0; // Monte Carlo sample index; 0 for a corner-only row
    std::vector<ConditionValue> conditions;
    std::vector<MetricSample> metrics;
    std::vector<CheckResult> checks;

    bool hasChecks() const { return !checks.empty(); }
    // True when the row has no checks or every check passed.
    bool passed() const;
    // The first failed check, or nullptr when the row passed or has no checks.
    const CheckResult *firstFailedCheck() const;
};

struct FlowResult {
    bool ok = false;
    FlowError error;
    std::string name;
    MonteCarloConfig monte_carlo;
    std::vector<FlowRow> rows;

    // Machine-readable capture. Standard JSON cannot represent NaN/infinity,
    // so non-finite metric values are encoded as JSON null; `valid`
    // distinguishes a measurement from a failure.
    nlohmann::json toJson() const;
};
