#pragma once

#include "agent_args.h"

#include <cmath>
#include <nlohmann/json.hpp>
#include <string>

// Strict readers for ordered-JSON tool arguments and nested objects. Each reports
// INVALID_ARGUMENT at the supplied JSON pointer path.
namespace agent_values {

inline double number(const nlohmann::ordered_json &value, const std::string &path) {
    if (value.is_boolean() || !value.is_number())
        invalidAgentArgument(path, "expected a number");
    const double number = value.get<double>();
    if (!std::isfinite(number))
        invalidAgentArgument(path, "expected a finite number");
    return number;
}

inline int integer(const nlohmann::ordered_json &value, const std::string &path, int minimum,
                   int maximum) {
    if (value.is_boolean() || !(value.is_number_integer() || value.is_number_unsigned()))
        invalidAgentArgument(path, "expected an integer");
    const double number = value.get<double>();
    if (!std::isfinite(number) || number < static_cast<double>(minimum) ||
        number > static_cast<double>(maximum) || std::floor(number) != number)
        invalidAgentArgument(path, "expected an integer between " + std::to_string(minimum) +
                                       " and " + std::to_string(maximum));
    return static_cast<int>(number);
}

inline bool boolean(const nlohmann::ordered_json &value, const std::string &path) {
    if (!value.is_boolean())
        invalidAgentArgument(path, "expected a boolean");
    return value.get<bool>();
}

inline std::string string(const nlohmann::ordered_json &value, const std::string &path) {
    if (!value.is_string())
        invalidAgentArgument(path, "expected a string");
    return value.get<std::string>();
}

inline void object(const nlohmann::ordered_json &value, const std::string &path) {
    if (!value.is_object())
        invalidAgentArgument(path, "expected an object");
}

inline void array(const nlohmann::ordered_json &value, const std::string &path,
                  std::size_t maximum) {
    if (!value.is_array())
        invalidAgentArgument(path, "expected an array");
    if (value.size() > maximum)
        invalidAgentArgument(path, "expected at most " + std::to_string(maximum) + " entries");
}

inline void keys(const nlohmann::ordered_json &object, const std::string &path,
                 std::initializer_list<std::string_view> allowed) {
    checkMemberKeys(object, path, allowed);
}

} // namespace agent_values
