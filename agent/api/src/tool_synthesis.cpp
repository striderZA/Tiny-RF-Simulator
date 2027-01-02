#include "agent_args.h"
#include "agent_tools.h"
#include "agent_value_reader.h"
#include "filter_library_export.h"
#include "filter_synthesis.h"
#include "pfb_coefficient_export.h"
#include "pfb_filter_design.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr double kMaxFilterCutoff_Hz = 20e9;
constexpr int kMaxFilterOrder = 10;
constexpr std::size_t kMaxPartNumberLength = 128;
constexpr std::size_t kMaxManufacturerLength = 128;
constexpr std::size_t kMaxDescriptionLength = 1024;
constexpr int kMinPfbChannels = 2;
constexpr int kMaxPfbChannels = 2048;
constexpr int kMinPfbTapsPerBranch = 1;
constexpr int kMaxPfbTapsPerBranch = 64;
constexpr double kMinPfbBeta = 0.0;
constexpr double kMaxPfbBeta = 20.0;
constexpr double kMinPfbTarget_dB = 20.0;
constexpr double kMaxPfbTarget_dB = 140.0;

AgentToolResult internalError(const AgentApi &api, std::string message) {
    return agentErrorResult(AgentError{AgentErrorCode::Internal, std::move(message)}, api.epoch());
}

const char *familyKey(filter_synthesis::FilterFamily family) {
    switch (family) {
    case filter_synthesis::FilterFamily::Butterworth:
        return "butterworth";
    case filter_synthesis::FilterFamily::Chebyshev:
        return "chebyshev";
    case filter_synthesis::FilterFamily::Bessel:
        return "bessel";
    case filter_synthesis::FilterFamily::Elliptic:
        return "elliptic";
    }
    return "butterworth";
}

const char *responseKey(filter_synthesis::FilterResponse response) {
    switch (response) {
    case filter_synthesis::FilterResponse::Lowpass:
        return "lowpass";
    case filter_synthesis::FilterResponse::Highpass:
        return "highpass";
    case filter_synthesis::FilterResponse::Bandpass:
        return "bandpass";
    }
    return "lowpass";
}

const char *elementKindKey(filter_synthesis::ElementKind kind) {
    switch (kind) {
    case filter_synthesis::ElementKind::SeriesInductor:
        return "series_inductor";
    case filter_synthesis::ElementKind::ShuntCapacitor:
        return "shunt_capacitor";
    case filter_synthesis::ElementKind::SeriesCapacitor:
        return "series_capacitor";
    case filter_synthesis::ElementKind::ShuntInductor:
        return "shunt_inductor";
    case filter_synthesis::ElementKind::SeriesResonator:
        return "series_resonator";
    case filter_synthesis::ElementKind::ShuntResonator:
        return "shunt_resonator";
    case filter_synthesis::ElementKind::SeriesParallelTrap:
        return "series_parallel_trap";
    case filter_synthesis::ElementKind::Transformer:
        return "transformer";
    }
    return "shunt_capacitor";
}

filter_synthesis::FilterFamily parseFamily(const OrderedJson &value, const std::string &path) {
    const std::string text = agent_values::string(value, path);
    if (text == "butterworth")
        return filter_synthesis::FilterFamily::Butterworth;
    if (text == "chebyshev")
        return filter_synthesis::FilterFamily::Chebyshev;
    if (text == "bessel")
        return filter_synthesis::FilterFamily::Bessel;
    if (text == "elliptic")
        return filter_synthesis::FilterFamily::Elliptic;
    invalidAgentArgument(path, "expected butterworth, chebyshev, bessel, or elliptic");
}

filter_synthesis::FilterResponse parseResponse(const OrderedJson &value, const std::string &path) {
    const std::string text = agent_values::string(value, path);
    if (text == "lowpass")
        return filter_synthesis::FilterResponse::Lowpass;
    if (text == "highpass")
        return filter_synthesis::FilterResponse::Highpass;
    if (text == "bandpass")
        return filter_synthesis::FilterResponse::Bandpass;
    invalidAgentArgument(path, "expected lowpass, highpass, or bandpass");
}

struct FilterSynthesisArgs {
    filter_synthesis::DesignRequest request;
    std::optional<double> stopband_Hz;
    std::optional<double> rejection_dB;
};

void readCutoff(const OrderedJson &object, const char *key, const std::string &path, double &out) {
    const auto found = object.find(key);
    if (found == object.end())
        return;
    const std::string field_path = path + "/" + key;
    const double value = agent_values::number(*found, field_path);
    if (!(value > 0.0) || value > kMaxFilterCutoff_Hz)
        invalidAgentArgument(field_path, "expected a frequency above 0 Hz and at most 20 GHz");
    out = value;
}

FilterSynthesisArgs parseFilterSynthesis(const OrderedJson &arguments) {
    FilterSynthesisArgs parsed;
    auto &request = parsed.request;
    if (const auto found = arguments.find("family"); found != arguments.end())
        request.family = parseFamily(*found, "/family");
    if (const auto found = arguments.find("response"); found != arguments.end())
        request.response = parseResponse(*found, "/response");
    if (const auto found = arguments.find("order"); found != arguments.end())
        request.order = agent_values::integer(*found, "/order", 1, kMaxFilterOrder);
    readCutoff(arguments, "cutoff_Hz", "", request.cutoff_Hz);
    readCutoff(arguments, "low_cutoff_Hz", "", request.low_cutoff_Hz);
    readCutoff(arguments, "high_cutoff_Hz", "", request.high_cutoff_Hz);
    if (const auto found = arguments.find("passband_ripple_dB"); found != arguments.end()) {
        const double ripple = agent_values::number(*found, "/passband_ripple_dB");
        if (ripple < 0.01 || ripple > 3.0)
            invalidAgentArgument("/passband_ripple_dB", "expected a ripple between 0.01 and 3 dB");
        request.passband_ripple_dB = ripple;
    }
    if (const auto found = arguments.find("stopband_attenuation_dB"); found != arguments.end()) {
        const double attenuation = agent_values::number(*found, "/stopband_attenuation_dB");
        if (attenuation < 0.0 || attenuation > 80.0)
            invalidAgentArgument("/stopband_attenuation_dB",
                                 "expected an attenuation at most 80 dB");
        request.stopband_attenuation_dB = attenuation;
    }
    if (const auto found = arguments.find("impedance_ohm"); found != arguments.end()) {
        const double impedance = agent_values::number(*found, "/impedance_ohm");
        if (!(impedance > 0.0))
            invalidAgentArgument("/impedance_ohm", "expected an impedance greater than 0 ohm");
        request.impedance_ohm = impedance;
    }
    if (const auto found = arguments.find("stopband_Hz"); found != arguments.end()) {
        const double stopband = agent_values::number(*found, "/stopband_Hz");
        if (stopband < 0.0)
            invalidAgentArgument("/stopband_Hz", "expected a non-negative frequency");
        parsed.stopband_Hz = stopband;
    }
    if (const auto found = arguments.find("rejection_dB"); found != arguments.end()) {
        const double rejection = agent_values::number(*found, "/rejection_dB");
        if (!(rejection > 0.0))
            invalidAgentArgument("/rejection_dB", "expected a positive rejection target");
        parsed.rejection_dB = rejection;
    }
    if (parsed.rejection_dB && !parsed.stopband_Hz)
        invalidAgentArgument("/rejection_dB", "rejection_dB needs stopband_Hz");
    return parsed;
}

Json designJson(const filter_synthesis::Design &design) {
    Json elements = Json::array();
    for (const auto &element : design.elements) {
        elements.push_back({{"kind", elementKindKey(element.kind)},
                            {"normalized_value", agentNumber(element.normalized_value)},
                            {"value", agentNumber(element.value)},
                            {"secondary_value", agentNumber(element.secondary_value)}});
    }
    return {{"family", familyKey(design.family)},
            {"response", responseKey(design.response)},
            {"requested_order", design.requested_order},
            {"order", design.order},
            {"cutoff_Hz", agentNumber(design.cutoff_Hz)},
            {"low_cutoff_Hz", agentNumber(design.low_cutoff_Hz)},
            {"high_cutoff_Hz", agentNumber(design.high_cutoff_Hz)},
            {"impedance_ohm", agentNumber(design.impedance_ohm)},
            {"passband_ripple_dB", agentNumber(design.passband_ripple_dB)},
            {"stopband_attenuation_dB", agentNumber(design.stopband_attenuation_dB)},
            {"note", design.note},
            {"elements", std::move(elements)}};
}

Json metricsJson(const filter_synthesis::Metrics &metrics) {
    return {{"dc_loss_db", agentNumber(metrics.dc_loss_db)},
            {"insertion_loss_db", agentNumber(metrics.insertion_loss_db)},
            {"passband_ripple_db", agentNumber(metrics.passband_ripple_db)},
            {"passband_variation_db", agentNumber(metrics.passband_variation_db)},
            {"min_return_loss_db", agentNumber(metrics.min_return_loss_db)},
            {"group_delay_s", agentNumber(metrics.group_delay_s)},
            {"group_delay_frequency_Hz", agentNumber(metrics.group_delay_frequency_Hz)},
            {"has_stopband", metrics.has_stopband},
            {"stopband_rejection_db",
             metrics.has_stopband ? agentNumber(metrics.stopband_rejection_db) : Json(nullptr)}};
}

Json pfbMetricsJson(const PfbFilterMetrics &metrics) {
    return {{"passband_halfwidth_ch", agentNumber(metrics.passband_halfwidth_ch)},
            {"edge_loss_db", agentNumber(metrics.edge_loss_db)},
            {"adjacent_rejection_db", agentNumber(metrics.adjacent_rejection_db)},
            {"far_floor_db", agentNumber(metrics.far_floor_db)},
            {"total_taps", metrics.total_taps},
            {"flat_noise_tilt_db", agentNumber(metrics.flat_noise_tilt_db)},
            {"enbw_channels", agentNumber(metrics.enbw_channels)},
            {"dc_gain_db", agentNumber(metrics.dc_gain_db)}};
}

const char *pfbFormatKey(PfbCoefficientFormat format) {
    switch (format) {
    case PfbCoefficientFormat::Float64:
        return "float64";
    case PfbCoefficientFormat::Int16:
        return "int16";
    case PfbCoefficientFormat::UInt32:
        return "uint32";
    }
    return "float64";
}

PfbCoefficientFormat parsePfbFormat(const OrderedJson &value, const std::string &path) {
    const std::string text = agent_values::string(value, path);
    if (text == "float64")
        return PfbCoefficientFormat::Float64;
    if (text == "int16")
        return PfbCoefficientFormat::Int16;
    if (text == "uint32")
        return PfbCoefficientFormat::UInt32;
    invalidAgentArgument(path, "expected float64, int16, or uint32");
}

const char *rejectionKey(RejectionStatus status) {
    switch (status) {
    case RejectionStatus::Meets:
        return "meets";
    case RejectionStatus::Within10Db:
        return "within_10db";
    case RejectionStatus::Misses:
        return "misses";
    }
    return "misses";
}

struct PfbArgs {
    int channels = 32;
    int taps_per_branch = 8;
    double beta = 8.0;
    double target_dB = 80.0;
    PfbCoefficientFormat format = PfbCoefficientFormat::Float64;
};

PfbArgs parsePfbArgs(const OrderedJson &arguments, bool include_target) {
    PfbArgs parsed;
    if (const auto found = arguments.find("channels_M"); found != arguments.end())
        parsed.channels =
            agent_values::integer(*found, "/channels_M", kMinPfbChannels, kMaxPfbChannels);
    if (const auto found = arguments.find("taps_per_branch_K"); found != arguments.end())
        parsed.taps_per_branch = agent_values::integer(*found, "/taps_per_branch_K",
                                                       kMinPfbTapsPerBranch, kMaxPfbTapsPerBranch);
    if (const auto found = arguments.find("kaiser_beta"); found != arguments.end()) {
        const double beta = agent_values::number(*found, "/kaiser_beta");
        if (beta < kMinPfbBeta || beta > kMaxPfbBeta)
            invalidAgentArgument("/kaiser_beta", "expected a beta between 0 and 20");
        parsed.beta = beta;
    }
    if (include_target) {
        if (const auto found = arguments.find("target_rejection_db"); found != arguments.end()) {
            const double target = agent_values::number(*found, "/target_rejection_db");
            if (target < kMinPfbTarget_dB || target > kMaxPfbTarget_dB)
                invalidAgentArgument("/target_rejection_db",
                                     "expected a target between 20 and 140 dB");
            parsed.target_dB = target;
        }
    }
    if (const auto found = arguments.find("format"); found != arguments.end())
        parsed.format = parsePfbFormat(*found, "/format");
    return parsed;
}

void validatePartText(const std::string &value, const std::string &path, std::size_t maximum) {
    if (value.size() > maximum)
        invalidAgentArgument(path, "text is too long");
}

} // namespace

AgentToolResult executeFilterSynthesisTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args{call.arguments,
                   {"family", "response", "order", "cutoff_Hz", "low_cutoff_Hz", "high_cutoff_Hz",
                    "passband_ripple_dB", "stopband_attenuation_dB", "impedance_ohm", "stopband_Hz",
                    "rejection_dB"}};
    const FilterSynthesisArgs parsed = parseFilterSynthesis(call.arguments);
    const filter_synthesis::Design design = filter_synthesis::synthesize(parsed.request);

    AgentToolResult result;
    result.structured = {{"epoch", api.epoch()},  {"valid", design.valid},
                         {"error", design.error}, {"design", designJson(design)},
                         {"metrics", nullptr},    {"order_for_rejection", nullptr}};
    std::optional<double> evaluated_stopband_Hz;
    if (design.valid) {
        // Match the Filter Designer: a frequency inside the passband is not a rejection, so the
        // metrics omit the stopband reading. A stopband whose rejection cannot be evaluated (for
        // example an extreme frequency) also leaves the reading absent instead of a boolean with
        // a null value.
        const double stopband_Hz =
            parsed.stopband_Hz && filter_synthesis::isStopbandFrequency(design, *parsed.stopband_Hz)
                ? *parsed.stopband_Hz
                : 0.0;
        filter_synthesis::Metrics metrics = filter_synthesis::metrics(design, stopband_Hz);
        if (metrics.has_stopband && !std::isfinite(metrics.stopband_rejection_db)) {
            metrics.has_stopband = false;
            metrics.stopband_rejection_db = std::numeric_limits<double>::quiet_NaN();
        }
        if (metrics.has_stopband)
            evaluated_stopband_Hz = stopband_Hz;
        result.structured["metrics"] = metricsJson(metrics);
    }
    if (parsed.stopband_Hz && *parsed.stopband_Hz > 0.0) {
        result.structured["order_for_rejection"] =
            evaluated_stopband_Hz
                ? filter_synthesis::orderForRejection(parsed.request, *evaluated_stopband_Hz,
                                                      parsed.rejection_dB.value_or(40.0))
                : 0;
    }
    return result;
}

AgentToolResult executeFilterSynthesisExportTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args{call.arguments,
                   {"family", "response", "order", "cutoff_Hz", "low_cutoff_Hz", "high_cutoff_Hz",
                    "passband_ripple_dB", "stopband_attenuation_dB", "impedance_ohm", "stopband_Hz",
                    "rejection_dB", "part_number", "manufacturer", "description"}};
    const auto part_value = call.arguments.find("part_number");
    if (part_value == call.arguments.end())
        invalidAgentArgument("/part_number", "required field is missing");
    const std::string part_number = agent_values::string(*part_value, "/part_number");
    if (part_number.find_first_not_of(" \t\r\n") == std::string::npos)
        invalidAgentArgument("/part_number", "part number is required");
    validatePartText(part_number, "/part_number", kMaxPartNumberLength);
    std::string manufacturer;
    if (const auto found = call.arguments.find("manufacturer"); found != call.arguments.end()) {
        manufacturer = agent_values::string(*found, "/manufacturer");
        validatePartText(manufacturer, "/manufacturer", kMaxManufacturerLength);
    }
    std::string description;
    if (const auto found = call.arguments.find("description"); found != call.arguments.end()) {
        description = agent_values::string(*found, "/description");
        validatePartText(description, "/description", kMaxDescriptionLength);
    }
    const FilterSynthesisArgs parsed = parseFilterSynthesis(call.arguments);
    const filter_synthesis::Design design = filter_synthesis::synthesize(parsed.request);
    if (!design.valid) {
        invalidAgentArgument("/", design.error.empty() ? "the filter design is not valid"
                                                       : design.error);
    }
    const auto root = api.m_context.host.componentLibraryRoot("project");
    if (!root || root->empty())
        return internalError(api, "project component library destination is unavailable");

    filter_library_export::FilterLibraryExportRequest request;
    request.design = design;
    request.part_number = part_number;
    std::error_code ec;
    const fs::path root_path = fs::absolute(*root, ec).lexically_normal();
    if (ec)
        return internalError(api, "could not resolve the project component library destination");
    request.manufacturer = manufacturer;
    request.description = description;
    request.library_root = root_path;
    const auto exported = filter_library_export::exportFilterToLibrary(request);
    switch (exported.status) {
    case filter_library_export::FilterLibraryExportStatus::Ok:
        break;
    case filter_library_export::FilterLibraryExportStatus::InvalidDesign:
        invalidAgentArgument("/", exported.error);
    case filter_library_export::FilterLibraryExportStatus::InvalidMetadata:
    case filter_library_export::FilterLibraryExportStatus::AlreadyExists:
    case filter_library_export::FilterLibraryExportStatus::UnsafeName:
        invalidAgentArgument("/part_number", exported.error);
    case filter_library_export::FilterLibraryExportStatus::NoLibraryRoot:
        return internalError(api, "project component library destination is unavailable");
    case filter_library_export::FilterLibraryExportStatus::IoError:
        return internalError(api, exported.error.empty() ? "could not export the filter design"
                                                         : exported.error);
    }
    api.m_context.host.refreshComponentLibrary();

    AgentToolResult result;
    result.structured = {
        {"epoch", api.epoch()},
        {"part_number", part_number},
        {"manufacturer", manufacturer},
        {"library_path", exported.definition_path.lexically_relative(root_path).generic_string()},
        {"data_path", exported.data_path.lexically_relative(root_path).generic_string()}};
    return result;
}

AgentToolResult executePfbFilterDesignTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args{
        call.arguments,
        {"channels_M", "taps_per_branch_K", "kaiser_beta", "target_rejection_db", "format"}};
    const PfbArgs parsed = parsePfbArgs(call.arguments, true);
    const PfbFilterDesign design(parsed.channels, parsed.taps_per_branch, parsed.beta);
    const PfbFilterMetrics metrics = computePfbMetrics(design);
    const PfbRecommendation recommendation = pfbRecommend(design, metrics);
    const std::string guidance = pfbGuidanceText(design, metrics, parsed.target_dB, recommendation);

    Json quantized_metrics = nullptr;
    std::string quantized_error;
    const std::vector<double> taps =
        quantizePfbCoefficients(design.taps(), parsed.format, quantized_error);
    if (quantized_error.empty()) {
        const auto quantized_design = design.withTaps(taps);
        if (quantized_design)
            quantized_metrics = pfbMetricsJson(computePfbMetrics(*quantized_design));
        else
            quantized_error = "quantized taps could not be analysed";
    }

    AgentToolResult result;
    result.structured = {
        {"epoch", api.epoch()},
        {"channels_M", design.channelCount()},
        {"taps_per_branch_K", design.tapsPerBranch()},
        {"kaiser_beta", agentNumber(design.beta())},
        {"target_rejection_db", agentNumber(parsed.target_dB)},
        {"format", pfbFormatKey(parsed.format)},
        {"total_taps", design.tapCount()},
        {"metrics", pfbMetricsJson(metrics)},
        {"verdict", rejectionKey(compareRejection(metrics.far_floor_db, parsed.target_dB))},
        {"guidance", guidance},
        {"recommendation",
         {{"searched", recommendation.searched},
          {"taps_per_branch",
           recommendation.taps_per_branch ? Json(*recommendation.taps_per_branch) : Json(nullptr)},
          {"beta", recommendation.beta ? Json(agentNumber(*recommendation.beta)) : Json(nullptr)}}},
        {"quantization",
         {{"format", pfbFormatKey(parsed.format)},
          {"valid", quantized_error.empty()},
          {"error", quantized_error},
          {"metrics", std::move(quantized_metrics)}}}};
    return result;
}

AgentToolResult executePfbExportCoefficientsTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args{
        call.arguments,
        {"channels_M", "taps_per_branch_K", "kaiser_beta", "format", "path", "overwrite"}};
    const bool overwrite = args.optionalBool("overwrite", false);
    const auto path_value = call.arguments.find("path");
    if (path_value == call.arguments.end())
        invalidAgentArgument("/path", "required field is missing");
    const fs::path target =
        agentOutputPath(agent_values::string(*path_value, "/path"), ".txt",
                        "give the full path, such as C:/Reports/pfb-coefficients.txt");
    const PfbArgs parsed = parsePfbArgs(call.arguments, false);
    requireWritableAgentOutput(target, overwrite);

    const PfbFilterDesign design(parsed.channels, parsed.taps_per_branch, parsed.beta);
    std::string error;
    const std::string text = formatPfbCoefficients(design.taps(), parsed.format, error);
    if (!error.empty() || text.empty())
        invalidAgentArgument("/format",
                             error.empty() ? "could not format the coefficients" : error);
    std::ofstream output(target, std::ios::binary | std::ios::trunc);
    if (!output)
        return internalError(api, "could not write the coefficient file");
    output << text;
    output.flush();
    if (!output.good())
        return internalError(api, "could not write the coefficient file");

    AgentToolResult result;
    result.structured = {{"epoch", api.epoch()},
                         {"path", target.string()},
                         {"format", pfbFormatKey(parsed.format)},
                         {"tap_count", design.tapCount()},
                         {"bytes", text.size()}};
    return result;
}
