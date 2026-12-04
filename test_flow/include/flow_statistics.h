#pragma once

#include "flow_result.h"

#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// One measurement's statistics over a run's rows. A statistic is absent when it
// has no meaning for that run: `valid_count == 0` leaves the moments NaN (JSON
// null), and a metric with no check has `has_yield == false` and
// `cpk_valid == false`.
struct MetricStatistics {
    std::string metric_ref;
    std::string name;
    std::string unit;
    int component = -1;
    int port = 0;

    std::size_t count = 0;       // rows carrying this measurement
    std::size_t valid_count = 0; // rows with a finite, valid reading

    double mean = 0.0;
    double sd = 0.0; // sample standard deviation (n - 1)
    double min = 0.0;
    double max = 0.0;
    double p1 = 0.0;
    double p5 = 0.0;
    double p50 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;

    bool has_limits = false;
    bool has_min = false;
    double min_limit = 0.0;
    bool has_max = false;
    double max_limit = 0.0;
    std::size_t checked_rows = 0;
    std::size_t passed_rows = 0;
    bool has_yield = false;
    double yield = 0.0; // passed_rows / checked_rows, in [0, 1]
    bool cpk_valid = false;
    double cpk = 0.0;
};

struct FlowStatistics {
    std::size_t rows = 0;
    std::size_t rows_with_checks = 0;
    std::size_t passed_rows = 0;
    bool has_yield = false;
    double yield = 0.0;
    std::vector<MetricStatistics> metrics;
};

// Summarises every measurement in `result`. UI-free and deterministic: the
// percentiles use linear interpolation between order statistics, and the
// standard deviation is the sample SD (n - 1).
FlowStatistics computeStatistics(const FlowResult &result);

// One histogram bin over a metric's valid readings. Bins are half-open
// [lower, upper) except the last, whose upper edge equals the maximum.
struct HistogramBin {
    double lower = 0.0;
    double upper = 0.0;
    std::size_t count = 0;
};

std::vector<HistogramBin> metricHistogram(const FlowResult &result, const std::string &metric_ref,
                                          std::size_t bin_count);

// One point of a driving-parameter-vs-metric scatter. `x` is the value of
// `result.rows[i].conditions[condition_index]`; `y` is the metric reading.
// `has_verdict` is false when the row carries no checks; `passed` is then false.
struct ScatterPoint {
    double x = 0.0;
    double y = 0.0;
    bool valid = false;
    bool has_verdict = false;
    bool passed = false;
    std::uint32_t sample = 0;
};

std::vector<ScatterPoint> metricScatter(const FlowResult &result, std::size_t condition_index,
                                        const std::string &metric_ref);

// The `statistics` object exported with a Monte Carlo result. Non-finite values
// encode as null, like the row metrics.
nlohmann::json statisticsToJson(const FlowStatistics &statistics);
