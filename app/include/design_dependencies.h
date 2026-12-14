#pragma once

#include <nlohmann/json_fwd.hpp>
#include <string>
#include <string_view>
#include <vector>

class ComponentLibrary;
struct RfBudget;
struct FlowSpec;
struct ExtensionManifest;

namespace design_report {
// Hashes disk artifacts and compares known loaded-file digests. Each live
// component record contains serialized `params` and a path-to-digest `loaded_files` map.
nlohmann::json collectDependencies(
    const std::string &project_path, bool dirty, const std::string &selected_flow, bool flow_draft,
    const FlowSpec *loaded_flow, const nlohmann::json &live_components, const RfBudget &live_budget,
    const ComponentLibrary &library, const std::vector<const ExtensionManifest *> &data_packs,
    std::string_view version, std::string_view revision, std::string_view environment);
} // namespace design_report
