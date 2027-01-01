#include "agent_args.h"
#include "agent_tools.h"
#include "receiver_requirements.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_budget_mismatch.h"
#include "rf_budget_stage.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;

[[noreturn]] void fail(AgentError error) { throw AgentArgumentError(std::move(error)); }

AgentToolResult internalError(const AgentApi &api, std::string message) {
    return agentErrorResult(AgentError{AgentErrorCode::Internal, std::move(message)}, api.epoch());
}

AgentToolResult notFound(const AgentApi &api, std::string message) {
    return agentErrorResult(AgentError{AgentErrorCode::NotFound, std::move(message)}, api.epoch());
}

AgentToolResult noMeasurement(const AgentApi &api, std::string reason, std::string message) {
    AgentError error{AgentErrorCode::NoMeasurement, std::move(message)};
    error.details = {{"reason", std::move(reason)}};
    return agentErrorResult(error, api.epoch());
}

// Unknown top-level argument keys, matching the schema's additionalProperties.
void checkArgumentKeys(const OrderedJson &arguments) {
    if (!arguments.is_object())
        invalidAgentArgument("/", "expected an object");
    checkMemberKeys(arguments, "", {"epoch", "revision", "budget"});
}

// Walks every nested budget member, so a misspelled key is refused with its full path instead of
// being dropped. Params and per-stage overrides are free-form and stay unvisited.
void checkBudgetKeys(const OrderedJson &budget) {
    checkMemberKeys(budget, "/budget",
                    {"format", "point_count", "stages", "outputs", "modes", "blockers"});

    const auto stages = budget.find("stages");
    if (stages != budget.end() && stages->is_array()) {
        for (std::size_t index = 0; index < stages->size(); ++index) {
            const OrderedJson &stage = (*stages)[index];
            if (!stage.is_object())
                continue;
            const std::string path = "/budget/stages/" + std::to_string(index);
            checkMemberKeys(stage, path,
                            {"name", "type", "source", "part_number", "params", "inputs"});
            const auto inputs = stage.find("inputs");
            if (inputs == stage.end() || !inputs->is_array())
                continue;
            for (std::size_t input = 0; input < inputs->size(); ++input) {
                const OrderedJson &feed = (*inputs)[input];
                if (!feed.is_object())
                    continue;
                checkMemberKeys(feed, path + "/inputs/" + std::to_string(input),
                                {"from", "stage", "port"});
            }
        }
    }

    const auto outputs = budget.find("outputs");
    if (outputs != budget.end() && outputs->is_array()) {
        for (std::size_t index = 0; index < outputs->size(); ++index) {
            const OrderedJson &output = (*outputs)[index];
            if (!output.is_object())
                continue;
            checkMemberKeys(output, "/budget/outputs/" + std::to_string(index),
                            {"name", "stage", "port"});
        }
    }

    const auto blockers = budget.find("blockers");
    if (blockers != budget.end() && blockers->is_array()) {
        for (std::size_t index = 0; index < blockers->size(); ++index) {
            const OrderedJson &blocker = (*blockers)[index];
            if (!blocker.is_object())
                continue;
            checkMemberKeys(blocker, "/budget/blockers/" + std::to_string(index),
                            {"offset_Hz", "level_dBm"});
        }
    }

    const auto modes = budget.find("modes");
    if (modes == budget.end() || !modes->is_array())
        return;
    for (std::size_t index = 0; index < modes->size(); ++index) {
        const OrderedJson &mode = (*modes)[index];
        if (!mode.is_object())
            continue;
        const std::string path = "/budget/modes/" + std::to_string(index);
        checkMemberKeys(mode, path, {"mode_id", "overrides"});
        const auto overrides = mode.find("overrides");
        if (overrides == mode.end() || !overrides->is_object())
            continue;
        // Stage names and their param keys are open: the model owns their validation.
    }
}

std::string_view requirementStatusName(ReceiverRequirementStatus status) {
    switch (status) {
    case ReceiverRequirementStatus::NotConfigured:
        return "not_configured";
    case ReceiverRequirementStatus::InvalidConfiguration:
        return "invalid_configuration";
    case ReceiverRequirementStatus::Incomplete:
        return "incomplete";
    case ReceiverRequirementStatus::Pass:
        return "pass";
    case ReceiverRequirementStatus::Fail:
        return "fail";
    }
    return "incomplete";
}

std::string_view modeStatusName(RfBudgetModeStatus status) {
    switch (status) {
    case RfBudgetModeStatus::Budgeted:
        return "budgeted";
    case RfBudgetModeStatus::NotBudgeted:
        return "not_budgeted";
    case RfBudgetModeStatus::NotConfigured:
        return "not_configured";
    }
    return "not_budgeted";
}

// Budget results keep ±infinity as a real value. JSON has no infinity literal, so the protocol
// writes them as strings; NaN still marks a point with no value. Other tools keep the shared
// agentNumber() contract, where every non-finite value reads as null.
Json budgetNumber(double value) {
    if (std::isnan(value))
        return Json(nullptr);
    if (std::isinf(value))
        return value > 0.0 ? Json("Infinity") : Json("-Infinity");
    return Json(value);
}

Json metricJson(const ReceiverMetricEvaluation &metric) {
    return {{"status", std::string(requirementStatusName(metric.status))},
            {"min", metric.observed_min ? budgetNumber(*metric.observed_min) : Json(nullptr)},
            {"max", metric.observed_max ? budgetNumber(*metric.observed_max) : Json(nullptr)}};
}

Json verdictJson(const ReceiverRequirementsEvaluation &verdict) {
    return {{"overall", std::string(requirementStatusName(verdict.overall))},
            {"gain", metricJson(verdict.gain)},
            {"noise_figure", metricJson(verdict.noise_figure)},
            {"output_power", metricJson(verdict.output_power)},
            {"iip3", metricJson(verdict.iip3)},
            {"p1db", metricJson(verdict.p1db)},
            {"snr", metricJson(verdict.snr)},
            {"oob_suppression", metricJson(verdict.oob_suppression)}};
}

Json reasonsJson(const RfBudgetReasonTable &reasons) {
    Json result = Json::array();
    for (const std::string &reason : reasons.all())
        result.push_back(reason);
    return result;
}

Json seriesJson(const RfBudgetSeries &series, std::size_t start, std::size_t count) {
    Json values = Json::array();
    Json reasons = Json::array();
    for (std::size_t index = start; index < start + count; ++index) {
        values.push_back(budgetNumber(series.values[index]));
        reasons.push_back(series.reasons[index]);
    }
    return {{"values", std::move(values)}, {"reasons", std::move(reasons)}};
}

Json figureRangeJson(const RfBudgetFigureRange &range) {
    return {{"min", range.minimum ? budgetNumber(*range.minimum) : Json(nullptr)},
            {"max", range.maximum ? budgetNumber(*range.maximum) : Json(nullptr)}};
}

Json figuresJson(const RfBudgetOutputFigures &figures) {
    return {{"noise_floor_dbm", figureRangeJson(figures.noise_floor_dBm)},
            {"mds_dbm", figureRangeJson(figures.mds_dBm)},
            {"sfdr_db", figureRangeJson(figures.sfdr_dB)},
            {"dr2_db", figureRangeJson(figures.dr2_dB)},
            {"dr3_db", figureRangeJson(figures.dr3_dB)},
            {"oip3_out_dbm", figureRangeJson(figures.oip3_out_dBm)},
            {"p1db_out_dbm", figureRangeJson(figures.p1db_out_dBm)},
            {"phase_noise_snr_db", figureRangeJson(figures.phase_noise_snr_dB)},
            {"reciprocal_mixing_floor_dbm", figureRangeJson(figures.reciprocal_mixing_floor_dBm)},
            {"eirp_dbm", figureRangeJson(figures.eirp_dBm)},
            {"gain_ripple_db",
             figures.gain_ripple_dB ? budgetNumber(*figures.gain_ripple_dB) : Json(nullptr)}};
}

const ReceiverRequirementsConfig *findModeConfig(const ReceiverRequirementsSet &requirements,
                                                 std::uint32_t mode_id) {
    for (const ReceiverRequirementsMode &mode : requirements.modes) {
        if (mode.id == mode_id)
            return mode.config ? &*mode.config : nullptr;
    }
    return nullptr;
}

Json stagesJson(const std::vector<RfBudgetStageResult> &stages, std::size_t start,
                std::size_t count) {
    // The analytic phase-noise fields are optional in the stage schema: emitting them only when
    // the path carries a profile keeps profile-free cascades within the protocol size cap.
    const bool any_phase_noise =
        std::any_of(stages.begin(), stages.end(),
                    [](const RfBudgetStageResult &stage) { return stage.has_phase_noise_profile; });
    Json result = Json::array();
    for (const RfBudgetStageResult &stage : stages) {
        Json entry{
            {"stage", stage.stage},
            {"input_port", stage.input_port},
            {"output_port", stage.output_port},
            {"plane", stage.plane},
            {"is_mixer", stage.is_mixer},
            {"lo_freq_hz", stage.lo_freq_Hz},
            {"image_rejection_db", stage.image_rejection_dB},
            {"sideband", stage.sideband == 0 ? "low" : "high"},
            {"spur_mode", stage.spur_mode},
            {"spur_order_limit", stage.spur_order_limit},
            {"lo_if_isolation_db", stage.lo_if_isolation_dB},
            {"rf_if_isolation_db", stage.rf_if_isolation_dB},
            {"spur_report_available", stage.spur_report_available},
            {"has_in_band_spur", stage.has_in_band_spur},
            {"in_band_spur_count", stage.in_band_spur_count},
            {"first_spur_order", stage.first_spur_order},
            {"first_spur_lo_multiple", stage.first_spur_lo_multiple},
            {"first_spur_rf_multiple", stage.first_spur_rf_multiple},
            {"first_spur_rf_hz", budgetNumber(stage.first_spur_rf_Hz)},
            {"first_spur_if_hz", budgetNumber(stage.first_spur_if_Hz)},
            {"first_spur_kind",
             stage.first_spur_kind.empty() ? Json(nullptr) : Json(stage.first_spur_kind)},
            {"spur_summary", stage.spur_summary.empty() ? Json(nullptr) : Json(stage.spur_summary)},
            {"gain_db", seriesJson(stage.gain_dB, start, count)},
            {"nf_db", seriesJson(stage.nf_dB, start, count)},
            {"input_frequency_hz", seriesJson(stage.input_frequency_Hz, start, count)},
            {"image_frequency_hz", seriesJson(stage.image_frequency_Hz, start, count)},
            {"image_noise_db", seriesJson(stage.image_noise_dB, start, count)},
            {"is_adc", stage.is_adc},
            {"nyquist_zone", seriesJson(stage.nyquist_zone, start, count)},
            {"adc_output_frequency_hz", seriesJson(stage.adc_output_frequency_Hz, start, count)},
            {"spectral_inversion", seriesJson(stage.spectral_inversion, start, count)},
            {"alias_collision", seriesJson(stage.alias_collision, start, count)},
            {"fold_noise_db", seriesJson(stage.fold_noise_dB, start, count)},
            {"oip3_dbm", seriesJson(stage.oip3_dBm, start, count)},
            {"oip2_dbm", seriesJson(stage.oip2_dBm, start, count)},
            {"is_antenna", stage.is_antenna},
            {"eirp_dbm", seriesJson(stage.eirp_dBm, start, count)},
            {"cumulative_gain_db", seriesJson(stage.cumulative_gain_dB, start, count)},
            {"cumulative_nf_db", seriesJson(stage.cumulative_nf_dB, start, count)},
            {"cumulative_iip3_dbm", seriesJson(stage.cumulative_iip3_dBm, start, count)},
            {"cumulative_iip2_dbm", seriesJson(stage.cumulative_iip2_dBm, start, count)},
            {"level_dbm", seriesJson(stage.level_dBm, start, count)},
            {"nf_share_percent", seriesJson(stage.nf_share_percent, start, count)},
            {"p1db_headroom_db", seriesJson(stage.p1db_headroom_dB, start, count)},
            {"noise_floor_dbm", seriesJson(stage.noise_floor_dBm, start, count)},
            {"mds_dbm", seriesJson(stage.mds_dBm, start, count)},
            {"sfdr_db", seriesJson(stage.sfdr_dB, start, count)},
            {"dr2_db", seriesJson(stage.dr2_dB, start, count)},
            {"dr3_db", seriesJson(stage.dr3_dB, start, count)},
            {"oip3_out_dbm", seriesJson(stage.oip3_out_dBm, start, count)},
            {"p1db_out_dbm", seriesJson(stage.p1db_out_dBm, start, count)},
        };
        if (any_phase_noise) {
            entry["has_phase_noise_profile"] = stage.has_phase_noise_profile;
            entry["phase_noise_snr_db"] = seriesJson(stage.phase_noise_snr_dB, start, count);
            entry["reciprocal_mixing_floor_dbm"] =
                seriesJson(stage.reciprocal_mixing_floor_dBm, start, count);
        }
        result.push_back(std::move(entry));
    }
    return result;
}

// The success shape shared by all three tools.
AgentToolResult budgetResult(std::uint64_t epoch, std::uint64_t revision, bool dirty,
                             const RfBudget &budget, const ReceiverRequirementsSet &requirements,
                             const ComponentLibrary &library) {
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);

    Json modes = Json::array();
    for (const RfBudgetModeResult &mode : evaluation.modes) {
        const ReceiverRequirementsConfig *config = findModeConfig(requirements, mode.mode_id);
        Json outputs = Json::array();
        for (const RfBudgetCascade &cascade : mode.cascades) {
            Json figures = Json(nullptr);
            if (config)
                figures = figuresJson(summarizeRfBudgetFigures(cascade, *config));
            outputs.push_back({{"output", cascade.output},
                               {"verdict", verdictJson(cascade.verdict)},
                               {"figures", std::move(figures)}});
        }
        Json unreached = Json::array();
        for (const RfBudgetUnreachedOutput &entry : mode.unreached)
            unreached.push_back({{"output", entry.output}, {"reason", entry.reason}});
        modes.push_back({{"mode_id", mode.mode_id},
                         {"name", mode.mode_name},
                         {"status", std::string(modeStatusName(mode.status))},
                         {"outputs", std::move(outputs)},
                         {"unreached", std::move(unreached)}});
    }

    Json orphaned = Json::array();
    for (const std::uint32_t id : evaluation.orphaned_mode_ids)
        orphaned.push_back(id);

    AgentToolResult result;
    result.structured =
        Json{{"epoch", epoch},
             {"revision", revision},
             {"dirty", dirty},
             {"budget",
              budget.invalid_reason.empty() ? rfBudgetToJson(budget) : rfBudgetToJson(RfBudget{})},
             {"invalid_reason",
              budget.invalid_reason.empty() ? Json(nullptr) : Json(budget.invalid_reason)},
             {"not_evaluated_reason", evaluation.not_evaluated_reason.empty()
                                          ? Json(nullptr)
                                          : Json(evaluation.not_evaluated_reason)},
             {"modes", std::move(modes)},
             {"orphaned_mode_ids", std::move(orphaned)}};
    return result;
}

const RfBudgetModeResult *findMode(const RfBudgetEvaluation &evaluation, std::uint32_t mode_id) {
    for (const RfBudgetModeResult &mode : evaluation.modes) {
        if (mode.mode_id == mode_id)
            return &mode;
    }
    return nullptr;
}

const RfBudgetCascade *findCascade(const RfBudgetModeResult &mode, std::string_view output) {
    for (const RfBudgetCascade &cascade : mode.cascades) {
        if (cascade.output == output)
            return &cascade;
    }
    return nullptr;
}

const RfBudgetUnreachedOutput *findUnreached(const RfBudgetModeResult &mode,
                                             std::string_view output) {
    for (const RfBudgetUnreachedOutput &entry : mode.unreached) {
        if (entry.output == output)
            return &entry;
    }
    return nullptr;
}

bool hasOutput(const RfBudget &budget, std::string_view output) {
    return std::any_of(budget.outputs.begin(), budget.outputs.end(),
                       [&](const RfBudgetOutput &entry) { return entry.name == output; });
}

} // namespace

AgentToolResult executeBudgetGetTool(const AgentApi &api, const AgentCall &call) {
    // budget_get takes no arguments; AgentArgs rejects an object carrying any.
    AgentArgs args(call.arguments, {});
    const std::optional<RfBudget> budget = api.m_context.host.rfBudget();
    if (!budget)
        return internalError(api, "the RF budget is unavailable");
    const std::optional<ReceiverRequirementsSet> requirements =
        api.m_context.host.receiverRequirements();
    if (!requirements)
        return internalError(api, "receiver requirements are unavailable");
    return budgetResult(api.epoch(), api.m_context.commands.revision(),
                        api.m_context.commands.isDirty(), *budget, *requirements,
                        api.m_context.library);
}

AgentToolResult executeBudgetCascadeTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args(call.arguments, {"mode_id", "output", "start_index", "count"});
    const int mode_id = args.requiredInt("mode_id");
    const auto output_it = call.arguments.find("output");
    if (output_it == call.arguments.end())
        invalidAgentArgument("/output", "required field is missing");
    if (!output_it->is_string())
        invalidAgentArgument("/output", "expected a string");
    const std::string output = output_it->get<std::string>();
    const int start_index = args.optionalInt("start_index", 0, 0, std::numeric_limits<int>::max());
    const int count = args.optionalInt("count", 50, 1, 50);

    const std::optional<RfBudget> budget = api.m_context.host.rfBudget();
    if (!budget)
        return internalError(api, "the RF budget is unavailable");
    const std::optional<ReceiverRequirementsSet> requirements =
        api.m_context.host.receiverRequirements();
    if (!requirements)
        return internalError(api, "receiver requirements are unavailable");

    const std::uint32_t id = static_cast<std::uint32_t>(mode_id);
    const RfBudgetEvaluation evaluation =
        evaluateRfBudget(*budget, *requirements, api.m_context.library, id);
    if (!evaluation.not_evaluated_reason.empty())
        return noMeasurement(api, "NOT_EVALUATED", evaluation.not_evaluated_reason);
    const RfBudgetModeResult *mode = findMode(evaluation, id);
    if (!mode)
        return notFound(api,
                        "mode " + std::to_string(mode_id) + " is not in the receiver requirements");
    if (mode->status != RfBudgetModeStatus::Budgeted) {
        const std::string message =
            mode->status == RfBudgetModeStatus::NotBudgeted
                ? "mode '" + mode->mode_name + "' has no budget record"
                : "mode '" + mode->mode_name + "' has no receiver requirements";
        return noMeasurement(api,
                             mode->status == RfBudgetModeStatus::NotBudgeted ? "NOT_BUDGETED"
                                                                             : "NOT_CONFIGURED",
                             message);
    }

    const RfBudgetCascade *cascade = findCascade(*mode, output);
    if (!cascade) {
        if (!hasOutput(*budget, output))
            return notFound(api, "no output named '" + output + "'");
        const RfBudgetUnreachedOutput *unreached = findUnreached(*mode, output);
        return noMeasurement(api, "NOT_REACHED",
                             unreached ? unreached->reason
                                       : "output '" + output + "' is not reached in this mode");
    }

    const int point_count = static_cast<int>(cascade->frequencies_Hz.size());
    if (start_index >= point_count)
        invalidAgentArgument("/start_index", "expected a start index inside the measured points");
    const std::size_t begin = static_cast<std::size_t>(start_index);
    const std::size_t page = std::min<std::size_t>(static_cast<std::size_t>(count),
                                                   cascade->frequencies_Hz.size() - begin);

    Json frequencies = Json::array();
    for (std::size_t index = begin; index < begin + page; ++index)
        frequencies.push_back(agentNumber(cascade->frequencies_Hz[index]));

    AgentToolResult result;
    result.structured =
        Json{{"epoch", api.epoch()},
             {"mode_id", mode->mode_id},
             {"mode_name", mode->mode_name},
             {"output", cascade->output},
             {"point_count", point_count},
             {"start_index", start_index},
             {"next_index",
              begin + page < cascade->frequencies_Hz.size() ? Json(begin + page) : Json(nullptr)},
             {"frequencies_Hz", std::move(frequencies)},
             {"reasons", reasonsJson(evaluation.reasons)},
             {"stages", stagesJson(cascade->stages, begin, page)},
             {"warnings", cascade->warnings},
             {"verdict", verdictJson(cascade->verdict)}};
    return result;
}

AgentToolResult executeBudgetMismatchTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args(call.arguments, {"mode_id", "output", "source_resistance_ohm",
                                    "source_reactance_ohm", "start_index", "count"});
    const int mode_id = args.requiredInt("mode_id");
    const auto output_it = call.arguments.find("output");
    if (output_it == call.arguments.end())
        invalidAgentArgument("/output", "required field is missing");
    if (!output_it->is_string())
        invalidAgentArgument("/output", "expected a string");
    const std::string output = output_it->get<std::string>();
    const auto finite_argument = [&](const char *key, double fallback, double minimum,
                                     double maximum) {
        const auto found = call.arguments.find(key);
        if (found == call.arguments.end() || found->is_null())
            return fallback;
        if (!found->is_number())
            invalidAgentArgument(std::string("/") + key, "expected a number");
        const double value = found->get<double>();
        if (!std::isfinite(value) || value < minimum || value > maximum)
            invalidAgentArgument(std::string("/") + key, "expected a finite number from " +
                                                             std::to_string(minimum) + " to " +
                                                             std::to_string(maximum));
        return value;
    };
    RfBudgetMismatchOptions options;
    options.source_resistance_ohm =
        finite_argument("source_resistance_ohm", options.source_resistance_ohm, 0.1, 1.0e6);
    options.source_reactance_ohm =
        finite_argument("source_reactance_ohm", options.source_reactance_ohm, -1.0e6, 1.0e6);
    const int start_index = args.optionalInt("start_index", 0, 0, std::numeric_limits<int>::max());
    const int count = args.optionalInt("count", 50, 1, 50);

    const std::optional<RfBudget> budget = api.m_context.host.rfBudget();
    if (!budget)
        return internalError(api, "the RF budget is unavailable");
    const std::optional<ReceiverRequirementsSet> requirements =
        api.m_context.host.receiverRequirements();
    if (!requirements)
        return internalError(api, "receiver requirements are unavailable");

    const std::uint32_t id = static_cast<std::uint32_t>(mode_id);
    const RfBudgetEvaluation evaluation =
        evaluateRfBudget(*budget, *requirements, api.m_context.library, id);
    if (!evaluation.not_evaluated_reason.empty())
        return noMeasurement(api, "NOT_EVALUATED", evaluation.not_evaluated_reason);
    const RfBudgetModeResult *mode = findMode(evaluation, id);
    if (!mode)
        return notFound(api,
                        "mode " + std::to_string(mode_id) + " is not in the receiver requirements");
    if (mode->status != RfBudgetModeStatus::Budgeted) {
        const std::string message =
            mode->status == RfBudgetModeStatus::NotBudgeted
                ? "mode '" + mode->mode_name + "' has no budget record"
                : "mode '" + mode->mode_name + "' has no receiver requirements";
        return noMeasurement(api,
                             mode->status == RfBudgetModeStatus::NotBudgeted ? "NOT_BUDGETED"
                                                                             : "NOT_CONFIGURED",
                             message);
    }
    const RfBudgetCascade *cascade = findCascade(*mode, output);
    if (!cascade) {
        if (!hasOutput(*budget, output))
            return notFound(api, "no output named '" + output + "'");
        const RfBudgetUnreachedOutput *unreached = findUnreached(*mode, output);
        return noMeasurement(api, "NOT_REACHED",
                             unreached ? unreached->reason
                                       : "output '" + output + "' is not reached in this mode");
    }
    const RfBudgetMismatchResult result = analyzeRfBudgetMismatch(
        *budget, *cascade, evaluation.reasons, api.m_context.library, options);
    if (!result.available)
        return noMeasurement(api, "NOT_EVALUATED", result.unavailable_reason);

    const int point_count = static_cast<int>(result.cascade.points.size());
    if (start_index >= point_count)
        invalidAgentArgument("/start_index", "expected a start index inside the measured points");
    const std::size_t begin = static_cast<std::size_t>(start_index);
    const std::size_t page = std::min<std::size_t>(static_cast<std::size_t>(count),
                                                   result.cascade.points.size() - begin);
    Json frequencies = Json::array();
    Json points = Json::array();
    for (std::size_t index = begin; index < begin + page; ++index) {
        const mismatch_analysis::PointResult &point = result.cascade.points[index];
        frequencies.push_back(result.cascade.frequencies_Hz[index]);
        points.push_back(
            Json{{"frequency_Hz", result.cascade.frequencies_Hz[index]},
                 {"transducer_gain_db", budgetNumber(point.transducer_gain_dB)},
                 {"available_gain_db", budgetNumber(point.available_gain_dB)},
                 {"mismatch_loss_db", budgetNumber(point.mismatch_loss_dB)},
                 {"forward_gain_sum_db", budgetNumber(point.forward_gain_sum_dB)},
                 {"interstage_mismatch_db", budgetNumber(point.interstage_mismatch_dB)},
                 {"input_return_loss_db", budgetNumber(point.input_return_loss_dB)},
                 {"output_return_loss_db", budgetNumber(point.output_return_loss_dB)},
                 {"input_vswr", budgetNumber(point.input_vswr)},
                 {"output_vswr", budgetNumber(point.output_vswr)},
                 {"noise_figure_db", budgetNumber(point.noise_figure_dB)},
                 {"flags", Json{{"missing_s11", point.flags.missing_s11},
                                {"missing_s22", point.flags.missing_s22},
                                {"out_of_band", point.flags.out_of_band},
                                {"noise_parameters_missing", point.flags.noise_parameters_missing},
                                {"noise_out_of_band", point.flags.noise_out_of_band},
                                {"noise_unavailable", point.flags.noise_unavailable},
                                {"unstable", point.flags.unstable},
                                {"cascade_singular", point.flags.cascade_singular}}}});
    }
    Json stages = Json::array();
    for (const RfBudgetMismatchStage &stage : result.stages) {
        stages.push_back(Json{{"stage", stage.stage},
                              {"type", stage.type},
                              {"part_number", stage.part_number},
                              {"source", stage.source},
                              {"used_two_port_data", stage.used_two_port_data},
                              {"has_s11", stage.has_s11},
                              {"has_s22", stage.has_s22},
                              {"has_noise_parameters", stage.has_noise},
                              {"frequency_min_hz", stage.frequency_min_Hz},
                              {"frequency_max_hz", stage.frequency_max_Hz},
                              {"status", stage.status}});
    }
    AgentToolResult tool_result;
    tool_result.structured =
        Json{{"epoch", api.epoch()},
             {"mode_id", mode->mode_id},
             {"mode_name", mode->mode_name},
             {"output", cascade->output},
             {"point_count", point_count},
             {"start_index", start_index},
             {"next_index",
              begin + page < result.cascade.points.size() ? Json(begin + page) : Json(nullptr)},
             {"source_resistance_ohm", options.source_resistance_ohm},
             {"source_reactance_ohm", options.source_reactance_ohm},
             {"frequencies_Hz", std::move(frequencies)},
             {"points", std::move(points)},
             {"stages", std::move(stages)},
             {"warnings", result.warnings}};
    return tool_result;
}

AgentToolResult executeBudgetEditTool(const AgentApi &api, const AgentCall &call) {
    const std::uint64_t epoch = api.epoch();
    if (requiredEpoch(call.arguments) != epoch)
        return staleMeasurementEpochError(epoch, api.m_last_replacement_cause,
                                          api.m_undone_summaries);
    checkArgumentKeys(call.arguments);
    const std::optional<std::uint64_t> revision = optionalRevision(call.arguments);

    const auto found = call.arguments.find("budget");
    if (found == call.arguments.end())
        invalidAgentArgument("/budget", "required field is missing");
    if (!found->is_object())
        invalidAgentArgument("/budget", "expected an object");

    const auto format = found->find("format");
    if (format == found->end())
        invalidAgentArgument("/budget/format", "required field is missing");
    if ((!format->is_number_integer() && !format->is_number_unsigned()) ||
        format->get<long long>() != kRfBudgetFormat)
        invalidAgentArgument("/budget/format", "expected 1");
    checkBudgetKeys(*found);

    RfBudget decoded = rfBudgetFromJson(*found);
    if (!decoded.invalid_reason.empty())
        invalidAgentArgument("/budget", decoded.invalid_reason);
    // Decoding accepts a partial table so the view can build one in steps; the agent contract
    // still accepts only a complete budget.
    if (auto reason = validateRfBudget(decoded))
        invalidAgentArgument("/budget", *reason);

    const std::optional<RfBudget> current_budget = api.m_context.host.rfBudget();
    const std::optional<ReceiverRequirementsSet> requirements =
        api.m_context.host.receiverRequirements();
    // A record may keep an id already stored, so removing a requirements mode and re-adding it
    // later does not silently attach an unrelated budget; a new unknown id is refused.
    if (requirements) {
        for (std::size_t index = 0; index < decoded.modes.size(); ++index) {
            const std::uint32_t id = decoded.modes[index].mode_id;
            const bool current_mode =
                std::any_of(requirements->modes.begin(), requirements->modes.end(),
                            [&](const ReceiverRequirementsMode &mode) { return mode.id == id; });
            const bool stored = current_budget.has_value() &&
                                findRfBudgetModeRecord(*current_budget, id) != nullptr;
            if (!current_mode && !stored)
                invalidAgentArgument("/budget/modes/" + std::to_string(index) + "/mode_id",
                                     "no requirements mode has id " + std::to_string(id));
        }
    }

    if (const auto issue = checkRfBudgetParams(decoded)) {
        AgentError error = agentParamError(issue->result, 0);
        error.op_index.reset();
        error.details["path"] = issue->path;
        return agentErrorResult(error, epoch);
    }

    if (!current_budget)
        return internalError(api, "the RF budget is unavailable");
    if (!requirements)
        return internalError(api, "receiver requirements are unavailable");
    // A revision from budget_get refuses an edit made against an older read, so a GUI Apply or
    // circuit edit since then survives.
    if (revision && *revision != api.m_context.commands.revision())
        return agentErrorResult(AgentError{AgentErrorCode::Busy,
                                           "the project changed since budget_get; read the RF "
                                           "budget again and retry"},
                                epoch);
    // An edit that changes nothing opens no checkpoint and leaves the revision alone.
    if (*current_budget == decoded)
        return budgetResult(api.epoch(), api.m_context.commands.revision(),
                            api.m_context.commands.isDirty(), decoded, *requirements,
                            api.m_context.library);

    // The reply must fit one protocol line. The check runs before the commit: a reply the server
    // cannot send becomes INTERNAL after the budget is stored. The revision and dirty flag are the
    // pre-commit values; the reserve in agentReplyFitsProtocolLine covers the difference.
    if (!agentReplyFitsProtocolLine(budgetResult(api.epoch(), api.m_context.commands.revision(),
                                                 api.m_context.commands.isDirty(), decoded,
                                                 *requirements, api.m_context.library)))
        invalidAgentArgument("/budget",
                             "the budget is too large to read back in one reply; shorten its part "
                             "numbers or remove entries");

    api.m_context.host.beginCheckpoint(call);
    AgentCheckpointFinalizer checkpoint(api.m_context.host);
    bool applied = false;
    try {
        applied = api.m_context.host.setRfBudget(decoded);
    } catch (...) {
        // Applied-mode changes stay revertable through the committed snapshot.
        checkpoint.interrupt("rf budget");
        throw;
    }
    if (!applied) {
        checkpoint.discard();
        return internalError(api, "the host rejected the RF budget");
    }
    api.m_context.commands.markModified();
    checkpoint.commit("rf budget");
    return budgetResult(api.epoch(), api.m_context.commands.revision(),
                        api.m_context.commands.isDirty(), decoded, *requirements,
                        api.m_context.library);
}
