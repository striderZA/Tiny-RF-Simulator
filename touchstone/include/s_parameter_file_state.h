#pragma once

#include "component_interface.h"
#include "s_parameter_data.h"

#include <memory>

// The Touchstone data an S-parameter engine holds, pinned by captureFileBackedState() so that
// restoreFileBackedState() reinstates it without reading the file again.
struct SParamFileState : FileBackedState {
    SParameterData data;
    bool mode = false;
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
