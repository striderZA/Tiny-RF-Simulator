#include "flow_statistics.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

namespace {

bool usable(const MetricSample &sample) { return sample.valid && std::isfinite(sample.value); }

nlohmann::json numberOrNull(double value) {
    return std::isfinite(value) ? nlohmann::json(value) : nlohmann::json(nullptr);
}

} // namespace

std::vector<HistogramBin> metricHistogram(const FlowResult &result, const std::string &metric_ref,
                                          std::size_t bin_count) {
    std::vector<double> values;
    for (const FlowRow &row : result.rows) {
        for (const MetricSample &sample : row.metrics) {
            if (metricRef(sample.component, sample.port, sample.name) == metric_ref &&
                usable(sample))
                values.push_back(sample.value);
        }
    }
    if (values.empty())
        return {};

    const auto [minimum, maximum] = std::minmax_element(values.begin(), values.end());
    if (*minimum == *maximum) {
        HistogramBin bin;
        bin.lower = *minimum;
        bin.upper = *maximum;
        bin.count = values.size();
        return {bin};
    }
    if (bin_count == 0)
        bin_count = 1;

    const double width = (*maximum - *minimum) / static_cast<double>(bin_count);
    std::vector<HistogramBin> bins(bin_count);
    for (std::size_t i = 0; i < bin_count; ++i) {
        bins[i].lower = *minimum + width * static_cast<double>(i);
        bins[i].upper =
            i + 1 == bin_count ? *maximum : *minimum + width * static_cast<double>(i + 1);
    }
    for (double value : values) {
        std::size_t index = static_cast<std::size_t>((value - *minimum) / width);
        if (index >= bin_count)
            index = bin_count - 1;
        ++bins[index].count;
    }
    return bins;
}

std::vector<ScatterPoint> metricScatter(const FlowResult &result, std::size_t condition_index,
                                        const std::string &metric_ref) {
    std::vector<ScatterPoint> points;
    points.reserve(result.rows.size());
    for (const FlowRow &row : result.rows) {
        if (condition_index >= row.conditions.size())
            continue;
        const MetricSample *reading = nullptr;
        for (const MetricSample &sample : row.metrics) {
            if (metricRef(sample.component, sample.port, sample.name) == metric_ref) {
                reading = &sample;
                break;
            }
        }
        if (!reading)
            continue;
        ScatterPoint point;
        point.x = row.conditions[condition_index].value;
        point.y = reading->value;
        point.valid = usable(*reading);
        point.has_verdict = row.hasChecks();
        point.passed = point.has_verdict && row.passed();
        point.sample = row.sample;
        points.push_back(point);
    }
    return points;
}

nlohmann::json statisticsToJson(const FlowStatistics &statistics) {
    nlohmann::json metrics = nlohmann::json::array();
    for (const MetricStatistics &metric : statistics.metrics) {
        metrics.push_back(
            {{"metric_ref", metric.metric_ref},
             {"component", metric.component},
             {"port", metric.port},
             {"name", metric.name},
             {"unit", metric.unit},
             {"count", metric.count},
             {"valid_count", metric.valid_count},
             {"mean", numberOrNull(metric.mean)},
             {"sd", numberOrNull(metric.sd)},
             {"min", numberOrNull(metric.min)},
             {"max", numberOrNull(metric.max)},
             {"p1", numberOrNull(metric.p1)},
             {"p5", numberOrNull(metric.p5)},
             {"p50", numberOrNull(metric.p50)},
             {"p95", numberOrNull(metric.p95)},
             {"p99", numberOrNull(metric.p99)},
             {"has_limits", metric.has_limits},
             {"has_min", metric.has_min},
             {"min_limit",
              metric.has_min ? numberOrNull(metric.min_limit) : nlohmann::json(nullptr)},
             {"has_max", metric.has_max},
             {"max_limit",
              metric.has_max ? numberOrNull(metric.max_limit) : nlohmann::json(nullptr)},
             {"checked_rows", metric.checked_rows},
             {"passed_rows", metric.passed_rows},
             {"has_yield", metric.has_yield},
             {"yield", metric.has_yield ? numberOrNull(metric.yield) : nlohmann::json(nullptr)},
             {"cpk_valid", metric.cpk_valid},
             {"cpk", metric.cpk_valid ? numberOrNull(metric.cpk) : nlohmann::json(nullptr)}});
    }
    return {
        {"rows", statistics.rows},
        {"rows_with_checks", statistics.rows_with_checks},
        {"passed_rows", statistics.passed_rows},
        {"has_yield", statistics.has_yield},
        {"yield", statistics.has_yield ? numberOrNull(statistics.yield) : nlohmann::json(nullptr)},
        {"metrics", std::move(metrics)}};
}
