#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// Data model for multiple node graphs per project (TRS-2 design, step 1).
// UI-free and not undo state. One project stores several named graph records;
// the live `CircuitRuntime` always executes only the active one.
constexpr const char *kDefaultGraphName = "Main";

// One stored node graph: a display name plus the graph-scoped project payload
// that `ProjectSerializer` writes today at the top level of a v1 file
// (components, links, probe_pins, network_analyzer, groups, graph_state).
struct GraphRecord {
    std::string name;
    nlohmann::json state = nlohmann::json::object();
    bool operator==(const GraphRecord &) const = default;
};

// The ordered set of a project's graph records plus which one is active.
// `active` indexes `graphs`; receiver requirements and the RF budget stay
// app-level and are not part of any record.
struct GraphCollection {
    std::vector<GraphRecord> graphs;
    int active = 0;
    bool operator==(const GraphCollection &) const = default;
};
