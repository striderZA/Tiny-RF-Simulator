#include "flow_statistics.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

bool usable(const MetricSample &sample) { return sample.valid && std::isfinite(sample.value); }

double sampleStandardDeviation(const std::vector<double> &values, double mean) {
    if (values.size() < 2)
        return 0.0;
    double squared = 0.0;
    for (double value : values) {
        const double delta = value - mean;
        squared += delta * delta;
    }
    if (!(squared > 0.0) || !std::isfinite(squared))
        return 0.0;
    return std::sqrt(squared / static_cast<double>(values.size() - 1));
}

double meanOf(const std::vector<double> &values) {
    if (values.empty())
        return 0.0;
    double total = 0.0;
    for (double value : values)
        total += value;
    return total / static_cast<double>(values.size());
}

// Solves A * x = b in place by Gaussian elimination with partial pivoting. Returns
// false when the matrix is singular or ill-conditioned, leaving x untouched.
bool solveLinearSystem(std::vector<std::vector<double>> matrix, std::vector<double> rhs,
                       std::vector<double> &solution) {
    const std::size_t n = matrix.size();
    if (n == 0 || rhs.size() != n)
        return false;
    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot_row = col;
        double pivot_magnitude = std::abs(matrix[col][col]);
        for (std::size_t row = col + 1; row < n; ++row) {
            const double magnitude = std::abs(matrix[row][col]);
            if (magnitude > pivot_magnitude) {
                pivot_magnitude = magnitude;
                pivot_row = row;
            }
        }
        if (!(pivot_magnitude > 1e-10) || !std::isfinite(pivot_magnitude))
            return false;
        if (pivot_row != col) {
            std::swap(matrix[pivot_row], matrix[col]);
            std::swap(rhs[pivot_row], rhs[col]);
        }
        const double pivot = matrix[col][col];
        for (std::size_t row = col + 1; row < n; ++row) {
            const double factor = matrix[row][col] / pivot;
            if (factor == 0.0)
                continue;
            for (std::size_t k = col; k < n; ++k)
                matrix[row][k] -= factor * matrix[col][k];
            rhs[row] -= factor * rhs[col];
        }
    }
    solution.assign(n, 0.0);
    for (std::size_t i = n; i-- > 0;) {
        double total = rhs[i];
        for (std::size_t k = i + 1; k < n; ++k)
            total -= matrix[i][k] * solution[k];
        solution[i] = total / matrix[i][i];
        if (!std::isfinite(solution[i]))
            return false;
    }
    return true;
}

nlohmann::json numberOrNull(bool valid, double value) {
    return valid && std::isfinite(value) ? nlohmann::json(value) : nlohmann::json(nullptr);
}

} // namespace

FlowSensitivity computeSensitivity(const FlowResult &result) {
    FlowSensitivity out;
    std::size_t condition_count = 0;
    for (const FlowRow &row : result.rows) {
        if (!row.conditions.empty()) {
            condition_count = row.conditions.size();
            break;
        }
    }
    if (condition_count == 0 || result.rows.size() < 2)
        return out;

    // Parameter labels come from the first row that carries each condition column.
    std::vector<int> condition_components(condition_count, -1);
    std::vector<std::string> condition_paths(condition_count);
    for (const FlowRow &row : result.rows) {
        if (row.conditions.size() != condition_count)
            continue;
        for (std::size_t j = 0; j < condition_count; ++j) {
            if (condition_components[j] < 0) {
                condition_components[j] = row.conditions[j].component;
                condition_paths[j] = row.conditions[j].path;
            }
        }
    }

    struct MetricColumn {
        MetricSensitivity meta;
        std::vector<double> values; // parallel to result.rows; NaN when absent or invalid
    };
    std::vector<MetricColumn> columns;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (std::size_t r = 0; r < result.rows.size(); ++r) {
        const FlowRow &row = result.rows[r];
        for (const MetricSample &sample : row.metrics) {
            const std::string ref = metricRef(sample.component, sample.port, sample.name);
            auto found =
                std::find_if(columns.begin(), columns.end(), [&](const MetricColumn &column) {
                    return column.meta.metric_ref == ref;
                });
            if (found == columns.end()) {
                MetricColumn column;
                column.meta.metric_ref = ref;
                column.meta.name = sample.name;
                column.meta.unit = sample.unit;
                column.meta.component = sample.component;
                column.meta.port = sample.port;
                column.values.assign(result.rows.size(), nan);
                columns.push_back(std::move(column));
                found = std::prev(columns.end());
            }
            if (usable(sample))
                found->values[r] = sample.value;
        }
    }

    for (MetricColumn &column : columns) {
        // Complete cases: a finite metric reading and every condition value present.
        std::vector<std::size_t> rows;
        rows.reserve(result.rows.size());
        for (std::size_t r = 0; r < result.rows.size(); ++r) {
            if (!std::isfinite(column.values[r]))
                continue;
            if (result.rows[r].conditions.size() != condition_count)
                continue;
            bool finite = true;
            for (const ConditionValue &condition : result.rows[r].conditions) {
                if (!std::isfinite(condition.value)) {
                    finite = false;
                    break;
                }
            }
            if (finite)
                rows.push_back(r);
        }
        const std::size_t n = rows.size();
        column.meta.sample_count = n;

        std::vector<double> y;
        y.reserve(n);
        for (std::size_t r : rows)
            y.push_back(column.values[r]);
        const double y_mean = meanOf(y);
        const double y_sd = sampleStandardDeviation(y, y_mean);
        const bool y_varies = y_sd > 0.0 && std::isfinite(y_sd);

        std::vector<std::vector<double>> x(condition_count);
        std::vector<double> x_means(condition_count, 0.0);
        std::vector<double> x_sds(condition_count, 0.0);
        for (std::size_t j = 0; j < condition_count; ++j) {
            x[j].reserve(n);
            for (std::size_t r : rows)
                x[j].push_back(result.rows[r].conditions[j].value);
            x_means[j] = meanOf(x[j]);
            x_sds[j] = sampleStandardDeviation(x[j], x_means[j]);
        }

        std::vector<ParameterSensitivity> entries(condition_count);
        for (std::size_t j = 0; j < condition_count; ++j) {
            ParameterSensitivity &entry = entries[j];
            entry.condition_index = j;
            entry.component = condition_components[j];
            entry.path = condition_paths[j];
            if (n < 2 || !y_varies || !(x_sds[j] > 0.0) || !std::isfinite(x_sds[j]))
                continue;
            double covariance = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                covariance += (x[j][i] - x_means[j]) * (y[i] - y_mean);
            }
            const double denominator = static_cast<double>(n - 1) * x_sds[j] * y_sd;
            if (!(denominator > 0.0) || !std::isfinite(denominator))
                continue;
            double correlation = covariance / denominator;
            if (!std::isfinite(correlation))
                continue;
            correlation = std::clamp(correlation, -1.0, 1.0);
            entry.correlation_valid = true;
            entry.correlation = correlation;
        }

        // Multiple linear regression on standardized variables: R * beta = r, where R is
        // the parameters' correlation matrix and r their correlations with the metric.
        std::vector<std::size_t> active;
        for (std::size_t j = 0; j < condition_count; ++j) {
            if (entries[j].correlation_valid)
                active.push_back(j);
        }
        if (y_varies && !active.empty() && n > active.size()) {
            const std::size_t p = active.size();
            std::vector<std::vector<double>> matrix(p, std::vector<double>(p, 0.0));
            std::vector<double> rhs(p, 0.0);
            for (std::size_t a = 0; a < p; ++a) {
                rhs[a] = entries[active[a]].correlation;
                for (std::size_t b = 0; b < p; ++b) {
                    if (a == b) {
                        matrix[a][b] = 1.0;
                        continue;
                    }
                    double covariance = 0.0;
                    for (std::size_t i = 0; i < n; ++i)
                        covariance += (x[active[a]][i] - x_means[active[a]]) *
                                      (x[active[b]][i] - x_means[active[b]]);
                    const double denominator =
                        static_cast<double>(n - 1) * x_sds[active[a]] * x_sds[active[b]];
                    matrix[a][b] = denominator > 0.0 ? covariance / denominator : 0.0;
                }
            }
            std::vector<double> beta;
            if (solveLinearSystem(matrix, rhs, beta)) {
                bool solved = true;
                for (double value : beta) {
                    if (!std::isfinite(value)) {
                        solved = false;
                        break;
                    }
                }
                if (solved) {
                    for (std::size_t a = 0; a < p; ++a) {
                        ParameterSensitivity &entry = entries[active[a]];
                        entry.regression_valid = true;
                        entry.standardized_coefficient = beta[a];
                    }
                    column.meta.ranking_uses_regression = true;
                }
            }
        }

        for (ParameterSensitivity &entry : entries) {
            if (entry.regression_valid) {
                entry.effect_valid = true;
                entry.effect_per_sigma = entry.standardized_coefficient * y_sd;
            } else if (entry.correlation_valid) {
                entry.effect_valid = true;
                entry.effect_per_sigma = entry.correlation * y_sd;
            }
        }

        std::stable_sort(
            entries.begin(), entries.end(),
            [](const ParameterSensitivity &a, const ParameterSensitivity &b) {
                const double a_effect = a.effect_valid ? std::abs(a.effect_per_sigma) : -1.0;
                const double b_effect = b.effect_valid ? std::abs(b.effect_per_sigma) : -1.0;
                if (a_effect != b_effect)
                    return a_effect > b_effect;
                const double a_corr = a.correlation_valid ? std::abs(a.correlation) : -1.0;
                const double b_corr = b.correlation_valid ? std::abs(b.correlation) : -1.0;
                if (a_corr != b_corr)
                    return a_corr > b_corr;
                return a.condition_index < b.condition_index;
            });
        column.meta.parameters = std::move(entries);
        out.metrics.push_back(std::move(column.meta));
    }
    return out;
}

nlohmann::json sensitivityToJson(const FlowSensitivity &sensitivity) {
    nlohmann::json metrics = nlohmann::json::array();
    for (const MetricSensitivity &metric : sensitivity.metrics) {
        nlohmann::json parameters = nlohmann::json::array();
        for (const ParameterSensitivity &parameter : metric.parameters) {
            parameters.push_back(
                {{"condition_index", parameter.condition_index},
                 {"component", parameter.component},
                 {"path", parameter.path},
                 {"correlation_valid", parameter.correlation_valid},
                 {"correlation", numberOrNull(parameter.correlation_valid, parameter.correlation)},
                 {"regression_valid", parameter.regression_valid},
                 {"standardized_coefficient",
                  numberOrNull(parameter.regression_valid, parameter.standardized_coefficient)},
                 {"effect_valid", parameter.effect_valid},
                 {"effect_per_sigma",
                  numberOrNull(parameter.effect_valid, parameter.effect_per_sigma)}});
        }
        metrics.push_back({{"metric_ref", metric.metric_ref},
                           {"component", metric.component},
                           {"port", metric.port},
                           {"name", metric.name},
                           {"unit", metric.unit},
                           {"sample_count", metric.sample_count},
                           {"ranking_uses_regression", metric.ranking_uses_regression},
                           {"parameters", std::move(parameters)}});
    }
    return {{"metrics", std::move(metrics)}};
}
