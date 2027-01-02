#pragma once

#include "node_layout.h"
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

// Portable JSON payload used by the Node Editor's Copy/Paste commands. The payload carries
// component snapshots (type, serialized state, portable file-backed state, part number,
// rotations, relative grid position), links whose endpoints are both copied, and groups whose
// members are all copied. It is UI-free and carries no live ids: paste mints fresh component,
// node, and pin ids and remaps references.
namespace component_clipboard {

inline constexpr std::string_view kFormat = "rf-simulator-components";
inline constexpr int kVersion = 1;

struct Component {
    std::string type_name;
    nlohmann::json params = nlohmann::json::object();
    // Engine file-backed state (S-parameter response, AMP/AMPF tables) captured at copy time so
    // paste does not reload the original file. Null/absent when the engine has none.
    nlohmann::json file_state;
    // Measured DSA assets referenced by params["measured_states"]: file SHA-256 -> hex bytes.
    nlohmann::json measured_assets = nlohmann::json::object();
    std::string part_number;
    int rotation_quarters = 0;
    int footprint_rotation_quarters = 0;
    // Grid-space offset from the payload's top-left corner.
    LayoutPoint position;
};

struct Link {
    int from = 0;
    int from_port = 0;
    int to = 0;
    int to_port = 0;
};

struct Group {
    std::string name;
    std::vector<int> members; // component indices
    bool collapsed = true;
};

struct Payload {
    std::vector<Component> components;
    std::vector<Link> links;
    std::vector<Group> groups;
};

std::string serialize(const Payload &payload);
// Strict structural validation: the payload, including component indices and group membership.
// `error` names the refusal when false is returned.
bool parse(const std::string &text, Payload &payload, std::string &error);

} // namespace component_clipboard
