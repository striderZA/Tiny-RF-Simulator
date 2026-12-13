#pragma once

#include "component_type_registry.h"
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

class IComponentEngine;

// Serialized keys whose values name data files. Project load and library instantiation
// resolve and containment-check them, component authoring protects their files, and
// agent and inspector writes never set them.
inline constexpr const char *kPathParameterKeys[] = {"sparam_filepath", "sparam_path",
                                                     "amp_filepath", "ampf_filepath"};
// Array of per-state S-parameter mappings; each entry's "sparam_filepath" is a data-file path.
inline constexpr const char *kSparamStatesKey = "sparam_states";

// One data-file path string inside serialized component params. |state_entry| marks a
// sparam_states entry, which must never degrade to the ideal response when its path is refused.
struct PathParameterSlot {
    nlohmann::json *value;
    bool state_entry;
};

// Every string-valued data-file path in |params|: the kPathParameterKeys scalars, then each
// sparam_states[i].sparam_filepath. Non-object params yield none.
std::vector<PathParameterSlot> pathParameterSlots(nlohmann::json &params);

enum class ParamWriteStatus {
    Applied,
    Unchanged,
    UnknownComponent,
    UnknownKey,
    PathParamUnsupported,
    ReadOnly,
    TypeMismatch,
    EngineAdjusted,
    DeserializeFailed,
    RestoreFailed,
};

struct ParamChange {
    std::string path;
    nlohmann::json old_value, new_value;
};

struct ParamWriteResult {
    ParamWriteStatus status = ParamWriteStatus::Unchanged;
    std::string path, expected;
    std::vector<std::string> suggestions;
    nlohmann::json requested, stored;
    std::vector<ParamChange> also_changed;
    std::string error;

    bool ok() const;
};

ParamWriteResult applyComponentParams(IComponentEngine &engine,
                                      const std::vector<ParameterField> &state_fields,
                                      const nlohmann::ordered_json &params);

// One clause naming the key, for a refusal sentence: "unknown key 'gian_dB'", "'atten_dB' must be
// number from 0 to 100", "the engine changed 'preset_index' from 0 to 4",
// "'sparam_filepath' names a data file; idealized stages take no files". Empty when the write
// applied or changed nothing.
std::string paramWriteMessage(const ParamWriteResult &result);

// True when |candidate| (weakly canonicalized) lies inside |root|. Shared by
// the project-save path relativization and the load-boundary containment check.
bool pathWithinRoot(const std::filesystem::path &root, const std::filesystem::path &candidate);

// Rewrites data-file path parameters in |params|: relative paths resolve
// against the process CWD, then project-contained absolute paths become
// project-relative. Empty |project_dir| leaves |params| untouched.
void relativizeSparamParams(nlohmann::json &params, const std::filesystem::path &project_dir);
