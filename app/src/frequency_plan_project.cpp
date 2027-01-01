#include "frequency_plan_project.h"

#include <cmath>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

constexpr int kFrequencyPlanFormat = 1;
constexpr int kMaxSearchEvaluations = 10000;

void appendDiagnostic(std::string &diagnostic, const std::string &message) {
    if (!diagnostic.empty())
        diagnostic += "; ";
    diagnostic += message;
}

const char *sideName(frequency_plan::ConversionSide side) {
    return side == frequency_plan::ConversionSide::HighSide ? "high" : "low";
}

void readSide(const nlohmann::json &object, const char *key, frequency_plan::ConversionSide &out,
              const std::string &context, std::string &diagnostic) {
    const auto it = object.find(key);
    if (it == object.end())
        return;
    if (!it->is_string()) {
        appendDiagnostic(diagnostic, context + "." + key + " must be \"low\" or \"high\".");
        return;
    }
    const std::string text = it->get<std::string>();
    if (text == "low")
        out = frequency_plan::ConversionSide::LowSide;
    else if (text == "high")
        out = frequency_plan::ConversionSide::HighSide;
    else
        appendDiagnostic(diagnostic, context + "." + key + " must be \"low\" or \"high\".");
}

void readNumber(const nlohmann::json &object, const char *key, double &out,
                const std::string &context, std::string &diagnostic) {
    const auto it = object.find(key);
    if (it == object.end())
        return;
    if (!it->is_number()) {
        appendDiagnostic(diagnostic, context + "." + key + " must be a finite number.");
        return;
    }
    const double value = it->get<double>();
    if (!std::isfinite(value)) {
        appendDiagnostic(diagnostic, context + "." + key + " must be a finite number.");
        return;
    }
    out = value;
}

void readInt(const nlohmann::json &object, const char *key, int &out, int lower, int upper,
             const std::string &context, std::string &diagnostic) {
    const auto it = object.find(key);
    if (it == object.end())
        return;
    if (!it->is_number_integer()) {
        appendDiagnostic(diagnostic, context + "." + key + " must be an integer.");
        return;
    }
    const double value = it->get<double>();
    if (!std::isfinite(value) || value < static_cast<double>(lower) ||
        value > static_cast<double>(upper) || std::floor(value) != value) {
        appendDiagnostic(diagnostic, context + "." + key + " must be an integer between " +
                                         std::to_string(lower) + " and " + std::to_string(upper) +
                                         ".");
        return;
    }
    out = static_cast<int>(value);
}

void readBool(const nlohmann::json &object, const char *key, bool &out, const std::string &context,
              std::string &diagnostic) {
    const auto it = object.find(key);
    if (it == object.end())
        return;
    if (!it->is_boolean()) {
        appendDiagnostic(diagnostic, context + "." + key + " must be a boolean.");
        return;
    }
    out = it->get<bool>();
}

const nlohmann::json *readObject(const nlohmann::json &object, const char *key,
                                 const std::string &context, std::string &diagnostic) {
    const auto it = object.find(key);
    if (it == object.end())
        return nullptr;
    if (!it->is_object()) {
        appendDiagnostic(diagnostic, context + "." + key + " must be an object.");
        return nullptr;
    }
    return &*it;
}

void readMask(const nlohmann::json &phase_noise, phase_noise::Mask &mask, std::string &diagnostic) {
    const auto it = phase_noise.find("mask");
    if (it == phase_noise.end())
        return;
    if (!it->is_array()) {
        appendDiagnostic(diagnostic, "frequency_plan.phase_noise.mask must be a list.");
        return;
    }
    std::vector<phase_noise::MaskPoint> points;
    bool ok = true;
    for (const auto &entry : *it) {
        if (!entry.is_object() || !entry.contains("offset_Hz") || !entry["offset_Hz"].is_number() ||
            !entry.contains("level_dBcPerHz") || !entry["level_dBcPerHz"].is_number()) {
            ok = false;
            break;
        }
        const double offset = entry["offset_Hz"].get<double>();
        const double level = entry["level_dBcPerHz"].get<double>();
        if (!std::isfinite(offset) || !std::isfinite(level)) {
            ok = false;
            break;
        }
        points.push_back({offset, level});
    }
    if (!ok) {
        appendDiagnostic(diagnostic, "frequency_plan.phase_noise.mask has a malformed L(f) point.");
        return;
    }
    mask.points = std::move(points);
}

void readBlockers(const nlohmann::json &phase_noise, std::vector<phase_noise::Blocker> &blockers,
                  std::string &diagnostic) {
    const auto it = phase_noise.find("blockers");
    if (it == phase_noise.end())
        return;
    if (!it->is_array()) {
        appendDiagnostic(diagnostic, "frequency_plan.phase_noise.blockers must be a list.");
        return;
    }
    std::vector<phase_noise::Blocker> parsed;
    bool ok = true;
    for (const auto &entry : *it) {
        if (!entry.is_object() || !entry.contains("offset_Hz") || !entry["offset_Hz"].is_number() ||
            !entry.contains("level_dBm") || !entry["level_dBm"].is_number()) {
            ok = false;
            break;
        }
        const double offset = entry["offset_Hz"].get<double>();
        const double level = entry["level_dBm"].get<double>();
        if (!std::isfinite(offset) || !std::isfinite(level)) {
            ok = false;
            break;
        }
        parsed.push_back({offset, level});
    }
    if (!ok) {
        appendDiagnostic(diagnostic, "frequency_plan.phase_noise.blockers has a malformed entry.");
        return;
    }
    blockers = std::move(parsed);
}

bool sameMask(const phase_noise::Mask &a, const phase_noise::Mask &b) {
    if (a.points.size() != b.points.size())
        return false;
    for (std::size_t i = 0; i < a.points.size(); ++i)
        if (a.points[i].offset_Hz != b.points[i].offset_Hz ||
            a.points[i].level_dBcPerHz != b.points[i].level_dBcPerHz)
            return false;
    return true;
}

bool sameBlockers(const std::vector<phase_noise::Blocker> &a,
                  const std::vector<phase_noise::Blocker> &b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].offset_Hz != b[i].offset_Hz || a[i].level_dBm != b[i].level_dBm)
            return false;
    return true;
}

} // namespace

bool frequencyPlanInputsAreDefault(const FrequencyPlanWidget::Inputs &inputs) {
    const FrequencyPlanWidget::Inputs defaults;
    return inputs.rf_start_Hz == defaults.rf_start_Hz && inputs.rf_stop_Hz == defaults.rf_stop_Hz &&
           inputs.lo_Hz == defaults.lo_Hz && inputs.side == defaults.side &&
           inputs.if_center_Hz == defaults.if_center_Hz &&
           inputs.if_bandwidth_Hz == defaults.if_bandwidth_Hz &&
           inputs.max_order == defaults.max_order &&
           inputs.two_conversions == defaults.two_conversions && inputs.lo2_Hz == defaults.lo2_Hz &&
           inputs.side2 == defaults.side2 && inputs.if2_center_Hz == defaults.if2_center_Hz &&
           inputs.if2_bandwidth_Hz == defaults.if2_bandwidth_Hz &&
           inputs.search_lo_start_Hz == defaults.search_lo_start_Hz &&
           inputs.search_lo_stop_Hz == defaults.search_lo_stop_Hz &&
           inputs.search_lo_step_Hz == defaults.search_lo_step_Hz &&
           inputs.search_if_center_start_Hz == defaults.search_if_center_start_Hz &&
           inputs.search_if_center_stop_Hz == defaults.search_if_center_stop_Hz &&
           inputs.search_if_center_step_Hz == defaults.search_if_center_step_Hz &&
           inputs.search_max_evaluations == defaults.search_max_evaluations &&
           sameMask(inputs.phase_noise.mask, defaults.phase_noise.mask) &&
           sameBlockers(inputs.phase_noise.blockers, defaults.phase_noise.blockers) &&
           inputs.phase_noise.integration_low_Hz == defaults.phase_noise.integration_low_Hz &&
           inputs.phase_noise.integration_high_Hz == defaults.phase_noise.integration_high_Hz &&
           inputs.phase_noise.spot_offset_Hz == defaults.phase_noise.spot_offset_Hz;
}

nlohmann::json frequencyPlanInputsToJson(const FrequencyPlanWidget::Inputs &inputs) {
    nlohmann::json mask = nlohmann::json::array();
    for (const auto &point : inputs.phase_noise.mask.points)
        mask.push_back({{"offset_Hz", point.offset_Hz}, {"level_dBcPerHz", point.level_dBcPerHz}});
    nlohmann::json blockers = nlohmann::json::array();
    for (const auto &blocker : inputs.phase_noise.blockers)
        blockers.push_back({{"offset_Hz", blocker.offset_Hz}, {"level_dBm", blocker.level_dBm}});

    return {{"format", kFrequencyPlanFormat},
            {"rf", {{"start_Hz", inputs.rf_start_Hz}, {"stop_Hz", inputs.rf_stop_Hz}}},
            {"lo_Hz", inputs.lo_Hz},
            {"side", sideName(inputs.side)},
            {"if_center_Hz", inputs.if_center_Hz},
            {"if_bandwidth_Hz", inputs.if_bandwidth_Hz},
            {"max_order", inputs.max_order},
            {"two_conversions", inputs.two_conversions},
            {"second_conversion",
             {{"lo_Hz", inputs.lo2_Hz},
              {"side", sideName(inputs.side2)},
              {"if_center_Hz", inputs.if2_center_Hz},
              {"if_bandwidth_Hz", inputs.if2_bandwidth_Hz}}},
            {"search",
             {{"lo_start_Hz", inputs.search_lo_start_Hz},
              {"lo_stop_Hz", inputs.search_lo_stop_Hz},
              {"lo_step_Hz", inputs.search_lo_step_Hz},
              {"if_center_start_Hz", inputs.search_if_center_start_Hz},
              {"if_center_stop_Hz", inputs.search_if_center_stop_Hz},
              {"if_center_step_Hz", inputs.search_if_center_step_Hz},
              {"max_evaluations", inputs.search_max_evaluations}}},
            {"phase_noise",
             {{"mask", mask},
              {"blockers", blockers},
              {"integration_low_Hz", inputs.phase_noise.integration_low_Hz},
              {"integration_high_Hz", inputs.phase_noise.integration_high_Hz},
              {"spot_offset_Hz", inputs.phase_noise.spot_offset_Hz}}}};
}

FrequencyPlanWidget::Inputs frequencyPlanInputsFromJson(const nlohmann::json &value,
                                                        std::string *diagnostic) {
    FrequencyPlanWidget::Inputs inputs;
    std::string problems;
    const auto note = [&](const std::string &message) { appendDiagnostic(problems, message); };
    if (!value.is_object()) {
        note("Frequency plan section must be a JSON object.");
        if (diagnostic)
            *diagnostic = problems;
        return inputs;
    }
    const auto format = value.find("format");
    if (format == value.end() || !format->is_number_integer() ||
        format->get<double>() != static_cast<double>(kFrequencyPlanFormat)) {
        note("Unsupported frequency plan section format.");
        if (diagnostic)
            *diagnostic = problems;
        return inputs;
    }

    const std::string context = "frequency_plan";
    if (const auto *rf = readObject(value, "rf", context, problems)) {
        readNumber(*rf, "start_Hz", inputs.rf_start_Hz, context + ".rf", problems);
        readNumber(*rf, "stop_Hz", inputs.rf_stop_Hz, context + ".rf", problems);
    }
    readNumber(value, "lo_Hz", inputs.lo_Hz, context, problems);
    readSide(value, "side", inputs.side, context, problems);
    readNumber(value, "if_center_Hz", inputs.if_center_Hz, context, problems);
    readNumber(value, "if_bandwidth_Hz", inputs.if_bandwidth_Hz, context, problems);
    readInt(value, "max_order", inputs.max_order, 1, 15, context, problems);
    readBool(value, "two_conversions", inputs.two_conversions, context, problems);

    if (const auto *second = readObject(value, "second_conversion", context, problems)) {
        readNumber(*second, "lo_Hz", inputs.lo2_Hz, context + ".second_conversion", problems);
        readSide(*second, "side", inputs.side2, context + ".second_conversion", problems);
        readNumber(*second, "if_center_Hz", inputs.if2_center_Hz, context + ".second_conversion",
                   problems);
        readNumber(*second, "if_bandwidth_Hz", inputs.if2_bandwidth_Hz,
                   context + ".second_conversion", problems);
    }
    if (const auto *search = readObject(value, "search", context, problems)) {
        readNumber(*search, "lo_start_Hz", inputs.search_lo_start_Hz, context + ".search",
                   problems);
        readNumber(*search, "lo_stop_Hz", inputs.search_lo_stop_Hz, context + ".search", problems);
        readNumber(*search, "lo_step_Hz", inputs.search_lo_step_Hz, context + ".search", problems);
        readNumber(*search, "if_center_start_Hz", inputs.search_if_center_start_Hz,
                   context + ".search", problems);
        readNumber(*search, "if_center_stop_Hz", inputs.search_if_center_stop_Hz,
                   context + ".search", problems);
        readNumber(*search, "if_center_step_Hz", inputs.search_if_center_step_Hz,
                   context + ".search", problems);
        readInt(*search, "max_evaluations", inputs.search_max_evaluations, 1, kMaxSearchEvaluations,
                context + ".search", problems);
    }
    if (const auto *phase = readObject(value, "phase_noise", context, problems)) {
        readMask(*phase, inputs.phase_noise.mask, problems);
        readBlockers(*phase, inputs.phase_noise.blockers, problems);
        readNumber(*phase, "integration_low_Hz", inputs.phase_noise.integration_low_Hz,
                   context + ".phase_noise", problems);
        readNumber(*phase, "integration_high_Hz", inputs.phase_noise.integration_high_Hz,
                   context + ".phase_noise", problems);
        readNumber(*phase, "spot_offset_Hz", inputs.phase_noise.spot_offset_Hz,
                   context + ".phase_noise", problems);
    }
    if (diagnostic)
        *diagnostic = problems;
    return inputs;
}
