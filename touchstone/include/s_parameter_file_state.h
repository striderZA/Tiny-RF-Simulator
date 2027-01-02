#pragma once

#include "component_interface.h"
#include "s_parameter_data.h"

#include <memory>

// The Touchstone data an S-parameter engine holds, pinned by captureFileBackedState() so that
// restoreFileBackedState() reinstates it without reading the file again.
struct SParamFileState : FileBackedState {
    SParameterData data;
    bool mode = false;

    nlohmann::json toJson() const override {
        return nlohmann::json{{"kind", "sparam"}, {"mode", mode}, {"data", data.toJson()}};
    }
};

inline std::shared_ptr<const FileBackedState> captureSParamFile(const SParameterData &data,
                                                                bool mode) {
    auto state = std::make_shared<SParamFileState>();
    state->data = data;
    state->mode = mode;
    return state;
}

inline void restoreSParamFile(const FileBackedState &state, SParameterData &data, bool &mode) {
    const auto &pinned = static_cast<const SParamFileState &>(state);
    data = pinned.data;
    mode = pinned.mode;
}

// Parses the file-backed fields shared by SParamFileState and engine-specific extensions
// (AmplifierFileState). `mode` and `data` must be present and valid.
inline bool parseSParamFileFields(const nlohmann::json &json, SParameterData &data, bool &mode) {
    if (!json.is_object())
        return false;
    const auto mode_it = json.find("mode");
    const auto data_it = json.find("data");
    if (mode_it == json.end() || !mode_it->is_boolean() || data_it == json.end())
        return false;
    SParameterData parsed;
    if (!parsed.fromJson(*data_it))
        return false;
    data = std::move(parsed);
    mode = mode_it->get<bool>();
    return true;
}

inline std::shared_ptr<const FileBackedState> sparamFileStateFromJson(const nlohmann::json &json) {
    if (!json.is_object())
        return nullptr;
    const auto kind = json.find("kind");
    if (kind == json.end() || !kind->is_string() || kind->get<std::string>() != "sparam")
        return nullptr;
    auto state = std::make_shared<SParamFileState>();
    if (!parseSParamFileFields(json, state->data, state->mode))
        return nullptr;
    return state;
}
