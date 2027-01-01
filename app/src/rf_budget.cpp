#include "rf_budget.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace {

constexpr std::size_t kMaxRfBudgetNameLength = 64;

char asciiLower(char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; }

bool namesEqual(std::string_view left, std::string_view right) {
    if (left.size() != right.size())
        return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (asciiLower(left[i]) != asciiLower(right[i]))
            return false;
    }
    return true;
}

std::string trimAsciiWhitespace(const std::string &text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\n' ||
                           text[begin] == '\r'))
        ++begin;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\n' ||
                           text[end - 1] == '\r'))
        --end;
    return text.substr(begin, end - begin);
}

const RfBudgetStageType *stageTypeInfo(std::string_view type) {
    for (const auto &entry : rfBudgetStageTypes()) {
        if (entry.type == type)
            return &entry;
    }
    return nullptr;
}

std::optional<std::string> nameError(const std::string &name, const char *kind) {
    const std::string label = std::string(kind) + " name ";
    if (name != trimAsciiWhitespace(name))
        return label + "must not have leading or trailing spaces.";
    if (name.empty())
        return label + "must not be empty.";
    if (name.size() > kMaxRfBudgetNameLength)
        return label + "must be at most 64 characters.";
    if (name.find('#') != std::string::npos)
        return label + "must not contain '#'.";
    return std::nullopt;
}

// Every stage reference (feed, output, mode override) names a stage exactly, as the cascade
// walk compares names exactly; a case-different reference would validate but never be followed.
std::optional<std::size_t> findStageIndexExact(const RfBudget &budget, const std::string &name) {
    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        if (budget.stages[i].name == name)
            return i;
    }
    return std::nullopt;
}

RfBudget invalidBudget(const std::string &reason) {
    RfBudget budget;
    budget.invalid_reason = reason;
    return budget;
}

// Object key order is not part of a parameter's meaning; compare by content.
bool jsonContentEqual(const nlohmann::ordered_json &left, const nlohmann::ordered_json &right) {
    // A null parameter set and an empty object both mean "no parameters".
    const auto absent = [](const nlohmann::ordered_json &value) {
        return value.is_null() || (value.is_object() && value.empty());
    };
    if (absent(left) && absent(right))
        return true;
    // 20 and 20.0 are the same parameter value; only the JSON number type differs.
    if (left.is_number() && right.is_number())
        return left.get<long double>() == right.get<long double>();
    if (left.type() != right.type())
        return false;
    if (left.is_object()) {
        if (left.size() != right.size())
            return false;
        for (auto it = left.begin(); it != left.end(); ++it) {
            const auto other = right.find(it.key());
            if (other == right.end() || !jsonContentEqual(it.value(), *other))
                return false;
        }
        return true;
    }
    if (left.is_array()) {
        if (left.size() != right.size())
            return false;
        for (std::size_t i = 0; i < left.size(); ++i) {
            if (!jsonContentEqual(left[i], right[i]))
                return false;
        }
        return true;
    }
    return left == right;
}

bool nonNegativeInteger(const nlohmann::json &value, long long &out) {
    if (!value.is_number_integer() && !value.is_number_unsigned())
        return false;
    if (value.is_number_unsigned()) {
        const auto unsigned_value = value.get<unsigned long long>();
        if (unsigned_value > static_cast<unsigned long long>(std::numeric_limits<long long>::max()))
            return false;
        out = static_cast<long long>(unsigned_value);
        return out >= 0;
    }
    out = value.get<long long>();
    return out >= 0;
}

} // namespace

const std::vector<RfBudgetStageType> &rfBudgetStageTypes() {
    static const std::vector<RfBudgetStageType> types = {
        {"amplifier", 1, 1},
        {"attenuator", 1, 1},
        {"filter", 1, 1},
        {"coax", 1, 1},
        {"equalizer", 1, 1},
        {"splitter", 1, 2},
        {"splitter_1to4", 1, 4},
        {"combiner", 2, 1},
        {"combiner_4to1", 4, 1},
        {"s21_profile", 1, 1},
        {"rf_switch_spdt", 1, 2},
        {"rf_switch_spdt_2to1", 2, 1},
        {"rf_switch_sp3t_1to3", 1, 3},
        {"rf_switch_sp3t_3to1", 3, 1},
        {"rf_switch_sp4t_1to4", 1, 4},
        {"rf_switch_sp4t_4to1", 4, 1},
        {"digital_step_attenuator", 1, 1},
        {"mixer", 1, 1},
        {"adc", 1, 1},
        {"antenna", 1, 1},
    };
    return types;
}

bool isRfBudgetMixerSettingKey(std::string_view key) {
    return key == "iip3_dBm" || key == "image_rejection_dB" || key == "sideband" ||
           key == "spur_mode" || key == "spur_order_limit" || key == "lo_if_isolation_dB" ||
           key == "rf_if_isolation_dB";
}

bool RfBudgetStage::operator==(const RfBudgetStage &other) const {
    return name == other.name && type == other.type && source == other.source &&
           part_number == other.part_number && inputs == other.inputs &&
           jsonContentEqual(params, other.params);
}

bool RfBudget::empty() const {
    return stages.empty() && outputs.empty() && modes.empty() && invalid_reason.empty();
}

std::optional<std::string> validateRfBudget(const RfBudget &budget) {
    if (budget.stages.size() > kMaxRfBudgetStages)
        return "At most 32 stages are allowed.";
    if (budget.outputs.size() > kMaxRfBudgetOutputs)
        return "At most 8 outputs are allowed.";
    if (budget.modes.size() > kMaxRfBudgetModeRecords)
        return "At most 64 mode records are allowed.";
    if (budget.blockers.size() > kMaxRfBudgetBlockers)
        return "At most 16 phase-noise blockers are allowed.";
    for (std::size_t i = 0; i < budget.blockers.size(); ++i) {
        const RfBudgetBlocker &blocker = budget.blockers[i];
        const std::string prefix = "Blocker " + std::to_string(i + 1) + ": ";
        if (!std::isfinite(blocker.offset_Hz) || !(blocker.offset_Hz > 0.0))
            return prefix + "Offset must be positive and finite.";
        if (!std::isfinite(blocker.level_dBm))
            return prefix + "Level must be finite.";
    }
    if (budget.point_count < kMinRfBudgetPoints || budget.point_count > kMaxRfBudgetPoints)
        return "Point count must be between 2 and 401.";
    if (budget.outputs.empty())
        return "The budget needs at least one output.";

    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        const RfBudgetStage &stage = budget.stages[i];
        if (auto reason = nameError(stage.name, "Stage"))
            return reason;
        for (std::size_t earlier = 0; earlier < i; ++earlier) {
            if (namesEqual(budget.stages[earlier].name, stage.name))
                return "A stage named '" + stage.name + "' already exists.";
        }
    }
    for (std::size_t i = 0; i < budget.outputs.size(); ++i) {
        const RfBudgetOutput &output = budget.outputs[i];
        if (auto reason = nameError(output.name, "Output"))
            return reason;
        for (std::size_t earlier = 0; earlier < i; ++earlier) {
            if (namesEqual(budget.outputs[earlier].name, output.name))
                return "An output named '" + output.name + "' already exists.";
        }
    }

    for (const RfBudgetStage &stage : budget.stages) {
        const RfBudgetStageType *type = stageTypeInfo(stage.type);
        if (!type)
            return "Stage type '" + stage.type + "' is not supported in a budget.";
        if (stage.source == RfBudgetStageSource::Library) {
            if (stage.part_number.empty())
                return "Stage '" + stage.name + "' is a library stage and needs a part number.";
            for (auto it = stage.params.begin(); it != stage.params.end(); ++it) {
                // A library mixer may carry its budget-only settings; its LO, gain, and NF come
                // from the part.
                if (stage.type == "mixer" && isRfBudgetMixerSettingKey(it.key()))
                    continue;
                return "Stage '" + stage.name + "' is a library stage and takes no params.";
            }
        } else if (!stage.part_number.empty()) {
            return "Stage '" + stage.name + "' is idealized and takes no part number.";
        }

        const std::size_t declared_inputs = static_cast<std::size_t>(type->inputs);
        if (stage.inputs.size() != declared_inputs)
            return "Stage '" + stage.name + "' needs " + std::to_string(type->inputs) +
                   " input feeds.";
        bool any_fed = false;
        for (std::size_t port = 0; port < stage.inputs.size(); ++port) {
            const std::string port_text = std::to_string(port);
            const std::optional<RfBudgetFeed> &feed = stage.inputs[port];
            if (!feed) {
                if (declared_inputs == 1)
                    return "Stage '" + stage.name + "' input " + port_text + " is not fed.";
                continue;
            }
            any_fed = true;
            if (!feed->stage)
                continue;
            const auto source_index = findStageIndexExact(budget, *feed->stage);
            if (!source_index)
                return "Stage '" + stage.name + "' input " + port_text +
                       " is fed from unknown stage '" + *feed->stage + "'.";
            const RfBudgetStage &source = budget.stages[*source_index];
            if (source.name == stage.name)
                return "Stage '" + stage.name + "' feeds itself.";
            const RfBudgetStageType *source_type = stageTypeInfo(source.type);
            const int source_outputs = source_type ? source_type->outputs : 0;
            if (feed->port < 0 || feed->port >= source_outputs)
                return "Stage '" + stage.name + "' input " + port_text + " is fed from port " +
                       std::to_string(feed->port) + " of stage '" + source.name + "', which has " +
                       std::to_string(source_outputs) + " outputs.";
        }
        if (declared_inputs > 1 && !any_fed)
            return "Stage '" + stage.name + "' has no fed input.";
    }

    std::size_t input_feeds = 0;
    std::size_t root = budget.stages.size();
    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        for (const auto &feed : budget.stages[i].inputs) {
            if (feed && !feed->stage) {
                ++input_feeds;
                root = i;
            }
        }
    }
    if (input_feeds != 1)
        return "Exactly one stage input must be fed from the budget input.";

    // Consumers per output port, over stage feeds and outputs alike, plus the
    // consumer edges used by the loop walk. Outputs that cannot resolve are
    // left out here and refused by the output checks below.
    std::map<std::pair<std::size_t, int>, int> consumption;
    std::vector<std::vector<std::size_t>> consumers(budget.stages.size());
    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        for (const auto &feed : budget.stages[i].inputs) {
            if (!feed || !feed->stage)
                continue;
            const auto source_index = findStageIndexExact(budget, *feed->stage);
            if (!source_index)
                continue;
            ++consumption[{*source_index, feed->port}];
            consumers[*source_index].push_back(i);
        }
    }
    for (const RfBudgetOutput &output : budget.outputs) {
        const auto stage_index = findStageIndexExact(budget, output.stage);
        if (!stage_index)
            continue;
        const RfBudgetStageType *type = stageTypeInfo(budget.stages[*stage_index].type);
        const int outputs = type ? type->outputs : 0;
        if (output.port < 0 || output.port >= outputs)
            continue;
        ++consumption[{*stage_index, output.port}];
    }

    enum class Mark { Unvisited, OnPath, Done };
    std::vector<Mark> marks(budget.stages.size(), Mark::Unvisited);
    std::optional<std::string> loop_reason;
    std::function<void(std::size_t)> visit = [&](std::size_t index) {
        marks[index] = Mark::OnPath;
        for (const std::size_t consumer : consumers[index]) {
            if (loop_reason)
                return;
            if (marks[consumer] == Mark::OnPath) {
                loop_reason =
                    "The stages form a loop through '" + budget.stages[consumer].name + "'.";
                return;
            }
            if (marks[consumer] == Mark::Unvisited)
                visit(consumer);
            if (loop_reason)
                return;
        }
        marks[index] = Mark::Done;
    };
    visit(root);
    if (loop_reason)
        return loop_reason;

    // std::map order makes the first over-consumed port deterministic: stage, then port.
    for (const auto &[port, count] : consumption) {
        if (count < 2)
            continue;
        return "Port " + std::to_string(port.second) + " of stage '" +
               budget.stages[port.first].name + "' feeds more than one input or output.";
    }

    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        if (marks[i] == Mark::Unvisited)
            return "Stage '" + budget.stages[i].name + "' is not reached from the budget input.";
    }

    for (const RfBudgetOutput &output : budget.outputs) {
        const auto stage_index = findStageIndexExact(budget, output.stage);
        if (!stage_index)
            return "Output '" + output.name + "' reads unknown stage '" + output.stage + "'.";
        const RfBudgetStage &stage = budget.stages[*stage_index];
        const RfBudgetStageType *type = stageTypeInfo(stage.type);
        const int outputs = type ? type->outputs : 0;
        if (output.port < 0 || output.port >= outputs)
            return "Output '" + output.name + "' reads port " + std::to_string(output.port) +
                   " of stage '" + stage.name + "', which has " + std::to_string(outputs) +
                   " outputs.";
    }

    for (std::size_t i = 0; i < budget.modes.size(); ++i) {
        const RfBudgetModeRecord &record = budget.modes[i];
        const std::string mode_text = std::to_string(record.mode_id);
        if (record.mode_id == 0)
            return "Mode id 0 is not valid.";
        for (std::size_t earlier = 0; earlier < i; ++earlier) {
            if (budget.modes[earlier].mode_id == record.mode_id)
                return "Mode id " + mode_text + " has two budget records.";
        }
        for (const auto &[stage_name, overrides] : record.overrides) {
            if (!findStageIndexExact(budget, stage_name))
                return "Mode " + mode_text + " overrides unknown stage '" + stage_name + "'.";
            for (const auto &[key, value] : overrides) {
                if (!std::isfinite(value))
                    return "Mode " + mode_text + " override '" + stage_name + "." + key +
                           "' must be a finite number.";
            }
        }
    }
    return std::nullopt;
}

nlohmann::json rfBudgetToJson(const RfBudget &budget) {
    if (!budget.invalid_reason.empty())
        return {{"invalid_configuration", true}, {"diagnostic", budget.invalid_reason}};

    nlohmann::json stages = nlohmann::json::array();
    for (const RfBudgetStage &stage : budget.stages) {
        const bool library = stage.source == RfBudgetStageSource::Library;
        nlohmann::json encoded = {{"name", stage.name},
                                  {"type", stage.type},
                                  {"source", library ? "library" : "idealized"}};
        if (library) {
            encoded["part_number"] = stage.part_number;
            // A library mixer keeps its mixer settings in params; every other library stage
            // takes no params.
            if (!stage.params.is_null() && !stage.params.empty())
                encoded["params"] = nlohmann::json(stage.params);
        } else
            encoded["params"] =
                stage.params.is_null() ? nlohmann::json::object() : nlohmann::json(stage.params);
        nlohmann::json inputs = nlohmann::json::array();
        for (const auto &feed : stage.inputs) {
            if (!feed) {
                inputs.push_back(nullptr);
                continue;
            }
            if (!feed->stage) {
                inputs.push_back({{"from", "input"}});
                continue;
            }
            inputs.push_back({{"from", "stage"}, {"stage", *feed->stage}, {"port", feed->port}});
        }
        encoded["inputs"] = std::move(inputs);
        stages.push_back(std::move(encoded));
    }

    nlohmann::json outputs = nlohmann::json::array();
    for (const RfBudgetOutput &output : budget.outputs)
        outputs.push_back({{"name", output.name}, {"stage", output.stage}, {"port", output.port}});

    nlohmann::json modes = nlohmann::json::array();
    for (const RfBudgetModeRecord &record : budget.modes) {
        nlohmann::json overrides = nlohmann::json::object();
        for (const auto &[stage_name, values] : record.overrides) {
            nlohmann::json encoded_values = nlohmann::json::object();
            for (const auto &[key, value] : values)
                encoded_values[key] = value;
            overrides[stage_name] = std::move(encoded_values);
        }
        modes.push_back({{"mode_id", record.mode_id}, {"overrides", std::move(overrides)}});
    }

    nlohmann::json blockers = nlohmann::json::array();
    for (const RfBudgetBlocker &blocker : budget.blockers)
        blockers.push_back({{"offset_Hz", blocker.offset_Hz}, {"level_dBm", blocker.level_dBm}});

    return {{"format", kRfBudgetFormat},   {"point_count", budget.point_count},
            {"stages", std::move(stages)}, {"outputs", std::move(outputs)},
            {"modes", std::move(modes)},   {"blockers", std::move(blockers)}};
}

RfBudget rfBudgetFromJson(const nlohmann::json &value) {
    if (!value.is_object())
        return invalidBudget("RF budget must be a JSON object.");
    if (value.contains("invalid_configuration")) {
        if (value["invalid_configuration"].is_boolean() &&
            value["invalid_configuration"].get<bool>()) {
            if (value.contains("diagnostic") && value["diagnostic"].is_string() &&
                !value["diagnostic"].get<std::string>().empty())
                return invalidBudget(value["diagnostic"].get<std::string>());
            return invalidBudget("Saved RF budget is marked invalid.");
        }
        return invalidBudget("RF budget contains a malformed invalid marker.");
    }

    RfBudget budget;
    bool supported_format = false;
    std::string format_text = "null";
    if (value.contains("format")) {
        const auto &format = value["format"];
        if (format.is_number_integer() || format.is_number_unsigned()) {
            const long long number = format.get<long long>();
            supported_format = number == kRfBudgetFormat;
            format_text = std::to_string(number);
        } else {
            format_text = format.dump();
        }
    }
    if (!supported_format)
        return invalidBudget("Unsupported RF budget format " + format_text + ".");

    if (value.contains("point_count")) {
        long long points = 0;
        if (!nonNegativeInteger(value["point_count"], points))
            return invalidBudget("Point count must be an integer.");
        if (points < kMinRfBudgetPoints || points > kMaxRfBudgetPoints)
            return invalidBudget("Point count must be between 2 and 401.");
        budget.point_count = static_cast<int>(points);
    }

    if (value.contains("stages")) {
        if (!value["stages"].is_array())
            return invalidBudget("RF budget stages must be a list.");
        std::size_t stage_index = 0;
        for (const auto &json_stage : value["stages"]) {
            const std::string prefix = "Stage " + std::to_string(stage_index + 1) + ": ";
            ++stage_index;
            if (!json_stage.is_object())
                return invalidBudget(prefix + "Stage must be a JSON object.");
            RfBudgetStage stage;
            if (!json_stage.contains("name") || !json_stage["name"].is_string())
                return invalidBudget(prefix + "Stage name must be a string.");
            stage.name = json_stage["name"].get<std::string>();
            if (!json_stage.contains("type") || !json_stage["type"].is_string())
                return invalidBudget(prefix + "Stage type must be a string.");
            stage.type = json_stage["type"].get<std::string>();
            if (json_stage.contains("source")) {
                if (!json_stage["source"].is_string())
                    return invalidBudget(prefix + "Stage source must be 'library' or 'idealized'.");
                const std::string source = json_stage["source"].get<std::string>();
                if (source == "library") {
                    stage.source = RfBudgetStageSource::Library;
                } else if (source == "idealized") {
                    stage.source = RfBudgetStageSource::Idealized;
                } else {
                    return invalidBudget(prefix + "Stage source must be 'library' or 'idealized'.");
                }
            }
            if (json_stage.contains("part_number")) {
                if (!json_stage["part_number"].is_string())
                    return invalidBudget(prefix + "Part number must be a string.");
                stage.part_number = json_stage["part_number"].get<std::string>();
            }
            if (json_stage.contains("params") && !json_stage["params"].is_null()) {
                if (!json_stage["params"].is_object())
                    return invalidBudget(prefix + "Stage params must be a JSON object.");
                stage.params = nlohmann::ordered_json(json_stage["params"]);
            }
            if (json_stage.contains("inputs") && !json_stage["inputs"].is_null()) {
                if (!json_stage["inputs"].is_array())
                    return invalidBudget(prefix + "Stage inputs must be a list.");
                std::size_t input_index = 0;
                for (const auto &json_input : json_stage["inputs"]) {
                    const std::string input_prefix =
                        prefix + "Stage input " + std::to_string(input_index) + ": ";
                    ++input_index;
                    if (json_input.is_null()) {
                        stage.inputs.push_back(std::nullopt);
                        continue;
                    }
                    if (!json_input.is_object())
                        return invalidBudget(input_prefix + "must be a JSON object.");
                    RfBudgetFeed feed;
                    if (!json_input.contains("from") || !json_input["from"].is_string())
                        return invalidBudget(input_prefix + "'from' must be 'input' or 'stage'.");
                    const std::string from = json_input["from"].get<std::string>();
                    if (from == "input") {
                        feed.stage = std::nullopt;
                    } else if (from == "stage") {
                        if (!json_input.contains("stage") || !json_input["stage"].is_string())
                            return invalidBudget(input_prefix + "stage must be a string.");
                        feed.stage = json_input["stage"].get<std::string>();
                    } else {
                        return invalidBudget(input_prefix + "'from' must be 'input' or 'stage'.");
                    }
                    if (json_input.contains("port")) {
                        long long port = 0;
                        // A value above int range would wrap in the cast and pass the port check.
                        if (!nonNegativeInteger(json_input["port"], port) ||
                            port > std::numeric_limits<int>::max())
                            return invalidBudget(input_prefix +
                                                 "port must be a non-negative integer.");
                        feed.port = static_cast<int>(port);
                    }
                    stage.inputs.push_back(std::move(feed));
                }
            }
            budget.stages.push_back(std::move(stage));
        }
    }

    if (value.contains("outputs")) {
        if (!value["outputs"].is_array())
            return invalidBudget("RF budget outputs must be a list.");
        std::size_t output_index = 0;
        for (const auto &json_output : value["outputs"]) {
            const std::string prefix = "Output " + std::to_string(output_index + 1) + ": ";
            ++output_index;
            if (!json_output.is_object())
                return invalidBudget(prefix + "Output must be a JSON object.");
            RfBudgetOutput output;
            if (!json_output.contains("name") || !json_output["name"].is_string())
                return invalidBudget(prefix + "Output name must be a string.");
            output.name = json_output["name"].get<std::string>();
            if (!json_output.contains("stage") || !json_output["stage"].is_string())
                return invalidBudget(prefix + "Output stage must be a string.");
            output.stage = json_output["stage"].get<std::string>();
            if (json_output.contains("port")) {
                long long port = 0;
                // A value above int range would wrap in the cast and pass the port check.
                if (!nonNegativeInteger(json_output["port"], port) ||
                    port > std::numeric_limits<int>::max())
                    return invalidBudget(prefix + "Output port must be a non-negative integer.");
                output.port = static_cast<int>(port);
            }
            budget.outputs.push_back(std::move(output));
        }
    }

    if (value.contains("modes")) {
        if (!value["modes"].is_array())
            return invalidBudget("RF budget modes must be a list.");
        std::size_t mode_index = 0;
        for (const auto &json_mode : value["modes"]) {
            const std::string prefix = "Mode " + std::to_string(mode_index + 1) + ": ";
            ++mode_index;
            if (!json_mode.is_object())
                return invalidBudget(prefix + "Mode must be a JSON object.");
            RfBudgetModeRecord record;
            if (json_mode.contains("mode_id")) {
                long long mode_id = 0;
                if (!nonNegativeInteger(json_mode["mode_id"], mode_id) ||
                    mode_id > static_cast<long long>(std::numeric_limits<std::uint32_t>::max()))
                    return invalidBudget(prefix + "Mode id must be a non-negative integer.");
                record.mode_id = static_cast<std::uint32_t>(mode_id);
            }
            if (json_mode.contains("overrides") && !json_mode["overrides"].is_null()) {
                if (!json_mode["overrides"].is_object())
                    return invalidBudget(prefix + "Overrides must be a JSON object.");
                for (auto it = json_mode["overrides"].begin(); it != json_mode["overrides"].end();
                     ++it) {
                    if (!it.value().is_object())
                        return invalidBudget(prefix + "Overrides for '" + it.key() +
                                             "' must be a JSON object.");
                    for (auto value_it = it.value().begin(); value_it != it.value().end();
                         ++value_it) {
                        if (!value_it.value().is_number())
                            return invalidBudget(prefix + "Override '" + it.key() + "." +
                                                 value_it.key() + "' must be a number.");
                        record.overrides[it.key()][value_it.key()] = value_it.value().get<double>();
                    }
                }
            }
            budget.modes.push_back(std::move(record));
        }
    }

    if (value.contains("blockers")) {
        if (!value["blockers"].is_array())
            return invalidBudget("RF budget blockers must be a list.");
        std::size_t blocker_index = 0;
        for (const auto &json_blocker : value["blockers"]) {
            const std::string prefix = "Blocker " + std::to_string(blocker_index + 1) + ": ";
            ++blocker_index;
            if (!json_blocker.is_object())
                return invalidBudget(prefix + "Blocker must be a JSON object.");
            RfBudgetBlocker blocker;
            if (!json_blocker.contains("offset_Hz") || !json_blocker["offset_Hz"].is_number())
                return invalidBudget(prefix + "Offset must be a number.");
            if (!json_blocker.contains("level_dBm") || !json_blocker["level_dBm"].is_number())
                return invalidBudget(prefix + "Level must be a number.");
            blocker.offset_Hz = json_blocker["offset_Hz"].get<double>();
            blocker.level_dBm = json_blocker["level_dBm"].get<double>();
            budget.blockers.push_back(blocker);
        }
    }

    // A well-formed table is returned even when validateRfBudget() refuses it: the view builds
    // a budget one stage at a time, and those intermediate states must survive a reload. The
    // view shows the live refusal, and the agent tool validates explicitly.
    return budget;
}

const RfBudgetModeRecord *findRfBudgetModeRecord(const RfBudget &budget, std::uint32_t mode_id) {
    for (const auto &record : budget.modes) {
        if (record.mode_id == mode_id)
            return &record;
    }
    return nullptr;
}

RfBudgetModeRecord *findRfBudgetModeRecord(RfBudget &budget, std::uint32_t mode_id) {
    for (auto &record : budget.modes) {
        if (record.mode_id == mode_id)
            return &record;
    }
    return nullptr;
}

namespace {

std::string uniqueName(const std::function<bool(std::string_view)> &taken, const char *prefix) {
    for (std::size_t index = 1;; ++index) {
        std::string candidate = std::string(prefix) + " " + std::to_string(index);
        if (!taken(candidate))
            return candidate;
    }
}

bool anyBudgetInputFeed(const RfBudget &budget) {
    for (const RfBudgetStage &stage : budget.stages) {
        for (const auto &feed : stage.inputs) {
            if (feed && !feed->stage)
                return true;
        }
    }
    return false;
}

bool stageNameTaken(const RfBudget &budget, std::string_view name, std::size_t except_index) {
    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        if (i != except_index && namesEqual(budget.stages[i].name, name))
            return true;
    }
    return false;
}

} // namespace

bool addRfBudgetStage(RfBudget &budget, std::string_view type, std::string &error) {
    const RfBudgetStageType *info = stageTypeInfo(type);
    if (!info) {
        error = "Stage type '" + std::string(type) + "' is not supported in a budget.";
        return false;
    }
    if (budget.stages.size() >= kMaxRfBudgetStages) {
        error = "At most 32 stages are allowed.";
        return false;
    }

    RfBudgetStage stage;
    stage.name = uniqueName(
        [&budget](std::string_view name) {
            return stageNameTaken(budget, name, budget.stages.size());
        },
        "Stage");
    stage.type = std::string(type);
    stage.source = RfBudgetStageSource::Idealized;
    stage.inputs.assign(static_cast<std::size_t>(info->inputs), std::nullopt);
    if (info->inputs > 0 && !anyBudgetInputFeed(budget))
        stage.inputs[0] = RfBudgetFeed{std::nullopt, 0};
    budget.stages.push_back(std::move(stage));
    error.clear();
    return true;
}

bool renameRfBudgetStage(RfBudget &budget, std::size_t index, std::string_view name,
                         std::string &error) {
    if (index >= budget.stages.size()) {
        error = "Stage index is out of range.";
        return false;
    }
    const std::string new_name(name);
    if (auto reason = nameError(new_name, "Stage")) {
        error = *reason;
        return false;
    }
    RfBudgetStage &stage = budget.stages[index];
    if (stage.name == new_name) {
        error.clear();
        return true;
    }
    if (stageNameTaken(budget, new_name, index)) {
        error = "A stage named '" + new_name + "' already exists.";
        return false;
    }

    const std::string old_name = stage.name;
    stage.name = new_name;
    for (RfBudgetStage &other : budget.stages) {
        for (auto &feed : other.inputs) {
            if (feed && feed->stage && *feed->stage == old_name)
                feed->stage = new_name;
        }
    }
    for (RfBudgetOutput &output : budget.outputs) {
        if (output.stage == old_name)
            output.stage = new_name;
    }
    for (RfBudgetModeRecord &record : budget.modes) {
        auto node = record.overrides.extract(old_name);
        if (node.empty())
            continue;
        node.key() = new_name;
        record.overrides.insert(std::move(node));
    }
    error.clear();
    return true;
}

bool renameRfBudgetOutput(RfBudget &budget, std::size_t index, std::string_view name,
                          std::string &error) {
    if (index >= budget.outputs.size()) {
        error = "Output index is out of range.";
        return false;
    }
    const std::string new_name(name);
    if (auto reason = nameError(new_name, "Output")) {
        error = *reason;
        return false;
    }
    if (budget.outputs[index].name == new_name) {
        error.clear();
        return true;
    }
    for (std::size_t other = 0; other < budget.outputs.size(); ++other) {
        if (other != index && namesEqual(budget.outputs[other].name, new_name)) {
            error = "An output named '" + new_name + "' already exists.";
            return false;
        }
    }
    budget.outputs[index].name = new_name;
    error.clear();
    return true;
}

bool removeRfBudgetStage(RfBudget &budget, std::size_t index) {
    if (index >= budget.stages.size())
        return false;
    const std::string name = budget.stages[index].name;
    budget.stages.erase(budget.stages.begin() + static_cast<std::ptrdiff_t>(index));
    for (RfBudgetStage &stage : budget.stages) {
        for (auto &feed : stage.inputs) {
            if (feed && feed->stage && *feed->stage == name)
                feed.reset();
        }
    }
    std::erase_if(budget.outputs,
                  [&name](const RfBudgetOutput &output) { return output.stage == name; });
    for (RfBudgetModeRecord &record : budget.modes)
        record.overrides.erase(name);
    return true;
}

void setRfBudgetStageType(RfBudget &budget, std::size_t index, std::string_view type) {
    if (index >= budget.stages.size())
        return;
    const RfBudgetStageType *info = stageTypeInfo(type);
    if (!info)
        return;
    RfBudgetStage &stage = budget.stages[index];
    if (stage.type == type)
        return;
    stage.type = std::string(type);
    stage.inputs.resize(static_cast<std::size_t>(info->inputs));
    stage.params = nlohmann::ordered_json::object();
    stage.part_number.clear();

    // Feeds and outputs that name an output port the new type lacks can never be followed
    // again. The per-mode overrides keep keys from the old type, which the evaluator refuses.
    for (RfBudgetStage &other : budget.stages) {
        for (auto &feed : other.inputs) {
            if (feed && feed->stage && *feed->stage == stage.name && feed->port >= info->outputs)
                feed.reset();
        }
    }
    std::erase_if(budget.outputs, [&stage, info](const RfBudgetOutput &output) {
        return output.stage == stage.name && output.port >= info->outputs;
    });
    for (RfBudgetModeRecord &record : budget.modes)
        record.overrides.erase(stage.name);
}

bool addRfBudgetOutput(RfBudget &budget, std::size_t stage_index, int port, std::string &error) {
    if (stage_index >= budget.stages.size()) {
        error = "Stage index is out of range.";
        return false;
    }
    if (budget.outputs.size() >= kMaxRfBudgetOutputs) {
        error = "At most 8 outputs are allowed.";
        return false;
    }
    const RfBudgetStage &stage = budget.stages[stage_index];
    const RfBudgetStageType *info = stageTypeInfo(stage.type);
    const int outputs = info ? info->outputs : 0;
    if (port < 0 || port >= outputs) {
        error = "Output port must be between 0 and " + std::to_string(outputs - 1) + ".";
        return false;
    }
    RfBudgetOutput output;
    output.name = uniqueName(
        [&budget](std::string_view name) {
            for (const auto &existing : budget.outputs) {
                if (namesEqual(existing.name, name))
                    return true;
            }
            return false;
        },
        "OUT");
    output.stage = stage.name;
    output.port = port;
    budget.outputs.push_back(std::move(output));
    error.clear();
    return true;
}

bool removeRfBudgetOutput(RfBudget &budget, std::size_t index) {
    if (index >= budget.outputs.size())
        return false;
    budget.outputs.erase(budget.outputs.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

RfBudgetModeRecord &ensureRfBudgetModeRecord(RfBudget &budget, std::uint32_t mode_id) {
    for (RfBudgetModeRecord &record : budget.modes) {
        if (record.mode_id == mode_id)
            return record;
    }
    budget.modes.push_back(RfBudgetModeRecord{mode_id, {}});
    return budget.modes.back();
}

void eraseRfBudgetModeRecord(RfBudget &budget, std::uint32_t mode_id) {
    std::erase_if(budget.modes, [mode_id](const RfBudgetModeRecord &record) {
        return record.mode_id == mode_id;
    });
}

void setRfBudgetOverride(RfBudget &budget, std::uint32_t mode_id, const std::string &stage,
                         const std::string &key, double value) {
    ensureRfBudgetModeRecord(budget, mode_id).overrides[stage][key] = value;
}

bool eraseRfBudgetOverride(RfBudget &budget, std::uint32_t mode_id, const std::string &stage,
                           const std::string &key) {
    for (RfBudgetModeRecord &record : budget.modes) {
        if (record.mode_id != mode_id)
            continue;
        const auto stage_it = record.overrides.find(stage);
        if (stage_it == record.overrides.end())
            return false;
        const bool erased = stage_it->second.erase(key) > 0;
        if (stage_it->second.empty())
            record.overrides.erase(stage_it);
        return erased;
    }
    return false;
}
