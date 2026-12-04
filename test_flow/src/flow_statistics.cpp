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

double percentile(const std::vector<double> &sorted, double fraction) {
    if (sorted.empty())
        return 0.0;
    if (sorted.size() == 1)
        return sorted.front();
    const double position = fraction * static_cast<double>(sorted.size() - 1);
    const auto lower = static_cast<std::size_t>(std::floor(position));
    const auto upper = static_cast<std::size_t>(std::ceil(position));
    if (lower == upper)
        return sorted[lower];
    const double weight = position - static_cast<double>(lower);
    return sorted[lower] * (1.0 - weight) + sorted[upper] * weight;
}

nlohmann::json numberOrNull(double value) {
    return std::isfinite(value) ? nlohmann::json(value) : nlohmann::json(nullptr);
}

} // namespace

FlowStatistics computeStatistics(const FlowResult &result) {
    struct Topic {
        MetricStatistics statistics;
        std::vector<double> values;
        bool check_seen = false;
    };

    FlowStatistics out;
    out.rows = result.rows.size();
    std::vector<Topic> topics;

    for (const FlowRow &row : result.rows) {
        if (row.hasChecks()) {
            ++out.rows_with_checks;
            if (row.passed())
                ++out.passed_rows;
        }

        for (const MetricSample &sample : row.metrics) {
            const std::string ref = metricRef(sample.component, sample.port, sample.name);
            auto found = std::find_if(topics.begin(), topics.end(), [&](const Topic &topic) {
                return topic.statistics.metric_ref == ref;
            });
            if (found == topics.end()) {
                Topic topic;
                topic.statistics.metric_ref = ref;
                topic.statistics.name = sample.name;
                topic.statistics.unit = sample.unit;
                topic.statistics.component = sample.component;
                topic.statistics.port = sample.port;
                topics.push_back(std::move(topic));
                found = std::prev(topics.end());
            }
            Topic &topic = *found;
            ++topic.statistics.count;
            if (usable(sample)) {
                ++topic.statistics.valid_count;
                topic.values.push_back(sample.value);
            }
        }

        for (const CheckResult &check : row.checks) {
            auto found = std::find_if(topics.begin(), topics.end(), [&](const Topic &topic) {
                return topic.statistics.metric_ref == check.metric_ref;
            });
            if (found == topics.end())
                continue;
            Topic &topic = *found;
            if (!topic.check_seen) {
                topic.check_seen = true;
                topic.statistics.has_limits = true;
                topic.statistics.has_min = check.has_min;
                topic.statistics.min_limit = check.min;
                topic.statistics.has_max = check.has_max;
                topic.statistics.max_limit = check.max;
            }
            ++topic.statistics.checked_rows;
            if (check.passed)
                ++topic.statistics.passed_rows;
        }
    }

    if (out.rows_with_checks > 0) {
        out.has_yield = true;
        out.yield =
            static_cast<double>(out.passed_rows) / static_cast<double>(out.rows_with_checks);
    }

    out.metrics.reserve(topics.size());
    for (Topic &topic : topics) {
        MetricStatistics &statistics = topic.statistics;
        auto &values = topic.values;
        if (!values.empty()) {
            std::sort(values.begin(), values.end());
            statistics.min = values.front();
            statistics.max = values.back();
            double total = 0.0;
            for (double value : values)
                total += value;
            statistics.mean = total / static_cast<double>(values.size());

            if (values.size() > 1) {
                double squared = 0.0;
                for (double value : values) {
                    const double delta = value - statistics.mean;
                    squared += delta * delta;
                }
                statistics.sd = std::sqrt(squared / static_cast<double>(values.size() - 1));
            }

            statistics.p1 = percentile(values, 0.01);
            statistics.p5 = percentile(values, 0.05);
            statistics.p50 = percentile(values, 0.50);
            statistics.p95 = percentile(values, 0.95);
            statistics.p99 = percentile(values, 0.99);

            if (statistics.has_limits && statistics.sd > 0.0) {
                double cpk = std::numeric_limits<double>::infinity();
                if (statistics.has_max)
                    cpk = std::min(cpk, (statistics.max_limit - statistics.mean) /
                                            (3.0 * statistics.sd));
                if (statistics.has_min)
                    cpk = std::min(cpk, (statistics.mean - statistics.min_limit) /
                                            (3.0 * statistics.sd));
                if (std::isfinite(cpk)) {
                    statistics.cpk_valid = true;
                    statistics.cpk = cpk;
                }
            }
        }

        if (statistics.valid_count == 0) {
            statistics.mean = std::numeric_limits<double>::quiet_NaN();
            statistics.sd = statistics.mean;
            statistics.min = statistics.mean;
            statistics.max = statistics.mean;
            statistics.p1 = statistics.mean;
            statistics.p5 = statistics.mean;
            statistics.p50 = statistics.mean;
            statistics.p95 = statistics.mean;
            statistics.p99 = statistics.mean;
        }

        if (statistics.checked_rows > 0) {
            statistics.has_yield = true;
            statistics.yield = static_cast<double>(statistics.passed_rows) /
                               static_cast<double>(statistics.checked_rows);
        }
        out.metrics.push_back(std::move(statistics));
    }
    return out;
}
