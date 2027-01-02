#include "agent_args.h"
#include "agent_tools.h"
#include "agent_value_reader.h"
#include "frequency_plan.h"
#include "frequency_plan_project.h"
#include "frequency_plan_widget.h"
#include "phase_noise_mixing.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr int kMaxFrequencyPlanEvaluations = 10000;
constexpr std::size_t kMaxPhaseNoisePoints = 64;

AgentToolResult internalError(const AgentApi &api, std::string message) {
    return agentErrorResult(AgentError{AgentErrorCode::Internal, std::move(message)}, api.epoch());
}

const char *kindKey(frequency_plan::ResponseKind kind) {
    switch (kind) {
    case frequency_plan::ResponseKind::Wanted:
        return "wanted";
    case frequency_plan::ResponseKind::Image:
        return "image";
    case frequency_plan::ResponseKind::HalfIf:
        return "half_if";
    case frequency_plan::ResponseKind::Spur:
        return "spur";
    }
    return "spur";
}

const char *sideKey(frequency_plan::ConversionSide side) {
    return side == frequency_plan::ConversionSide::HighSide ? "high" : "low";
}

frequency_plan::ConversionSide parseSide(const OrderedJson &value, const std::string &path) {
    const std::string text = agent_values::string(value, path);
    if (text == "low")
        return frequency_plan::ConversionSide::LowSide;
    if (text == "high")
        return frequency_plan::ConversionSide::HighSide;
    invalidAgentArgument(path, "expected 'low' or 'high'");
}

void readOptionalNumber(const OrderedJson &object, const char *key, const std::string &path,
                        double &out) {
    const auto found = object.find(key);
    if (found != object.end())
        out = agent_values::number(*found, path + "/" + key);
}

void readPhaseNoise(const OrderedJson &value, const std::string &path,
                    phase_noise::PhaseNoiseInputs &inputs) {
    agent_values::object(value, path);
    agent_values::keys(
        value, path,
        {"mask", "blockers", "integration_low_Hz", "integration_high_Hz", "spot_offset_Hz"});
    if (const auto found = value.find("mask"); found != value.end()) {
        const std::string mask_path = path + "/mask";
        agent_values::array(*found, mask_path, kMaxPhaseNoisePoints);
        std::vector<phase_noise::MaskPoint> points;
        points.reserve(found->size());
        for (std::size_t index = 0; index < found->size(); ++index) {
            const auto &entry = found->at(index);
            const std::string point_path = mask_path + "/" + std::to_string(index);
            agent_values::object(entry, point_path);
            agent_values::keys(entry, point_path, {"offset_Hz", "level_dBcPerHz"});
            phase_noise::MaskPoint point;
            for (const char *key : {"offset_Hz", "level_dBcPerHz"}) {
                const auto member = entry.find(key);
                if (member == entry.end())
                    invalidAgentArgument(point_path + "/" + key, "required field is missing");
                const double number = agent_values::number(*member, point_path + "/" + key);
                if (std::string_view(key) == "offset_Hz")
                    point.offset_Hz = number;
                else
                    point.level_dBcPerHz = number;
            }
            points.push_back(point);
        }
        inputs.mask.points = std::move(points);
    }
    if (const auto found = value.find("blockers"); found != value.end()) {
        const std::string blockers_path = path + "/blockers";
        agent_values::array(*found, blockers_path, kMaxPhaseNoisePoints);
        std::vector<phase_noise::Blocker> blockers;
        blockers.reserve(found->size());
        for (std::size_t index = 0; index < found->size(); ++index) {
            const auto &entry = found->at(index);
            const std::string blocker_path = blockers_path + "/" + std::to_string(index);
            agent_values::object(entry, blocker_path);
            agent_values::keys(entry, blocker_path, {"offset_Hz", "level_dBm"});
            phase_noise::Blocker blocker;
            for (const char *key : {"offset_Hz", "level_dBm"}) {
                const auto member = entry.find(key);
                if (member == entry.end())
                    invalidAgentArgument(blocker_path + "/" + key, "required field is missing");
                const double number = agent_values::number(*member, blocker_path + "/" + key);
                if (std::string_view(key) == "offset_Hz")
                    blocker.offset_Hz = number;
                else
                    blocker.level_dBm = number;
            }
            blockers.push_back(blocker);
        }
        inputs.blockers = std::move(blockers);
    }
    readOptionalNumber(value, "integration_low_Hz", path, inputs.integration_low_Hz);
    readOptionalNumber(value, "integration_high_Hz", path, inputs.integration_high_Hz);
    readOptionalNumber(value, "spot_offset_Hz", path, inputs.spot_offset_Hz);
}

FrequencyPlanWidget::Inputs parsePlan(const OrderedJson &value, const std::string &path) {
    agent_values::object(value, path);
    agent_values::keys(value, path,
                       {"format", "rf", "lo_Hz", "side", "if_center_Hz", "if_bandwidth_Hz",
                        "max_order", "two_conversions", "second_conversion", "search",
                        "phase_noise"});
    FrequencyPlanWidget::Inputs inputs;
    const auto format = value.find("format");
    if (format == value.end())
        invalidAgentArgument(path + "/format", "required field is missing");
    agent_values::integer(*format, path + "/format", 1, 1);
    if (const auto found = value.find("rf"); found != value.end()) {
        const std::string rf_path = path + "/rf";
        agent_values::object(*found, rf_path);
        agent_values::keys(*found, rf_path, {"start_Hz", "stop_Hz"});
        readOptionalNumber(*found, "start_Hz", rf_path, inputs.rf_start_Hz);
        readOptionalNumber(*found, "stop_Hz", rf_path, inputs.rf_stop_Hz);
    }
    readOptionalNumber(value, "lo_Hz", path, inputs.lo_Hz);
    if (const auto found = value.find("side"); found != value.end())
        inputs.side = parseSide(*found, path + "/side");
    readOptionalNumber(value, "if_center_Hz", path, inputs.if_center_Hz);
    readOptionalNumber(value, "if_bandwidth_Hz", path, inputs.if_bandwidth_Hz);
    if (const auto found = value.find("max_order"); found != value.end())
        inputs.max_order = agent_values::integer(*found, path + "/max_order", 1, 15);
    if (const auto found = value.find("two_conversions"); found != value.end())
        inputs.two_conversions = agent_values::boolean(*found, path + "/two_conversions");
    if (const auto found = value.find("second_conversion"); found != value.end()) {
        const std::string second_path = path + "/second_conversion";
        agent_values::object(*found, second_path);
        agent_values::keys(*found, second_path,
                           {"lo_Hz", "side", "if_center_Hz", "if_bandwidth_Hz"});
        readOptionalNumber(*found, "lo_Hz", second_path, inputs.lo2_Hz);
        if (const auto side = found->find("side"); side != found->end())
            inputs.side2 = parseSide(*side, second_path + "/side");
        readOptionalNumber(*found, "if_center_Hz", second_path, inputs.if2_center_Hz);
        readOptionalNumber(*found, "if_bandwidth_Hz", second_path, inputs.if2_bandwidth_Hz);
    }
    if (const auto found = value.find("search"); found != value.end()) {
        const std::string search_path = path + "/search";
        agent_values::object(*found, search_path);
        agent_values::keys(*found, search_path,
                           {"lo_start_Hz", "lo_stop_Hz", "lo_step_Hz", "if_center_start_Hz",
                            "if_center_stop_Hz", "if_center_step_Hz", "max_evaluations"});
        readOptionalNumber(*found, "lo_start_Hz", search_path, inputs.search_lo_start_Hz);
        readOptionalNumber(*found, "lo_stop_Hz", search_path, inputs.search_lo_stop_Hz);
        readOptionalNumber(*found, "lo_step_Hz", search_path, inputs.search_lo_step_Hz);
        readOptionalNumber(*found, "if_center_start_Hz", search_path,
                           inputs.search_if_center_start_Hz);
        readOptionalNumber(*found, "if_center_stop_Hz", search_path,
                           inputs.search_if_center_stop_Hz);
        readOptionalNumber(*found, "if_center_step_Hz", search_path,
                           inputs.search_if_center_step_Hz);
        if (const auto max = found->find("max_evaluations"); max != found->end())
            inputs.search_max_evaluations = agent_values::integer(
                *max, search_path + "/max_evaluations", 1, kMaxFrequencyPlanEvaluations);
    }
    if (const auto found = value.find("phase_noise"); found != value.end())
        readPhaseNoise(*found, path + "/phase_noise", inputs.phase_noise);
    return inputs;
}

frequency_plan::ConversionPlan firstConversion(const FrequencyPlanWidget::Inputs &inputs) {
    auto plan = frequency_plan::makeConversionPlan({inputs.rf_start_Hz, inputs.rf_stop_Hz},
                                                   inputs.lo_Hz, inputs.side, inputs.if_center_Hz,
                                                   inputs.if_bandwidth_Hz);
    plan.name = "Conversion 1";
    return plan;
}

frequency_plan::ConversionPlan secondConversion(const FrequencyPlanWidget::Inputs &inputs) {
    const double half_band = 0.5 * inputs.if_bandwidth_Hz;
    const frequency_plan::FrequencyBand first_if{inputs.if_center_Hz - half_band,
                                                 inputs.if_center_Hz + half_band};
    auto plan = frequency_plan::makeConversionPlan(first_if, inputs.lo2_Hz, inputs.side2,
                                                   inputs.if2_center_Hz, inputs.if2_bandwidth_Hz);
    plan.name = "Conversion 2";
    return plan;
}

frequency_plan::SearchOptions searchOptions(const FrequencyPlanWidget::Inputs &inputs) {
    frequency_plan::SearchOptions options;
    options.rf_band = {inputs.rf_start_Hz, inputs.rf_stop_Hz};
    options.lo_start_Hz = inputs.search_lo_start_Hz;
    options.lo_stop_Hz = inputs.search_lo_stop_Hz;
    options.lo_step_Hz = inputs.search_lo_step_Hz;
    options.if_center_start_Hz = inputs.search_if_center_start_Hz;
    options.if_center_stop_Hz = inputs.search_if_center_stop_Hz;
    options.if_center_step_Hz = inputs.search_if_center_step_Hz;
    options.if_bandwidth_Hz = inputs.if_bandwidth_Hz;
    options.side = inputs.side;
    options.max_order = inputs.max_order;
    options.max_evaluations = static_cast<std::size_t>(inputs.search_max_evaluations);
    return options;
}

Json bandJson(const frequency_plan::FrequencyBand &band) {
    return {{"start_Hz", agentNumber(band.start_Hz)}, {"stop_Hz", agentNumber(band.stop_Hz)}};
}

Json responseJson(const frequency_plan::SpurResponse &response) {
    return {{"kind", kindKey(response.kind)},
            {"order", response.order()},
            {"lo_multiple", response.lo_multiple},
            {"rf_multiple", response.rf_multiple},
            {"rf_Hz", agentNumber(response.rf_Hz)},
            {"if_Hz", agentNumber(response.if_Hz)},
            {"if_offset_Hz", agentNumber(response.if_offset_Hz)},
            {"lo_Hz", agentNumber(response.lo_Hz)},
            {"difference", response.difference},
            {"in_band", response.in_band},
            {"rf_in_band", response.rf_in_band},
            {"rf_start_Hz", agentNumber(response.rf_start_Hz)},
            {"rf_stop_Hz", agentNumber(response.rf_stop_Hz)},
            {"if_start_Hz", agentNumber(response.if_start_Hz)},
            {"if_stop_Hz", agentNumber(response.if_stop_Hz)}};
}

Json responseList(const std::vector<frequency_plan::SpurResponse> &responses) {
    Json list = Json::array();
    for (const auto &response : responses)
        list.push_back(responseJson(response));
    return list;
}

Json phaseNoiseJson(const phase_noise::PhaseNoiseResult &result) {
    Json contributions = Json::array();
    for (const auto &contribution : result.reciprocal.contributions) {
        contributions.push_back(
            {{"offset_Hz", agentNumber(contribution.offset_Hz)},
             {"level_dBm", agentNumber(contribution.level_dBm)},
             {"phase_noise_dBcPerHz", agentNumber(contribution.phase_noise_dBcPerHz)},
             {"noise_dBm", agentNumber(contribution.noise_dBm)}});
    }
    return {{"valid", result.valid},
            {"error", result.error},
            {"carrier_Hz", agentNumber(result.carrier_Hz)},
            {"channel_bandwidth_Hz", agentNumber(result.channel_bandwidth_Hz)},
            {"spot_dBcPerHz", agentNumber(result.spot_dBcPerHz)},
            {"integrated_noise_dBc", agentNumber(result.integrated_noise_dBc)},
            {"integrated_phase_deg", agentNumber(result.integrated_phase_deg)},
            {"jitter_s", agentNumber(result.jitter_s)},
            {"snr_dB", agentNumber(result.snr_dB)},
            {"reciprocal",
             {{"has_blockers", result.reciprocal.has_blockers},
              {"noise_dBm", agentNumber(result.reciprocal.noise_dBm)},
              {"contributions", std::move(contributions)}}}};
}

Json searchJson(const frequency_plan::SearchResult &search, int candidate_limit) {
    Json candidates = Json::array();
    const std::size_t count =
        std::min<std::size_t>(static_cast<std::size_t>(candidate_limit), search.candidates.size());
    for (std::size_t index = 0; index < count; ++index) {
        const auto &candidate = search.candidates[index];
        candidates.push_back({{"rank", index + 1},
                              {"lo_Hz", agentNumber(candidate.plan.lo_Hz)},
                              {"side", sideKey(candidate.plan.side)},
                              {"if_center_Hz", agentNumber(candidate.plan.if_band.center_Hz())},
                              {"in_band_spurs", candidate.in_band_spurs},
                              {"lowest_spur_order", candidate.lowest_spur_order},
                              {"image_distance_Hz", agentNumber(candidate.image_distance_Hz)}});
    }
    return {{"valid", search.valid},
            {"error", search.error},
            {"cancelled", search.cancelled},
            {"truncated", search.truncated},
            {"evaluated", search.evaluated},
            {"candidate_count", search.candidates.size()},
            {"candidates", std::move(candidates)}};
}

Json chainJson(const frequency_plan::ChainAnalysis &chain, int start_index, int count) {
    const std::size_t total = chain.responses.size();
    const std::size_t begin = static_cast<std::size_t>(start_index);
    if ((total == 0 && begin > 0) || (total != 0 && begin >= total))
        invalidAgentArgument("/chain_start_index",
                             "expected a chain response index inside the returned range");
    const std::size_t page = std::min<std::size_t>(static_cast<std::size_t>(count), total - begin);
    Json responses = Json::array();
    for (std::size_t index = begin; index < begin + page; ++index) {
        const auto &response = chain.responses[index];
        Json stages = Json::array();
        for (const auto &stage : response.stages)
            stages.push_back(responseJson(stage));
        responses.push_back({{"kind", kindKey(response.kind)},
                             {"total_order", response.total_order},
                             {"spurious", response.spurious},
                             {"rf_Hz", agentNumber(response.rf_Hz)},
                             {"rf_start_Hz", agentNumber(response.rf_start_Hz)},
                             {"rf_stop_Hz", agentNumber(response.rf_stop_Hz)},
                             {"final_if_Hz", agentNumber(response.final_if_Hz)},
                             {"stages", std::move(stages)}});
    }
    const bool has_more = begin + page < total;
    return {{"valid", chain.valid},
            {"error", chain.error},
            {"summary", chain.summary},
            {"has_spurious", chain.has_spurious},
            {"total_count", total},
            {"start_index", begin},
            {"next_index", has_more ? Json(begin + page) : Json(nullptr)},
            {"responses", std::move(responses)}};
}

AgentToolResult planEvaluationResult(const AgentApi &api, const FrequencyPlanWidget::Inputs &inputs,
                                     bool run_search, int candidate_limit, int chain_start_index,
                                     int chain_count, std::uint64_t revision, bool dirty) {
    const auto first = firstConversion(inputs);
    const auto second = secondConversion(inputs);
    const auto analysis = frequency_plan::analyzeConversion(first, inputs.max_order);
    Json chain = nullptr;
    if (inputs.two_conversions) {
        const auto chain_analysis = frequency_plan::analyzeChain({first, second}, inputs.max_order);
        chain = chainJson(chain_analysis, chain_start_index, chain_count);
    } else if (chain_start_index != 0) {
        invalidAgentArgument("/chain_start_index",
                             "chain paging applies only to two-conversion plans");
    }
    auto phase_inputs = inputs.phase_noise;
    phase_inputs.carrier_Hz = inputs.lo_Hz;
    phase_inputs.channel_bandwidth_Hz = inputs.if_bandwidth_Hz;
    const auto phase_result = phase_noise::evaluate(phase_inputs);
    Json search = nullptr;
    if (run_search)
        search =
            searchJson(frequency_plan::searchCandidates(searchOptions(inputs)), candidate_limit);

    AgentToolResult result;
    result.structured = {{"epoch", api.epoch()},
                         {"revision", revision},
                         {"dirty", dirty},
                         {"plan", frequencyPlanInputsToJson(inputs)},
                         {"valid", analysis.valid},
                         {"error", analysis.error},
                         {"summary", analysis.summary},
                         {"wanted_rf_Hz", agentNumber(analysis.wanted_rf_Hz)},
                         {"image_rf_Hz", agentNumber(analysis.image_rf_Hz)},
                         {"if_center_Hz", agentNumber(analysis.if_center_Hz)},
                         {"wanted_in_band", analysis.wanted_in_band},
                         {"has_spurious", analysis.has_spurious},
                         {"wanted_rf_band", bandJson(analysis.wanted_rf_band)},
                         {"image_rf_band", bandJson(analysis.image_rf_band)},
                         {"responses", responseList(analysis.responses)},
                         {"products", responseList(analysis.products)},
                         {"chain", std::move(chain)},
                         {"search", std::move(search)},
                         {"phase_noise", phaseNoiseJson(phase_result)}};
    return result;
}

} // namespace

AgentToolResult executeFrequencyPlanTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args{call.arguments,
                   {"plan", "run_search", "candidate_limit", "chain_start_index", "chain_count"}};
    const bool run_search = args.optionalBool("run_search", false);
    const int candidate_limit = args.optionalInt("candidate_limit", 20, 1, 50);
    const int chain_start_index = args.optionalInt("chain_start_index", 0, 0, 1000000000);
    const int chain_count = args.optionalInt("chain_count", 50, 1, 100);

    FrequencyPlanWidget::Inputs inputs;
    if (const auto found = call.arguments.find("plan"); found != call.arguments.end()) {
        inputs = parsePlan(*found, "/plan");
    } else {
        const auto saved = api.m_context.host.frequencyPlanInputs();
        if (!saved)
            return internalError(api, "frequency plan inputs are unavailable");
        inputs = *saved;
    }
    return planEvaluationResult(api, inputs, run_search, candidate_limit, chain_start_index,
                                chain_count, api.m_context.commands.revision(),
                                api.m_context.commands.isDirty());
}

AgentToolResult executeFrequencyPlanEditTool(const AgentApi &api, const AgentCall &call) {
    const std::uint64_t epoch = api.epoch();
    if (requiredEpoch(call.arguments) != epoch)
        return staleMeasurementEpochError(epoch, api.m_last_replacement_cause,
                                          api.m_undone_summaries);
    AgentArgs args{call.arguments, {"epoch", "revision", "plan"}};
    const std::optional<std::uint64_t> revision = optionalRevision(call.arguments);
    const auto plan = call.arguments.find("plan");
    if (plan == call.arguments.end())
        invalidAgentArgument("/plan", "required field is missing");
    const FrequencyPlanWidget::Inputs decoded = parsePlan(*plan, "/plan");
    const auto saved = api.m_context.host.frequencyPlanInputs();
    if (!saved)
        return internalError(api, "frequency plan inputs are unavailable");
    const Json canonical = frequencyPlanInputsToJson(decoded);
    if (revision && *revision != api.m_context.commands.revision())
        return agentErrorResult(AgentError{AgentErrorCode::Busy,
                                           "the project changed since the frequency plan was "
                                           "read; evaluate the plan again and retry"},
                                epoch);
    const auto planResult = [&] {
        AgentToolResult result;
        result.structured = {{"epoch", api.epoch()},
                             {"revision", api.m_context.commands.revision()},
                             {"dirty", api.m_context.commands.isDirty()},
                             {"plan", canonical}};
        return result;
    };
    if (frequencyPlanInputsToJson(*saved) == canonical)
        return planResult();

    api.m_context.host.beginCheckpoint(call);
    AgentCheckpointFinalizer checkpoint(api.m_context.host);
    bool applied = false;
    try {
        applied = api.m_context.host.setFrequencyPlanInputs(decoded);
    } catch (...) {
        checkpoint.interrupt("frequency plan");
        throw;
    }
    if (!applied) {
        checkpoint.discard();
        return internalError(api, "the host rejected the frequency plan");
    }
    api.m_context.commands.markModified();
    checkpoint.commit("frequency plan");
    return planResult();
}

AgentToolResult executeFrequencyPlanExportTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args{call.arguments, {"plan", "path", "overwrite"}};
    const bool overwrite = args.optionalBool("overwrite", false);
    const auto path_value = call.arguments.find("path");
    if (path_value == call.arguments.end())
        invalidAgentArgument("/path", "required field is missing");
    const fs::path target =
        agentOutputPath(agent_values::string(*path_value, "/path"), ".csv",
                        "give the full path, such as C:/Reports/frequency-plan.csv");
    bool plan_supplied = false;
    FrequencyPlanWidget::Inputs inputs;
    if (const auto found = call.arguments.find("plan"); found != call.arguments.end()) {
        inputs = parsePlan(*found, "/plan");
        plan_supplied = true;
    } else {
        const auto saved = api.m_context.host.frequencyPlanInputs();
        if (!saved)
            return internalError(api, "frequency plan inputs are unavailable");
        inputs = *saved;
    }
    requireWritableAgentOutput(target, overwrite);

    const std::string plan_path = plan_supplied ? "/plan" : "/";
    const auto first = firstConversion(inputs);
    std::string csv;
    const char *table = "responses";
    if (inputs.two_conversions) {
        const auto chain =
            frequency_plan::analyzeChain({first, secondConversion(inputs)}, inputs.max_order);
        if (!chain.valid)
            invalidAgentArgument(plan_path, chain.error);
        csv = frequency_plan::chainCsv(chain);
        table = "chain";
    } else {
        const auto analysis = frequency_plan::analyzeConversion(first, inputs.max_order);
        if (!analysis.valid)
            invalidAgentArgument(plan_path, analysis.error);
        csv = frequency_plan::conversionCsv(analysis);
    }
    std::ofstream output(target, std::ios::binary | std::ios::trunc);
    if (!output)
        return internalError(api, "could not write the CSV file");
    output << csv;
    output.flush();
    if (!output.good())
        return internalError(api, "could not write the CSV file");

    AgentToolResult result;
    result.structured = {
        {"epoch", api.epoch()}, {"path", target.string()}, {"table", table}, {"bytes", csv.size()}};
    return result;
}
