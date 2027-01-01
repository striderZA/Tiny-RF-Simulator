#include "flow_result.h"

#include "flow_statistics.h"

#include <cmath>

namespace {

nlohmann::json encodeValue(double value) {
    return std::isfinite(value) ? nlohmann::json(value) : nlohmann::json(nullptr);
}

} // namespace

CheckResult evaluateCheck(const Check &check, const MetricSample &sample) {
    CheckResult result;
    result.metric_ref = check.metric_ref;
    result.metric = sample.name;
    result.component = sample.component;
    result.port = sample.port;
    result.unit = sample.unit;
    result.value = sample.value;
    result.valid = sample.valid;
    result.has_min = check.has_min;
    result.min = check.min;
    result.has_max = check.has_max;
    result.max = check.max;

    // An unreadable metric cannot satisfy a limit: failing is the honest verdict,
    // because nothing proved the value is acceptable.
    result.passed = sample.valid;
    if (result.passed && check.has_min)
        result.passed = sample.value >= check.min;
    if (result.passed && check.has_max)
        result.passed = sample.value <= check.max;
    return result;
}

bool FlowRow::passed() const {
    for (const CheckResult &check : checks) {
        if (!check.passed)
            return false;
    }
    return true;
}

const CheckResult *FlowRow::firstFailedCheck() const {
    for (const CheckResult &check : checks) {
        if (!check.passed)
            return &check;
    }
    return nullptr;
}

nlohmann::json FlowResult::toJson() const {
    nlohmann::json root;
    root["version"] = 1;
    root["name"] = name;
    root["ok"] = ok;

    if (!ok) {
        nlohmann::json error_json;
        error_json["code"] = flowErrorCodeName(error.code);
        error_json["message"] = error.message;
        root["error"] = error_json;
    }

    size_t checks_passed = 0;
    size_t checks_failed = 0;
    nlohmann::json rows_json = nlohmann::json::array();
    for (const auto &row : rows) {
        nlohmann::json row_json;
        if (monte_carlo.enabled)
            row_json["sample"] = row.sample;

        nlohmann::json conditions_json = nlohmann::json::object();
        for (const auto &condition : row.conditions)
            conditions_json[std::to_string(condition.component) + ":" + condition.path] =
                condition.value;
        row_json["conditions"] = conditions_json;

        nlohmann::json metrics_json = nlohmann::json::object();
        for (const auto &sample : row.metrics) {
            nlohmann::json entry;
            entry["value"] = encodeValue(sample.value);
            entry["unit"] = sample.unit;
            entry["valid"] = sample.valid;
            if (!sample.unavailable_reason.empty())
                entry["unavailable_reason"] = sample.unavailable_reason;
            if (sample.snr_bandwidth_Hz) {
                entry["snr_bandwidth_Hz"] = *sample.snr_bandwidth_Hz;
                entry["snr_basis"] = sample.snr_basis;
            }
            metrics_json[std::to_string(sample.component) + ":" + std::to_string(sample.port) +
                         ":" + sample.name] = entry;
        }
        row_json["metrics"] = metrics_json;

        nlohmann::json checks_json = nlohmann::json::array();
        for (const auto &check : row.checks) {
            if (check.passed)
                ++checks_passed;
            else
                ++checks_failed;
            nlohmann::json entry;
            entry["metric_ref"] = check.metric_ref;
            entry["value"] = encodeValue(check.value);
            entry["unit"] = check.unit;
            entry["valid"] = check.valid;
            if (check.has_min)
                entry["min"] = check.min;
            if (check.has_max)
                entry["max"] = check.max;
            entry["passed"] = check.passed;
            checks_json.push_back(std::move(entry));
        }
        row_json["checks"] = std::move(checks_json);

        // A row without checks has no verdict; null says so instead of claiming a
        // pass nobody asked for.
        if (row.hasChecks())
            row_json["passed"] = row.passed();
        else
            row_json["passed"] = nullptr;

        const CheckResult *first_failure = row.firstFailedCheck();
        row_json["first_failure"] =
            first_failure ? nlohmann::json(first_failure->metric_ref) : nlohmann::json(nullptr);

        rows_json.push_back(std::move(row_json));
    }
    root["rows"] = rows_json;
    root["check_summary"] = {{"passed", checks_passed}, {"failed", checks_failed}};

    // Monte Carlo results carry their settings and statistics; a corner-only
    // flow's export stays byte-identical to the pre-Monte-Carlo shape.
    if (monte_carlo.enabled) {
        root["monte_carlo"] = {
            {"samples", monte_carlo.samples},
            {"seed", monte_carlo.seed},
            {"sampling", monte_carlo.sampling == MonteCarloSampling::LatinHypercube
                             ? "latin_hypercube"
                             : "random"}};
        if (ok) {
            root["statistics"] = statisticsToJson(computeStatistics(*this));
            root["sensitivity"] = sensitivityToJson(computeSensitivity(*this));
        }
    }
    return root;
}
