#include "agent_args.h"
#include "agent_tools.h"
#include "flow_boundary.h"
#include "flow_monte_carlo.h"
#include "flow_statistics.h"

#include "logging_core.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;

constexpr std::size_t kMaxConditions = 4;
constexpr std::size_t kMaxMeasurements = 8;
constexpr std::size_t kMaxChecks = 16;
constexpr std::uint64_t kMaxRows = 1000;
constexpr const char *kLatchHint = "reload the project before running flows again";

[[noreturn]] void fail(AgentError error) { throw AgentArgumentError(std::move(error)); }

[[noreturn]] void invalid(std::string path, std::string message) {
    AgentError error{AgentErrorCode::InvalidArgument, std::move(message)};
    error.details = {{"path", std::move(path)}};
    fail(std::move(error));
}

// Rejects any member of `object` outside `allowed`, matching the schema's additionalProperties.
void checkKeys(const OrderedJson &object, const std::string &path,
               std::initializer_list<std::string_view> allowed) {
    if (!object.is_object())
        invalid(path, "expected an object");
    for (const auto &member : object.items()) {
        const std::string_view key = member.key();
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
            invalid(path + "/" + std::string(key), "unknown field");
    }
}

// A required member of `object`; errors address it as `base/key`.
const OrderedJson &requiredMember(const OrderedJson &object, const std::string &base,
                                  std::string_view key) {
    const auto found = object.find(std::string(key));
    if (found == object.end())
        invalid(base + "/" + std::string(key), "required field is missing");
    return *found;
}

int requiredIndex(const OrderedJson &object, const std::string &base, std::string_view key) {
    const OrderedJson &value = requiredMember(object, base, key);
    const std::string path = base + "/" + std::string(key);
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            invalid(path, "integer is out of range");
        return static_cast<int>(number);
    }
    if (!value.is_number_integer())
        invalid(path, "expected a non-negative integer");
    const auto number = value.get<std::int64_t>();
    if (number < 0)
        invalid(path, "expected a non-negative integer");
    if (number > std::numeric_limits<int>::max())
        invalid(path, "integer is out of range");
    return static_cast<int>(number);
}

std::string requiredString(const OrderedJson &object, const std::string &base,
                           std::string_view key) {
    const OrderedJson &value = requiredMember(object, base, key);
    if (!value.is_string())
        invalid(base + "/" + std::string(key), "expected a string");
    return value.get<std::string>();
}

double finiteNumber(const OrderedJson &value, const std::string &path) {
    if (!value.is_number())
        invalid(path, "expected a number");
    const double number = value.get<double>();
    if (!std::isfinite(number))
        invalid(path, "expected a finite number");
    return number;
}

std::optional<int> checkedIndex(const OrderedJson &value) {
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number <= static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            return static_cast<int>(number);
        return std::nullopt;
    }
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number >= 0 && number <= std::numeric_limits<int>::max())
            return static_cast<int>(number);
    }
    return std::nullopt;
}

std::optional<std::uint64_t> checkedUInt64(const OrderedJson &value) {
    if (value.is_number_unsigned())
        return value.get<std::uint64_t>();
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number >= 0)
            return static_cast<std::uint64_t>(number);
    }
    return std::nullopt;
}

Condition parseCondition(const OrderedJson &item, std::size_t index) {
    const std::string base = "/conditions/" + std::to_string(index);
    checkKeys(item, base,
              {"component", "path", "values", "distribution", "mean", "sigma", "min", "max"});
    Condition condition;
    condition.component = requiredIndex(item, base, "component");
    condition.path = requiredString(item, base, "path");

    const bool has_values = item.contains("values") && !item.at("values").is_null();
    const bool has_distribution =
        item.contains("distribution") && !item.at("distribution").is_null();
    if (has_values == has_distribution)
        invalid(base, "give exactly one of 'values' or 'distribution'");

    if (has_values) {
        const std::string values_path = base + "/values";
        if (!item.at("values").is_array())
            invalid(values_path, "expected an array");
        if (item.at("values").empty())
            invalid(values_path, "expected at least one value");
        for (std::size_t position = 0; position < item.at("values").size(); ++position)
            condition.values.push_back(finiteNumber(item.at("values")[position],
                                                    values_path + "/" + std::to_string(position)));
        return condition;
    }

    const OrderedJson &kind = item.at("distribution");
    if (!kind.is_string())
        invalid(base + "/distribution", "expected a string");
    const std::string name = kind.get<std::string>();
    if (name == "uniform")
        condition.distribution.kind = DistributionKind::Uniform;
    else if (name == "gaussian")
        condition.distribution.kind = DistributionKind::Gaussian;
    else if (name == "log_normal")
        condition.distribution.kind = DistributionKind::LogNormal;
    else
        invalid(base + "/distribution", "expected 'uniform', 'gaussian' or 'log_normal'");

    if (condition.distribution.kind == DistributionKind::Uniform) {
        condition.distribution.min = finiteNumber(requiredMember(item, base, "min"), base + "/min");
        condition.distribution.max = finiteNumber(requiredMember(item, base, "max"), base + "/max");
        condition.distribution.has_min = true;
        condition.distribution.has_max = true;
    } else {
        condition.distribution.mean =
            finiteNumber(requiredMember(item, base, "mean"), base + "/mean");
        condition.distribution.sigma =
            finiteNumber(requiredMember(item, base, "sigma"), base + "/sigma");
        if (item.contains("min") && !item.at("min").is_null()) {
            condition.distribution.min = finiteNumber(item.at("min"), base + "/min");
            condition.distribution.has_min = true;
        }
        if (item.contains("max") && !item.at("max").is_null()) {
            condition.distribution.max = finiteNumber(item.at("max"), base + "/max");
            condition.distribution.has_max = true;
        }
    }
    std::string error;
    if (!validateDistribution(condition.distribution, &error))
        invalid(base + "/distribution", error);
    return condition;
}

Measurement parseMeasurement(const OrderedJson &item, std::size_t index) {
    const std::string base = "/measure/" + std::to_string(index);
    checkKeys(item, base,
              {"component", "port", "metric", "band_start_Hz", "band_stop_Hz", "snr_bandwidth_Hz",
               "source_component", "source_port", "settings"});
    Measurement measurement;
    measurement.component = requiredIndex(item, base, "component");
    measurement.port = requiredIndex(item, base, "port");
    measurement.metric = requiredString(item, base, "metric");

    if (item.contains("source_component") && !item.at("source_component").is_null()) {
        const auto source = checkedIndex(item.at("source_component"));
        if (!source)
            invalid(base + "/source_component", "expected a non-negative integer");
        measurement.source_component = *source;
    }
    if (item.contains("source_port") && !item.at("source_port").is_null()) {
        const auto source_port = checkedIndex(item.at("source_port"));
        if (!source_port)
            invalid(base + "/source_port", "expected a non-negative integer");
        measurement.source_port = *source_port;
    }
    if (item.contains("settings") && !item.at("settings").is_null()) {
        if (!item.at("settings").is_object())
            invalid(base + "/settings", "expected an object");
        measurement.settings = Json::parse(item.at("settings").dump());
    }

    const bool has_start = item.contains("band_start_Hz") && !item.at("band_start_Hz").is_null();
    const bool has_stop = item.contains("band_stop_Hz") && !item.at("band_stop_Hz").is_null();
    if (has_start != has_stop)
        invalid(base, "give both 'band_start_Hz' and 'band_stop_Hz', or neither");
    if (has_start) {
        const double start = finiteNumber(item.at("band_start_Hz"), base + "/band_start_Hz");
        const double stop = finiteNumber(item.at("band_stop_Hz"), base + "/band_stop_Hz");
        if (!(start < stop))
            invalid(base + "/band_start_Hz", "expected a start below 'band_stop_Hz'");
        const MetricDefinition *definition = MetricRegistry::instance().find(measurement.metric);
        if (definition && !definition->acceptsBand())
            invalid(base + "/band_start_Hz",
                    "metric '" + measurement.metric + "' does not take a band");
        measurement.has_band = true;
        measurement.band_start_Hz = start;
        measurement.band_stop_Hz = stop;
    }
    if (item.contains("snr_bandwidth_Hz") && !item.at("snr_bandwidth_Hz").is_null()) {
        const double bandwidth =
            finiteNumber(item.at("snr_bandwidth_Hz"), base + "/snr_bandwidth_Hz");
        if (!(bandwidth > 0.0))
            invalid(base + "/snr_bandwidth_Hz", "expected a positive bandwidth");
        if (measurement.metric != "snr_dB" || measurement.has_band)
            invalid(base + "/snr_bandwidth_Hz", "only valid for an unbanded 'snr_dB' measurement");
        measurement.has_snr_bandwidth = true;
        measurement.snr_bandwidth_Hz = bandwidth;
    }
    const MetricDefinition *definition = MetricRegistry::instance().find(measurement.metric);
    if (definition) {
        const std::string context_error = validateMeasurementContext(*definition, measurement);
        if (!context_error.empty()) {
            const std::string path = context_error.find("source") != std::string::npos
                                         ? base + "/source_component"
                                         : base + "/settings";
            invalid(path, context_error);
        }
    }
    return measurement;
}

Check parseCheck(const OrderedJson &item, std::size_t index) {
    const std::string base = "/checks/" + std::to_string(index);
    checkKeys(item, base, {"metric_ref", "min", "max"});
    Check check;
    check.metric_ref = requiredString(item, base, "metric_ref");
    if (item.contains("min") && !item.at("min").is_null()) {
        check.min = finiteNumber(item.at("min"), base + "/min");
        check.has_min = true;
    }
    if (item.contains("max") && !item.at("max").is_null()) {
        check.max = finiteNumber(item.at("max"), base + "/max");
        check.has_max = true;
    }
    if (!check.has_min && !check.has_max)
        invalid(base, "give 'min', 'max', or both");
    if (check.has_min && check.has_max && check.min > check.max)
        invalid(base + "/min", "expected 'min' not to exceed 'max'");
    return check;
}

AgentErrorCode agentCodeFor(FlowErrorCode code) {
    switch (code) {
    case FlowErrorCode::ComponentNotFound:
    case FlowErrorCode::PortOutOfRange:
        return AgentErrorCode::NotFound;
    case FlowErrorCode::PathNotApplicable:
        return AgentErrorCode::ParamRejected;
    case FlowErrorCode::UnknownMetric:
    case FlowErrorCode::EmptyMeasurement:
    case FlowErrorCode::DuplicateConditionTarget:
    case FlowErrorCode::DuplicateMeasurement:
    case FlowErrorCode::UnknownCheckTarget:
    case FlowErrorCode::DuplicateCheckTarget:
    case FlowErrorCode::InvalidCheckLimits:
    case FlowErrorCode::InvalidBand:
    case FlowErrorCode::InvalidDistribution:
    case FlowErrorCode::InvalidMonteCarlo:
    case FlowErrorCode::InvalidMeasurement:
    case FlowErrorCode::FileUnreadable:
    case FlowErrorCode::InvalidJson:
    case FlowErrorCode::UnsupportedVersion:
    case FlowErrorCode::WrongShape:
    case FlowErrorCode::BadFieldType:
        return AgentErrorCode::InvalidArgument;
    case FlowErrorCode::None:
    case FlowErrorCode::CyclicGraph:
    case FlowErrorCode::DeserializeFailed:
    case FlowErrorCode::SerializeFailed:
        break;
    }
    return AgentErrorCode::Internal;
}

Json encodeRow(const FlowRow &row, bool include_sample) {
    Json conditions = Json::array();
    for (const ConditionValue &swept : row.conditions)
        conditions.push_back(
            {{"component", swept.component}, {"path", swept.path}, {"value", swept.value}});
    Json metrics = Json::array();
    for (const MetricSample &sample : row.metrics) {
        metrics.push_back({{"component", sample.component},
                           {"port", sample.port},
                           {"name", sample.name},
                           {"value", agentNumber(sample.value)},
                           {"unit", sample.unit},
                           {"valid", sample.valid}});
        if (sample.snr_bandwidth_Hz) {
            metrics.back()["snr_bandwidth_Hz"] = *sample.snr_bandwidth_Hz;
            metrics.back()["snr_basis"] = sample.snr_basis;
        }
    }
    Json checks = Json::array();
    for (const CheckResult &check : row.checks) {
        Json entry{{"metric_ref", check.metric_ref},
                   {"value", agentNumber(check.value)},
                   {"unit", check.unit},
                   {"valid", check.valid},
                   {"passed", check.passed}};
        if (check.has_min)
            entry["min"] = check.min;
        if (check.has_max)
            entry["max"] = check.max;
        checks.push_back(std::move(entry));
    }
    const CheckResult *failure = row.firstFailedCheck();
    Json encoded{{"conditions", std::move(conditions)},
                 {"metrics", std::move(metrics)},
                 {"checks", std::move(checks)},
                 {"passed", row.hasChecks() ? Json(row.passed()) : Json(nullptr)},
                 {"first_failure", failure ? Json(failure->metric_ref) : Json(nullptr)}};
    if (include_sample)
        encoded["sample"] = row.sample;
    return encoded;
}

Json encodeCheckSummary(const FlowResult &result) {
    std::size_t passed = 0;
    std::size_t failed = 0;
    for (const FlowRow &row : result.rows) {
        for (const CheckResult &check : row.checks) {
            if (check.passed)
                ++passed;
            else
                ++failed;
        }
    }
    return Json{{"passed", passed}, {"failed", failed}};
}

Json encodeRows(const FlowResult &result) {
    Json rows = Json::array();
    for (const FlowRow &row : result.rows)
        rows.push_back(encodeRow(row, result.monte_carlo.enabled));
    return rows;
}

std::optional<AgentToolResult>
parseTestFlowRequest(const AgentCall &call, std::uint64_t epoch,
                     const std::string &last_replacement_cause,
                     const std::vector<std::string> &undone_summaries,
                     const std::string &flow_latch_message, FlowSpec &spec) {
    AgentArgs args(call.arguments, {"epoch", "conditions", "measure", "checks", "monte_carlo"});
    const std::uint64_t sent_epoch = args.requiredUInt64("epoch");
    if (sent_epoch != epoch)
        return staleMeasurementEpochError(epoch, last_replacement_cause, undone_summaries);
    if (!flow_latch_message.empty()) {
        AgentError latched{AgentErrorCode::Internal, flow_latch_message, std::string(kLatchHint)};
        return agentErrorResult(latched, epoch);
    }

    std::vector<Condition> conditions;
    if (call.arguments.contains("conditions")) {
        const OrderedJson &list = call.arguments.at("conditions");
        if (!list.is_array())
            invalid("/conditions", "expected an array");
        if (list.size() > kMaxConditions)
            invalid("/conditions", "give at most 4 conditions");
        for (std::size_t index = 0; index < list.size(); ++index)
            conditions.push_back(parseCondition(list[index], index));
    }
    const OrderedJson &measure_list = requiredMember(call.arguments, "", "measure");
    if (!measure_list.is_array())
        invalid("/measure", "expected an array");
    if (measure_list.empty() || measure_list.size() > kMaxMeasurements)
        invalid("/measure", "give 1 to 8 measurements");
    std::vector<Measurement> measurements;
    for (std::size_t index = 0; index < measure_list.size(); ++index)
        measurements.push_back(parseMeasurement(measure_list[index], index));

    std::vector<Check> checks;
    if (call.arguments.contains("checks") && !call.arguments.at("checks").is_null()) {
        const OrderedJson &list = call.arguments.at("checks");
        if (!list.is_array())
            invalid("/checks", "expected an array");
        if (list.size() > kMaxChecks)
            invalid("/checks", "give at most 16 checks");
        for (std::size_t index = 0; index < list.size(); ++index)
            checks.push_back(parseCheck(list[index], index));
    }

    for (std::size_t later = 1; later < conditions.size(); ++later)
        for (std::size_t earlier = 0; earlier < later; ++earlier)
            if (conditions[earlier].component == conditions[later].component &&
                conditions[earlier].path == conditions[later].path)
                invalid("/conditions/" + std::to_string(later),
                        "two conditions sweep the same component and path");
    for (std::size_t later = 1; later < measurements.size(); ++later)
        for (std::size_t earlier = 0; earlier < later; ++earlier)
            if (measurements[earlier].component == measurements[later].component &&
                measurements[earlier].port == measurements[later].port &&
                measurements[earlier].metric == measurements[later].metric)
                invalid("/measure/" + std::to_string(later),
                        "two measurements read the same metric on the same port");
    for (std::size_t later = 1; later < checks.size(); ++later)
        for (std::size_t earlier = 0; earlier < later; ++earlier)
            if (checks[earlier].metric_ref == checks[later].metric_ref)
                invalid("/checks/" + std::to_string(later),
                        "two checks limit the same measurement");
    // The reference is resolved here, not only inside ValidateFlow(), so the
    // agent's parse-level rejections are all reported before the run seam and the
    // error names the offending check.
    for (std::size_t index = 0; index < checks.size(); ++index) {
        bool found = false;
        for (const Measurement &measurement : measurements) {
            if (metricRef(measurement.component, measurement.port, measurement.metric) ==
                checks[index].metric_ref) {
                found = true;
                break;
            }
        }
        if (!found)
            invalid("/checks/" + std::to_string(index) + "/metric_ref",
                    "no measurement has this reference");
    }

    MonteCarloConfig monte_carlo;
    if (call.arguments.contains("monte_carlo") && !call.arguments.at("monte_carlo").is_null()) {
        const OrderedJson &mc = call.arguments.at("monte_carlo");
        const std::string base = "/monte_carlo";
        checkKeys(mc, base, {"samples", "seed", "sampling"});
        const OrderedJson &samples = requiredMember(mc, base, "samples");
        const auto parsed_samples = checkedIndex(samples);
        if (!parsed_samples || *parsed_samples < 1 ||
            static_cast<std::size_t>(*parsed_samples) > kMaxMonteCarloSamples)
            invalid(base + "/samples",
                    "expected an integer from 1 to " + std::to_string(kMaxMonteCarloSamples));
        monte_carlo.enabled = true;
        monte_carlo.samples = static_cast<std::size_t>(*parsed_samples);
        if (mc.contains("seed") && !mc.at("seed").is_null()) {
            const auto seed = checkedUInt64(mc.at("seed"));
            if (!seed)
                invalid(base + "/seed", "expected a non-negative integer");
            monte_carlo.seed = *seed;
        }
        if (mc.contains("sampling") && !mc.at("sampling").is_null()) {
            if (!mc.at("sampling").is_string())
                invalid(base + "/sampling", "expected a string");
            const std::string sampling = mc.at("sampling").get<std::string>();
            if (sampling == "random")
                monte_carlo.sampling = MonteCarloSampling::Random;
            else if (sampling == "latin_hypercube")
                monte_carlo.sampling = MonteCarloSampling::LatinHypercube;
            else
                invalid(base + "/sampling", "expected 'random' or 'latin_hypercube'");
        }
    }

    spec = FlowSpec{
        1, "agent", std::move(conditions), std::move(measurements), std::move(checks), monte_carlo};
    std::string monte_carlo_error;
    if (!validateMonteCarlo(spec, &monte_carlo_error))
        invalid("/monte_carlo", monte_carlo_error);

    const std::uint64_t rows = flowRowCount(spec);
    if (rows > kMaxRows) {
        AgentError error{AgentErrorCode::InvalidArgument, "the sweep has " + std::to_string(rows) +
                                                              " rows; the limit is " +
                                                              std::to_string(kMaxRows)};
        error.details = {{"path", "/conditions"}, {"requested", rows}, {"limit", kMaxRows}};
        fail(std::move(error));
    }
    return std::nullopt;
}

} // namespace

class AgentTestFlowRunTask final : public IAgentCallTask {
  public:
    AgentTestFlowRunTask(AgentApi &api, FlowSpec spec, std::uint64_t epoch)
        : m_api(api), m_epoch(epoch), m_revision(api.m_context.commands.revision()),
          m_session(spec, api.m_context.runtime.components().all(), api.m_context.runtime.graph()),
          m_encoded_rows(Json::array()) {
        ++m_api.m_flow_run_active;
    }

    // Destructor-only decrement: the destructor runs on every teardown path
    // (completion, cancel(), the server's cancelWithResult + reset), so a
    // decrement in cancel() or advance() would double-decrement.
    ~AgentTestFlowRunTask() override {
        --m_api.m_flow_run_active;
        cancel();
    }

    std::optional<AgentToolResult> advance(std::chrono::steady_clock::duration budget) override {
        if (m_complete)
            return std::nullopt;

        const std::uint64_t current_epoch = m_api.epoch();
        if (current_epoch != m_epoch) {
            m_session.abandon();
            m_complete = true;
            return staleMeasurementEpochError(current_epoch, m_api.m_last_replacement_cause,
                                              m_api.m_undone_summaries);
        }
        if (m_api.m_context.commands.revision() != m_revision) {
            m_session.abandon();
            m_complete = true;
            return agentErrorResult(
                AgentError{
                    AgentErrorCode::Busy,
                    "the circuit changed during the flow run; retry with the current circuit"},
                current_epoch);
        }

        const bool complete = m_session.advance(kMaxRowsPerAdvance, budget);
        appendNewRows();
        if (!complete)
            return std::nullopt;

        AgentToolResult result =
            resultFor(m_api, m_session.outcome(), m_epoch, std::move(m_encoded_rows));
        m_complete = true;
        return result;
    }

    void cancel() noexcept override {
        if (m_complete)
            return;
        try {
            if (m_api.epoch() != m_epoch || m_api.m_context.commands.revision() != m_revision) {
                m_session.abandon();
            } else {
                m_session.cancel();
                if (m_session.outcome().status == BoundaryStatus::RestoreFailed)
                    static_cast<void>(resultFor(m_api, m_session.outcome(), m_epoch));
            }
        } catch (const std::exception &error) {
            LOG_ERROR("Agent test-flow cancellation failed: %s", error.what());
        } catch (...) {
            LOG_ERROR("Agent test-flow cancellation failed: %s", "unknown exception");
        }
        m_complete = true;
    }

    static AgentToolResult resultFor(AgentApi &api, const BoundaryOutcome &outcome,
                                     std::uint64_t epoch,
                                     std::optional<Json> encoded_rows = std::nullopt) {
        switch (outcome.status) {
        case BoundaryStatus::SnapshotFailed:
            return agentErrorResult(AgentError{AgentErrorCode::Internal,
                                               "cannot snapshot the circuit: " + outcome.message},
                                    epoch);
        case BoundaryStatus::ExecutionFailed:
            return agentErrorResult(
                AgentError{AgentErrorCode::Internal, "flow execution failed: " + outcome.message},
                epoch);
        case BoundaryStatus::RestoreFailed:
            api.m_flow_latch_message =
                "circuit could not be fully restored after a flow run: " + outcome.message;
            api.m_context.commands.markModified();
            return agentErrorResult(AgentError{AgentErrorCode::Internal, api.m_flow_latch_message,
                                               std::string(kLatchHint)},
                                    epoch);
        case BoundaryStatus::Completed:
            break;
        }

        const FlowResult &result = outcome.result;
        if (!result.ok)
            return agentErrorResult(
                AgentError{agentCodeFor(result.error.code), result.error.message}, epoch);

        AgentToolResult reply;
        Json rows = encoded_rows ? std::move(*encoded_rows) : encodeRows(result);
        reply.structured = Json{{"epoch", epoch},
                                {"row_count", result.rows.size()},
                                {"rows", std::move(rows)},
                                {"check_summary", encodeCheckSummary(result)}};
        if (result.monte_carlo.enabled) {
            reply.structured["monte_carlo"] = {
                {"samples", result.monte_carlo.samples},
                {"seed", result.monte_carlo.seed},
                {"sampling", result.monte_carlo.sampling == MonteCarloSampling::LatinHypercube
                                 ? "latin_hypercube"
                                 : "random"}};
            reply.structured["statistics"] = statisticsToJson(computeStatistics(result));
            reply.structured["sensitivity"] = sensitivityToJson(computeSensitivity(result));
        }
        return reply;
    }

  private:
    static constexpr std::size_t kMaxRowsPerAdvance = 64;

    void appendNewRows() {
        const auto &rows = m_session.outcome().result.rows;
        for (; m_encoded_count < rows.size(); ++m_encoded_count)
            m_encoded_rows.push_back(
                encodeRow(rows[m_encoded_count], m_session.outcome().result.monte_carlo.enabled));
    }

    AgentApi &m_api;
    std::uint64_t m_epoch;
    std::uint64_t m_revision;
    FlowRunSession m_session;
    Json m_encoded_rows;
    std::size_t m_encoded_count = 0;
    bool m_complete = false;
};

AgentToolResult executeTestFlowRunTool(AgentApi &api, const AgentCall &call) {
    const std::uint64_t epoch = api.epoch();
    FlowSpec spec;
    if (auto early = parseTestFlowRequest(call, epoch, api.m_last_replacement_cause,
                                          api.m_undone_summaries, api.m_flow_latch_message, spec))
        return std::move(*early);
    const BoundaryOutcome outcome = api.m_run_boundary(
        spec, api.m_context.runtime.components().all(), api.m_context.runtime.graph());
    return AgentTestFlowRunTask::resultFor(api, outcome, epoch);
}

std::unique_ptr<IAgentCallTask> startTestFlowRunTask(AgentApi &api, const AgentCall &call) {
    const std::uint64_t epoch = api.epoch();
    FlowSpec spec;
    if (auto early = parseTestFlowRequest(call, epoch, api.m_last_replacement_cause,
                                          api.m_undone_summaries, api.m_flow_latch_message, spec))
        return completedAgentCallTask(std::move(*early));
    return std::make_unique<AgentTestFlowRunTask>(api, std::move(spec), epoch);
}
