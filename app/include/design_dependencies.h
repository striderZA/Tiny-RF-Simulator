#pragma once

#include <nlohmann/json_fwd.hpp>
#include <string>
#include <string_view>

class ComponentLibrary;
struct RfBudget;
struct FlowSpec;

namespace design_report {
// Hashes disk artifacts, not the simulator's in-memory copies. live_components
// contains the serialized parameters of the active graph's engines.
nlohmann::json collectDependencies(const std::string &project_path, bool dirty,
                                   const std::string &selected_flow, bool flow_draft,
                                   const FlowSpec *loaded_flow,
                                   const nlohmann::json &live_components,
                                   const RfBudget &live_budget, const ComponentLibrary &library,
                                   std::string_view version, std::string_view revision,
                                   std::string_view environment);
} // namespace design_report
