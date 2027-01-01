#include "flow_runner.h"

#include "band_power.h"
#include "component_interface.h"
#include "flow_metrics.h"
#include "flow_monte_carlo.h"
#include "flow_params.h"
#include "flow_prepared_run.h"
#include "node_graph_engine.h"
#include "rewire.h"
#include "signal_node.h"

#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

FlowResult fail(const FlowSpec &spec, FlowErrorCode code, const std::string &message) {
    FlowResult result;
    result.name = spec.name;
    result.ok = false;
    result.error.code = code;
    result.error.message = message;
    return result;
}

IComponentEngine *engineById(std::span<IComponentEngine *const> components, int id) {
    for (auto *component : components) {
        if (component && component->id() == id)
            return component;
    }
    return nullptr;
}

std::string knownMetricNames() {
    std::string out;
    for (const auto &name : MetricRegistry::instance().names()) {
        if (!out.empty())
            out += ", ";
        out += name;
    }
    return out;
}

std::optional<int> checkedJsonInt(const nlohmann::json &value) {
    if (value.is_number_unsigned()) {
        const std::uint64_t number = value.get<std::uint64_t>();
        if (number <= static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            return static_cast<int>(number);
        return std::nullopt;
    }
    if (value.is_number_integer()) {
        const std::int64_t number = value.get<std::int64_t>();
        if (number >= static_cast<std::int64_t>(std::numeric_limits<int>::min()) &&
            number <= static_cast<std::int64_t>(std::numeric_limits<int>::max()))
            return static_cast<int>(number);
    }
    return std::nullopt;
}

std::optional<std::uint64_t> checkedJsonUInt64(const nlohmann::json &value) {
    if (value.is_number_unsigned())
        return value.get<std::uint64_t>();
    if (value.is_number_integer()) {
        const std::int64_t number = value.get<std::int64_t>();
        if (number >= 0)
            return static_cast<std::uint64_t>(number);
    }
    return std::nullopt;
}

} // namespace

FlowLoadResult LoadFlowFile(const std::string &path) {
    FlowLoadResult out;
    const auto fail = [&](FlowErrorCode code, const std::string &message) {
        out.ok = false;
        out.error.code = code;
        out.error.message = message;
        // A failure must not leak partially parsed state: conditions and name are
        // populated before the measure section is validated.
        out.spec = FlowSpec{};
        return out;
    };

    std::ifstream in(path);
    if (!in.is_open())
        return fail(FlowErrorCode::FileUnreadable, "cannot open flow file '" + path + "'");

    nlohmann::json root;
    try {
        in >> root;
    } catch (const nlohmann::json::exception &e) {
        return fail(FlowErrorCode::InvalidJson,
                    "invalid JSON in '" + path + "': " + std::string(e.what()));
    }
    if (!root.is_object())
        return fail(FlowErrorCode::WrongShape, "flow file root must be a JSON object");

    if (!root.contains("version"))
        return fail(FlowErrorCode::WrongShape, "missing required field 'version'");
    const auto version = checkedJsonInt(root["version"]);
    if (!version)
        return fail(FlowErrorCode::BadFieldType, "'version' must be a representable integer");
    if (*version != 1)
        return fail(FlowErrorCode::UnsupportedVersion,
                    "unsupported flow version " + std::to_string(*version) + " (expected 1)");
    out.spec.version = 1;

    out.spec.name = std::filesystem::path(path).stem().string();
    if (root.contains("name") && !root["name"].is_null()) {
        if (!root["name"].is_string())
            return fail(FlowErrorCode::BadFieldType, "'name' must be a string");
        out.spec.name = root["name"].get<std::string>();
    }

    if (root.contains("monte_carlo") && !root["monte_carlo"].is_null()) {
        const nlohmann::json &mj = root["monte_carlo"];
        if (!mj.is_object())
            return fail(FlowErrorCode::WrongShape, "'monte_carlo' must be an object");
        if (!mj.contains("samples"))
            return fail(FlowErrorCode::WrongShape, "monte_carlo is missing 'samples'");
        const auto samples = checkedJsonInt(mj["samples"]);
        if (!samples)
            return fail(FlowErrorCode::InvalidMonteCarlo,
                        "monte_carlo.samples must be a representable integer");
        if (*samples < 1 || static_cast<std::size_t>(*samples) > kMaxMonteCarloSamples)
            return fail(FlowErrorCode::InvalidMonteCarlo,
                        "monte_carlo.samples must be between 1 and " +
                            std::to_string(kMaxMonteCarloSamples));
        out.spec.monte_carlo.enabled = true;
        out.spec.monte_carlo.samples = static_cast<std::size_t>(*samples);

        if (mj.contains("seed") && !mj["seed"].is_null()) {
            const auto seed = checkedJsonUInt64(mj["seed"]);
            if (!seed)
                return fail(FlowErrorCode::InvalidMonteCarlo,
                            "monte_carlo.seed must be a non-negative integer");
            out.spec.monte_carlo.seed = *seed;
        }
        if (mj.contains("sampling") && !mj["sampling"].is_null()) {
            if (!mj["sampling"].is_string())
                return fail(FlowErrorCode::BadFieldType, "monte_carlo.sampling must be a string");
            const std::string sampling = mj["sampling"].get<std::string>();
            if (sampling == "random")
                out.spec.monte_carlo.sampling = MonteCarloSampling::Random;
            else if (sampling == "latin_hypercube")
                out.spec.monte_carlo.sampling = MonteCarloSampling::LatinHypercube;
            else
                return fail(FlowErrorCode::InvalidMonteCarlo,
                            "monte_carlo.sampling must be 'random' or 'latin_hypercube'");
        }
    }

    if (root.contains("conditions") && !root["conditions"].is_null()) {
        if (!root["conditions"].is_array())
            return fail(FlowErrorCode::WrongShape, "'conditions' must be an array");

        size_t index = 0;
        for (const auto &cj : root["conditions"]) {
            const std::string where = "conditions[" + std::to_string(index) + "]";
            if (!cj.is_object())
                return fail(FlowErrorCode::WrongShape, where + " must be an object");
            if (!cj.contains("component"))
                return fail(FlowErrorCode::WrongShape, where + " is missing 'component'");
            const auto component_id = checkedJsonInt(cj["component"]);
            if (!component_id)
                return fail(FlowErrorCode::BadFieldType,
                            where + ".component must be a representable integer");
            if (!cj.contains("path"))
                return fail(FlowErrorCode::WrongShape, where + " is missing 'path'");
            if (!cj["path"].is_string())
                return fail(FlowErrorCode::BadFieldType, where + ".path must be a string");
            const bool has_values = cj.contains("values") && !cj["values"].is_null();
            const bool has_distribution =
                cj.contains("distribution") && !cj["distribution"].is_null();
            if (has_values == has_distribution)
                return fail(FlowErrorCode::WrongShape,
                            where + " needs exactly one of 'values' or 'distribution'");

            Condition condition;
            condition.component = *component_id;
            condition.path = cj["path"].get<std::string>();

            if (has_values) {
                if (!cj["values"].is_array())
                    return fail(FlowErrorCode::WrongShape, where + ".values must be an array");
                if (cj["values"].empty())
                    return fail(FlowErrorCode::WrongShape, where + ".values must not be empty");
                for (const auto &vj : cj["values"]) {
                    if (!vj.is_number())
                        return fail(FlowErrorCode::BadFieldType,
                                    where + ".values must contain only numbers");
                    condition.values.push_back(vj.get<double>());
                }
            } else {
                if (!cj["distribution"].is_string())
                    return fail(FlowErrorCode::BadFieldType,
                                where + ".distribution must be a string");
                const std::string name = cj["distribution"].get<std::string>();
                if (name == "uniform")
                    condition.distribution.kind = DistributionKind::Uniform;
                else if (name == "gaussian")
                    condition.distribution.kind = DistributionKind::Gaussian;
                else if (name == "log_normal")
                    condition.distribution.kind = DistributionKind::LogNormal;
                else
                    return fail(FlowErrorCode::InvalidDistribution,
                                where + ".distribution must be 'uniform', 'gaussian' or "
                                        "'log_normal'");

                const auto read_number = [&](const char *key, double &out) -> bool {
                    if (!cj.contains(key))
                        return false;
                    if (!cj[key].is_number())
                        return false;
                    out = cj[key].get<double>();
                    return std::isfinite(out);
                };
                const bool uniform = condition.distribution.kind == DistributionKind::Uniform;
                if (uniform) {
                    if (!read_number("min", condition.distribution.min) ||
                        !read_number("max", condition.distribution.max))
                        return fail(FlowErrorCode::InvalidDistribution,
                                    where +
                                        ": a uniform distribution needs finite 'min' and 'max'");
                    condition.distribution.has_min = true;
                    condition.distribution.has_max = true;
                } else {
                    if (!read_number("mean", condition.distribution.mean) ||
                        !read_number("sigma", condition.distribution.sigma))
                        return fail(FlowErrorCode::InvalidDistribution,
                                    where + ": a " + name +
                                        " distribution needs finite 'mean' and 'sigma'");
                    if (cj.contains("min") && !cj["min"].is_null()) {
                        if (!read_number("min", condition.distribution.min))
                            return fail(FlowErrorCode::InvalidDistribution,
                                        where + ".min must be a finite number");
                        condition.distribution.has_min = true;
                    }
                    if (cj.contains("max") && !cj["max"].is_null()) {
                        if (!read_number("max", condition.distribution.max))
                            return fail(FlowErrorCode::InvalidDistribution,
                                        where + ".max must be a finite number");
                        condition.distribution.has_max = true;
                    }
                }
                std::string distribution_error;
                if (!validateDistribution(condition.distribution, &distribution_error))
                    return fail(FlowErrorCode::InvalidDistribution,
                                where + ": " + distribution_error);
            }
            for (const auto &existing : out.spec.conditions) {
                if (existing.component == condition.component && existing.path == condition.path)
                    return fail(FlowErrorCode::DuplicateConditionTarget,
                                where + ": duplicate condition target '" + condition.path +
                                    "' on component " + std::to_string(condition.component));
            }
            out.spec.conditions.push_back(std::move(condition));
            ++index;
        }
    }

    if (!root.contains("measure") || root["measure"].is_null())
        return fail(FlowErrorCode::WrongShape, "missing required field 'measure'");
    if (!root["measure"].is_array())
        return fail(FlowErrorCode::WrongShape, "'measure' must be an array");
    if (root["measure"].empty())
        return fail(FlowErrorCode::EmptyMeasurement, "'measure' must not be empty");

    size_t index = 0;
    for (const auto &mj : root["measure"]) {
        const std::string where = "measure[" + std::to_string(index) + "]";
        if (!mj.is_object())
            return fail(FlowErrorCode::WrongShape, where + " must be an object");
        if (!mj.contains("component"))
            return fail(FlowErrorCode::WrongShape, where + " is missing 'component'");
        const auto component_id = checkedJsonInt(mj["component"]);
        if (!component_id)
            return fail(FlowErrorCode::BadFieldType,
                        where + ".component must be a representable integer");

        Measurement measurement;
        measurement.component = *component_id;

        if (mj.contains("port") && !mj["port"].is_null()) {
            const auto port = checkedJsonInt(mj["port"]);
            if (!port)
                return fail(FlowErrorCode::BadFieldType,
                            where + ".port must be a representable integer");
            measurement.port = *port;
            if (measurement.port < 0)
                return fail(FlowErrorCode::BadFieldType, where + ".port must not be negative");
        }

        if (!mj.contains("metric"))
            return fail(FlowErrorCode::WrongShape, where + " is missing 'metric'");
        if (!mj["metric"].is_string())
            return fail(FlowErrorCode::BadFieldType, where + ".metric must be a string");
        measurement.metric = mj["metric"].get<std::string>();
        const MetricDefinition *definition = MetricRegistry::instance().find(measurement.metric);
        if (definition == nullptr)
            return fail(FlowErrorCode::UnknownMetric, where + ": unknown metric '" +
                                                          measurement.metric +
                                                          "' (known: " + knownMetricNames() + ")");

        const bool has_start = mj.contains("band_start_Hz") && !mj["band_start_Hz"].is_null();
        const bool has_stop = mj.contains("band_stop_Hz") && !mj["band_stop_Hz"].is_null();
        if (has_start != has_stop)
            return fail(FlowErrorCode::InvalidBand,
                        where + ": give both 'band_start_Hz' and 'band_stop_Hz', or neither");
        if (has_start) {
            if (!mj["band_start_Hz"].is_number() || !mj["band_stop_Hz"].is_number())
                return fail(FlowErrorCode::BadFieldType,
                            where + ": 'band_start_Hz' and 'band_stop_Hz' must be numbers");
            const double start = mj["band_start_Hz"].get<double>();
            const double stop = mj["band_stop_Hz"].get<double>();
            if (!std::isfinite(start) || !std::isfinite(stop) || !(start < stop))
                return fail(FlowErrorCode::InvalidBand,
                            where + ": the band needs a finite start below its stop");
            if (!definition->acceptsBand())
                return fail(FlowErrorCode::InvalidBand,
                            where + ": metric '" + measurement.metric + "' does not take a band");
            measurement.has_band = true;
            measurement.band_start_Hz = start;
            measurement.band_stop_Hz = stop;
        }

        if (mj.contains("snr_bandwidth_Hz") && !mj["snr_bandwidth_Hz"].is_null()) {
            if (!mj["snr_bandwidth_Hz"].is_number())
                return fail(FlowErrorCode::BadFieldType,
                            where + ".snr_bandwidth_Hz must be a number");
            const double bandwidth = mj["snr_bandwidth_Hz"].get<double>();
            if (!std::isfinite(bandwidth) || !(bandwidth > 0.0))
                return fail(FlowErrorCode::InvalidBand,
                            where + ".snr_bandwidth_Hz must be finite and positive");
            if (measurement.metric != "snr_dB" || measurement.has_band)
                return fail(FlowErrorCode::InvalidBand,
                            where + ": 'snr_bandwidth_Hz' is only valid for unbanded 'snr_dB'");
            measurement.has_snr_bandwidth = true;
            measurement.snr_bandwidth_Hz = bandwidth;
        }

        if (mj.contains("source_component") && !mj["source_component"].is_null()) {
            const auto source = checkedJsonInt(mj["source_component"]);
            if (!source)
                return fail(FlowErrorCode::BadFieldType,
                            where + ".source_component must be a representable integer");
            measurement.source_component = *source;
        }
        if (mj.contains("source_port") && !mj["source_port"].is_null()) {
            const auto source_port = checkedJsonInt(mj["source_port"]);
            if (!source_port)
                return fail(FlowErrorCode::BadFieldType,
                            where + ".source_port must be a representable integer");
            if (*source_port < 0)
                return fail(FlowErrorCode::BadFieldType,
                            where + ".source_port must not be negative");
            measurement.source_port = *source_port;
        }
        if (mj.contains("settings") && !mj["settings"].is_null()) {
            if (!mj["settings"].is_object())
                return fail(FlowErrorCode::BadFieldType, where + ".settings must be an object");
            measurement.settings = mj["settings"];
        }
        const std::string context_error = validateMeasurementContext(*definition, measurement);
        if (!context_error.empty())
            return fail(FlowErrorCode::InvalidMeasurement, where + ": " + context_error);

        // Two readings of the same metric at the same point would collide in the
        // row and in the JSON key, silently dropping one.
        for (const auto &existing : out.spec.measure) {
            if (existing.component == measurement.component && existing.port == measurement.port &&
                existing.metric == measurement.metric)
                return fail(FlowErrorCode::DuplicateMeasurement,
                            where + ": duplicate measurement '" + measurement.metric +
                                "' at component " + std::to_string(measurement.component) +
                                " port " + std::to_string(measurement.port));
        }

        out.spec.measure.push_back(std::move(measurement));
        ++index;
    }

    if (root.contains("checks") && !root["checks"].is_null()) {
        if (!root["checks"].is_array())
            return fail(FlowErrorCode::WrongShape, "'checks' must be an array");

        size_t check_index = 0;
        for (const auto &cj : root["checks"]) {
            const std::string where = "checks[" + std::to_string(check_index) + "]";
            if (!cj.is_object())
                return fail(FlowErrorCode::WrongShape, where + " must be an object");
            if (!cj.contains("metric_ref"))
                return fail(FlowErrorCode::WrongShape, where + " is missing 'metric_ref'");
            if (!cj["metric_ref"].is_string())
                return fail(FlowErrorCode::BadFieldType, where + ".metric_ref must be a string");

            Check check;
            check.metric_ref = cj["metric_ref"].get<std::string>();
            const auto read_limit = [&](const char *key, bool &has, double &value) -> bool {
                if (!cj.contains(key) || cj[key].is_null())
                    return true;
                if (!cj[key].is_number())
                    return false;
                value = cj[key].get<double>();
                has = true;
                return std::isfinite(value);
            };
            if (!read_limit("min", check.has_min, check.min))
                return fail(FlowErrorCode::InvalidCheckLimits,
                            where + ".min must be a finite number");
            if (!read_limit("max", check.has_max, check.max))
                return fail(FlowErrorCode::InvalidCheckLimits,
                            where + ".max must be a finite number");
            if (!check.has_min && !check.has_max)
                return fail(FlowErrorCode::InvalidCheckLimits,
                            where + " needs 'min', 'max', or both");
            if (check.has_min && check.has_max && check.min > check.max)
                return fail(FlowErrorCode::InvalidCheckLimits,
                            where + ": 'min' must not exceed 'max'");

            for (const Check &existing : out.spec.checks) {
                if (existing.metric_ref == check.metric_ref)
                    return fail(FlowErrorCode::DuplicateCheckTarget,
                                where + ": duplicate check on '" + check.metric_ref + "'");
            }
            out.spec.checks.push_back(std::move(check));
            ++check_index;
        }
    }

    std::string monte_carlo_error;
    if (!validateMonteCarlo(out.spec, &monte_carlo_error))
        return fail(FlowErrorCode::InvalidMonteCarlo, monte_carlo_error);

    out.ok = true;
    return out;
}

std::vector<FlowError> ValidateFlow(const FlowSpec &spec,
                                    std::span<IComponentEngine *const> components) {
    std::vector<FlowError> issues;

    // The flow-level shape is checked here too, so this pre-flight is the single
    // verdict a caller can trust: an in-memory spec with values and a
    // distribution on one condition, an out-of-range sample count, or a sampled
    // condition without a monte_carlo section must not preview as runnable.
    std::string monte_carlo_error;
    if (!validateMonteCarlo(spec, &monte_carlo_error)) {
        const FlowErrorCode code = monte_carlo_error.find("distribution") != std::string::npos
                                       ? FlowErrorCode::InvalidDistribution
                                       : FlowErrorCode::InvalidMonteCarlo;
        issues.push_back({code, monte_carlo_error});
    }

    std::unordered_map<IComponentEngine *, nlohmann::json> snapshots;
    for (const auto &condition : spec.conditions) {
        IComponentEngine *component = engineById(components, condition.component);
        if (!component) {
            issues.push_back(
                {FlowErrorCode::ComponentNotFound,
                 "condition targets unknown component " + std::to_string(condition.component)});
            continue;
        }
        // Every value, not just the first: otherwise a type mismatch would only
        // surface mid-sweep, after some rows had already been computed. The slot
        // is resolved once and each candidate is then checked arithmetically —
        // no JSON write per value — because this pass also runs once per frame
        // for a panel that uses it as its Run-button pre-flight.
        auto found = snapshots.find(component);
        if (found == snapshots.end())
            found = snapshots.emplace(component, component->conditionSnapshot()).first;
        const nlohmann::json &snapshot = found->second;
        ConditionSlotKind kind = ConditionSlotKind::Float;
        std::string error;
        if (!resolveConditionSlot(snapshot, condition.path, &kind, &error)) {
            issues.push_back({FlowErrorCode::PathNotApplicable, error});
            continue;
        }
        if (condition.sampled()) {
            if (!spec.monte_carlo.enabled) {
                issues.push_back({FlowErrorCode::InvalidMonteCarlo,
                                  "condition on '" + condition.path +
                                      "' uses a distribution but the flow has no 'monte_carlo'"});
                continue;
            }
            std::string distribution_error;
            if (!validateDistribution(condition.distribution, &distribution_error)) {
                issues.push_back({FlowErrorCode::InvalidDistribution,
                                  conditionPathErrorPrefix(condition.path) + distribution_error});
                continue;
            }
            if (kind != ConditionSlotKind::Float) {
                const auto bound_fits = [&](bool has, double bound) {
                    return !has || conditionSlotAccepts(kind, normalizeConditionSample(bound, kind),
                                                        &error);
                };
                if (!bound_fits(condition.distribution.has_min, condition.distribution.min) ||
                    !bound_fits(condition.distribution.has_max, condition.distribution.max)) {
                    issues.push_back({FlowErrorCode::InvalidDistribution,
                                      conditionPathErrorPrefix(condition.path) + error});
                }
            }
            continue;
        }
        for (double value : condition.values) {
            if (!conditionSlotAccepts(kind, value, &error)) {
                issues.push_back({FlowErrorCode::PathNotApplicable,
                                  conditionPathErrorPrefix(condition.path) + error});
                break; // one reason per condition is enough to explain it
            }
        }
    }

    for (const auto &measurement : spec.measure) {
        IComponentEngine *component = engineById(components, measurement.component);
        if (!component) {
            issues.push_back(
                {FlowErrorCode::ComponentNotFound,
                 "measurement targets unknown component " + std::to_string(measurement.component)});
            continue;
        }
        const size_t outputs = component->node().outputs.size();
        if (measurement.port < 0 || static_cast<size_t>(measurement.port) >= outputs) {
            issues.push_back({FlowErrorCode::PortOutOfRange,
                              "component " + std::to_string(measurement.component) +
                                  " has no output port " + std::to_string(measurement.port) + " (" +
                                  std::to_string(outputs) + " output(s))"});
            continue;
        }
        const MetricDefinition *definition = MetricRegistry::instance().find(measurement.metric);
        if (definition == nullptr) {
            issues.push_back(
                {FlowErrorCode::UnknownMetric, "unknown metric '" + measurement.metric + "'"});
            continue;
        }
        if (measurement.has_band) {
            if (!std::isfinite(measurement.band_start_Hz) ||
                !std::isfinite(measurement.band_stop_Hz) ||
                !(measurement.band_start_Hz < measurement.band_stop_Hz)) {
                issues.push_back(
                    {FlowErrorCode::InvalidBand, "measurement of '" + measurement.metric +
                                                     "' needs a finite band start below its stop"});
            } else if (!definition->acceptsBand()) {
                issues.push_back({FlowErrorCode::InvalidBand,
                                  "metric '" + measurement.metric + "' does not take a band"});
            }
        }
        if (measurement.has_snr_bandwidth &&
            (!std::isfinite(measurement.snr_bandwidth_Hz) ||
             !(measurement.snr_bandwidth_Hz > 0.0) || measurement.metric != "snr_dB" ||
             measurement.has_band)) {
            issues.push_back({FlowErrorCode::InvalidBand,
                              "snr_bandwidth_Hz requires a finite positive bandwidth on an "
                              "unbanded 'snr_dB' measurement"});
        }
        const std::string context_error = validateMeasurementContext(*definition, measurement);
        if (!context_error.empty()) {
            issues.push_back({FlowErrorCode::InvalidMeasurement,
                              "measurement of '" + measurement.metric + "': " + context_error});
            continue;
        }
        if (definition->uses_source) {
            IComponentEngine *source = engineById(components, measurement.source_component);
            if (!source) {
                issues.push_back({FlowErrorCode::ComponentNotFound,
                                  "measurement source targets unknown component " +
                                      std::to_string(measurement.source_component)});
                continue;
            }
            const size_t source_outputs = source->node().outputs.size();
            if (measurement.source_port < 0 ||
                static_cast<size_t>(measurement.source_port) >= source_outputs) {
                issues.push_back({FlowErrorCode::PortOutOfRange,
                                  "component " + std::to_string(measurement.source_component) +
                                      " has no output port " +
                                      std::to_string(measurement.source_port) + " (" +
                                      std::to_string(source_outputs) + " output(s))"});
                continue;
            }
            if (measurement.source_component == measurement.component) {
                issues.push_back({FlowErrorCode::InvalidMeasurement,
                                  "measurement source and target are the same component " +
                                      std::to_string(measurement.component)});
            }
        }
    }

    for (const Check &check : spec.checks) {
        const Measurement *target = nullptr;
        for (const Measurement &measurement : spec.measure) {
            if (metricRef(measurement.component, measurement.port, measurement.metric) ==
                check.metric_ref) {
                target = &measurement;
                break;
            }
        }
        if (!target) {
            issues.push_back({FlowErrorCode::UnknownCheckTarget,
                              "check targets unknown measurement '" + check.metric_ref + "'"});
            continue;
        }
        if (!check.has_min && !check.has_max) {
            issues.push_back({FlowErrorCode::InvalidCheckLimits,
                              "check on '" + check.metric_ref + "' needs 'min', 'max', or both"});
            continue;
        }
        if ((check.has_min && !std::isfinite(check.min)) ||
            (check.has_max && !std::isfinite(check.max))) {
            issues.push_back({FlowErrorCode::InvalidCheckLimits,
                              "check on '" + check.metric_ref + "' needs finite limits"});
            continue;
        }
        if (check.has_min && check.has_max && check.min > check.max) {
            issues.push_back({FlowErrorCode::InvalidCheckLimits,
                              "check on '" + check.metric_ref + "': 'min' must not exceed 'max'"});
            continue;
        }
        bool duplicate = false;
        for (const Check &other : spec.checks) {
            if (&other == &check)
                break;
            if (other.metric_ref == check.metric_ref) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            issues.push_back({FlowErrorCode::DuplicateCheckTarget,
                              "duplicate check on '" + check.metric_ref + "'"});
        }
    }

    return issues;
}

PreparedFlow::PreparedFlow(const FlowSpec &spec, std::span<IComponentEngine *const> components,
                           const NodeGraphEngine &graph)
    : m_spec(spec), m_components(components), m_graph(graph) {
    // 1. Reject a cyclic circuit. topologicalOrder() appends the nodes it could
    //    not order and still returns a full-length vector, so the cycle has to be
    //    detected from the link order itself; otherwise a flow would silently
    //    produce order-dependent numbers. The order is kept for every row.
    m_order = graph.topologicalOrder();
    {
        std::unordered_map<int, size_t> position;
        position.reserve(m_order.size());
        for (size_t i = 0; i < m_order.size(); ++i)
            position[m_order[i]] = i;

        for (const GraphLink &link : graph.links()) {
            const int from = graph.nodeIdForPin(link.start_pin_id);
            const int to = graph.nodeIdForPin(link.end_pin_id);
            const auto from_it = position.find(from);
            const auto to_it = position.find(to);
            if (from_it == position.end() || to_it == position.end())
                continue;
            if (from_it->second >= to_it->second) {
                m_failed = true;
                m_error = {FlowErrorCode::CyclicGraph,
                           "circuit has a cycle: node " + std::to_string(from) +
                               " is not ordered before node " + std::to_string(to)};
                return;
            }
        }
    }

    // 2. Freeze one baseline snapshot per targeted component. Every row patches a
    //    clone of it, so a row never depends on the previous row's state.
    for (const auto &condition : spec.conditions) {
        bool seen = false;
        for (const auto &baseline : m_baselines) {
            if (baseline.first == condition.component) {
                seen = true;
                break;
            }
        }
        if (seen)
            continue;
        IComponentEngine *engine = engineById(components, condition.component);
        m_baselines.emplace_back(condition.component, engine->conditionSnapshot());
        // In-memory file data per baseline, parallel to `m_baselines`. deserialize() reloads
        // files from disk, so every row and rollback reinstates this instead.
        m_pinned_files.push_back(engine->captureFileBackedState());
    }

    // 3. Resolve each condition's slot once so a sampled value can be rounded into
    //    an integer or unsigned field before applyConditionValue() sees it.
    m_slot_kinds.assign(spec.conditions.size(), ConditionSlotKind::Float);
    for (size_t c = 0; c < spec.conditions.size(); ++c) {
        const Condition &condition = spec.conditions[c];
        for (const auto &baseline : m_baselines) {
            if (baseline.first != condition.component)
                continue;
            std::string error;
            if (!resolveConditionSlot(baseline.second, condition.path, &m_slot_kinds[c], &error)) {
                m_failed = true;
                m_error = {FlowErrorCode::PathNotApplicable, error};
                return;
            }
            break;
        }
    }
}

std::string PreparedFlow::restoreBaselines() {
    std::string rollback_error;
    for (size_t b = 0; b < m_baselines.size(); ++b) {
        const auto &baseline = m_baselines[b];
        try {
            IComponentEngine *engine = engineById(m_components, baseline.first);
            engine->deserialize(baseline.second);
            if (m_pinned_files[b])
                engine->restoreFileBackedState(*m_pinned_files[b]);
        } catch (const std::exception &e) {
            if (!rollback_error.empty())
                rollback_error += "; ";
            rollback_error += "component " + std::to_string(baseline.first) + ": " + e.what();
        } catch (...) {
            if (!rollback_error.empty())
                rollback_error += "; ";
            rollback_error += "component " + std::to_string(baseline.first) + ": unknown exception";
        }
    }
    rewireComponentInputs(m_components, m_graph);
    return rollback_error;
}

bool PreparedFlow::runRow(const FlowRowPlan &planned, FlowRow *out, FlowError *error) {
    const FlowSpec &spec = m_spec;
    FlowRow row;
    row.sample = planned.sample;
    const size_t n_conditions = spec.conditions.size();
    row.conditions.reserve(n_conditions);
    row.metrics.reserve(spec.measure.size());

    const auto rowFailure = [&](FlowErrorCode code, std::string message) {
        *error = {code, std::move(message)};
        return false;
    };

    std::vector<nlohmann::json> working;
    working.reserve(m_baselines.size());
    for (const auto &baseline : m_baselines)
        working.push_back(baseline.second);

    for (size_t c = 0; c < n_conditions; ++c) {
        const Condition &condition = spec.conditions[c];
        const double value = planned.values[c];
        for (size_t b = 0; b < m_baselines.size(); ++b) {
            if (m_baselines[b].first != condition.component)
                continue;
            std::string apply_error;
            if (!applyConditionValue(working[b], condition.path, value, &apply_error))
                return rowFailure(FlowErrorCode::PathNotApplicable, apply_error);
        }
        row.conditions.push_back({condition.component, condition.path, value});
    }
    for (size_t b = 0; b < m_baselines.size(); ++b) {
        IComponentEngine *engine = engineById(m_components, m_baselines[b].first);
        try {
            engine->deserialize(working[b]);
            if (m_pinned_files[b])
                engine->restoreFileBackedState(*m_pinned_files[b]);
        } catch (const std::exception &e) {
            const std::string rollback_error = restoreBaselines();
            std::string message = "failed to deserialize component " +
                                  std::to_string(m_baselines[b].first) + ": " + e.what();
            if (!rollback_error.empty())
                message += " (rollback failed: " + rollback_error + ")";
            return rowFailure(FlowErrorCode::DeserializeFailed, message);
        } catch (...) {
            const std::string rollback_error = restoreBaselines();
            std::string message = "failed to deserialize component " +
                                  std::to_string(m_baselines[b].first) + ": unknown exception";
            if (!rollback_error.empty())
                message += " (rollback failed: " + rollback_error + ")";
            return rowFailure(FlowErrorCode::DeserializeFailed, message);
        }

        // Deserialization can clamp or quantize a requested value. Read the
        // canonical state back so the row and its exports describe what ran.
        nlohmann::json applied;
        try {
            applied = engine->serialize();
        } catch (const std::exception &e) {
            const std::string rollback_error = restoreBaselines();
            std::string message = "failed to serialize applied state for component " +
                                  std::to_string(m_baselines[b].first) + ": " + e.what();
            if (!rollback_error.empty())
                message += " (rollback failed: " + rollback_error + ")";
            return rowFailure(FlowErrorCode::SerializeFailed, message);
        } catch (...) {
            const std::string rollback_error = restoreBaselines();
            std::string message = "failed to serialize applied state for component " +
                                  std::to_string(m_baselines[b].first) + ": unknown exception";
            if (!rollback_error.empty())
                message += " (rollback failed: " + rollback_error + ")";
            return rowFailure(FlowErrorCode::SerializeFailed, message);
        }
        for (size_t c = 0; c < n_conditions; ++c) {
            const Condition &condition = spec.conditions[c];
            if (condition.component != m_baselines[b].first)
                continue;

            double applied_value = 0.0;
            std::string error_text;
            if (!readConditionValue(applied, condition.path, applied_value, &error_text)) {
                const std::string rollback_error = restoreBaselines();
                std::string message = "failed to read applied condition for component " +
                                      std::to_string(m_baselines[b].first) + ": " + error_text;
                if (!rollback_error.empty())
                    message += " (rollback failed: " + rollback_error + ")";
                return rowFailure(FlowErrorCode::PathNotApplicable, message);
            }
            row.conditions[c].value = applied_value;
        }
    }

    // Mirrors RfSimulatorApp::rewireInputs() by calling the very same
    // function, so the harness and the GUI can never disagree about a
    // circuit's wiring.
    rewireComponentInputs(m_components, m_graph);

    for (int node_id : m_order) {
        for (auto *component : m_components) {
            if (component && component->graphNodeId() == node_id) {
                component->update(0.0);
                break;
            }
        }
    }

    for (const auto &measurement : spec.measure) {
        IComponentEngine *component = engineById(m_components, measurement.component);
        const Spectrum &output = component->node().outputs[static_cast<size_t>(measurement.port)];
        const MetricDefinition *definition = MetricRegistry::instance().find(measurement.metric);
        std::string context_reason;
        double measured = 0.0;
        if (definition->isContextual()) {
            MetricContext context{output, measurement, m_graph, m_components, &context_reason};
            measured = definition->compute_context(context);
        } else {
            measured = measurement.has_snr_bandwidth
                           ? definition->compute_snr_bandwidth(output, measurement.snr_bandwidth_Hz)
                           : (measurement.has_band
                                  ? definition->compute_band(output, measurement.band_start_Hz,
                                                             measurement.band_stop_Hz)
                                  : definition->compute(output));
        }

        MetricSample sample;
        sample.name = measurement.metric;
        sample.component = measurement.component;
        sample.port = measurement.port;
        sample.unit = definition->unit;
        if (measurement.has_snr_bandwidth) {
            sample.snr_bandwidth_Hz = measurement.snr_bandwidth_Hz;
            sample.snr_basis = "peak_tone_centered_band";
        }
        sample.value = measured;
        sample.valid = !std::isnan(measured);
        if (!sample.valid) {
            if (!context_reason.empty())
                sample.unavailable_reason = std::move(context_reason);
            else
                sample.unavailable_reason = component->unavailableTransferReason();
        }
        if (!sample.valid && sample.unavailable_reason.empty() &&
            measurement.metric == "peak_to_noise_dB" && measurement.has_band) {
            const rf_power::Band band{true, measurement.band_start_Hz, measurement.band_stop_Hz};
            const rf_power::BandPower power = rf_power::bandPower(output, band);
            if (power.valid && !power.has_tone)
                sample.unavailable_reason =
                    "No tone in the selected band; peak-to-noise requires an in-band tone.";
        }
        row.metrics.push_back(std::move(sample));
    }

    // Checks read the row's own samples, so a check and the exported metric
    // can never disagree about the value they judge.
    for (const Check &check : spec.checks) {
        const MetricSample *sample = nullptr;
        for (const MetricSample &candidate : row.metrics) {
            if (metricRef(candidate.component, candidate.port, candidate.name) ==
                check.metric_ref) {
                sample = &candidate;
                break;
            }
        }
        if (!sample)
            continue; // ValidateFlow() already refused an unknown target
        row.checks.push_back(evaluateCheck(check, *sample));
    }

    *out = std::move(row);
    return true;
}

FlowResult RunFlow(const FlowSpec &spec, std::span<IComponentEngine *const> components,
                   const NodeGraphEngine &graph) {
    // 1. Resolve every reference before the first run, so a fatal error still
    //    yields zero rows and a partial experiment can never look complete. This
    //    is the very pass an attached UI pre-flight runs, so a panel can never
    //    disagree with the harness about whether a flow applies; the first issue
    //    is the one reported, because a fatal flow error carries a single code.
    {
        const std::vector<FlowError> issues = ValidateFlow(spec, components);
        if (!issues.empty())
            return fail(spec, issues.front().code, issues.front().message);
    }

    // 2. Cycle check, baselines and slot kinds are captured once for the whole run.
    PreparedFlow prepared(spec, components, graph);
    if (!prepared.ok())
        return fail(spec, prepared.error().code, prepared.error().message);

    std::vector<FlowRowPlan> plan;
    std::string plan_error;
    if (!buildFlowRows(spec, prepared.slotKinds(), &plan, &plan_error))
        return fail(spec, FlowErrorCode::InvalidMonteCarlo, plan_error);

    FlowResult result;
    result.name = spec.name;
    result.monte_carlo = spec.monte_carlo;
    for (const FlowRowPlan &planned : plan) {
        FlowRow row;
        FlowError row_error;
        if (!prepared.runRow(planned, &row, &row_error))
            return fail(spec, row_error.code, row_error.message);
        result.rows.push_back(std::move(row));
    }

    result.ok = true;
    return result;
}
