#pragma once

#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

class FileBackedState;

// Loaded digital-step-attenuator responses keyed by graph record id, then component GUID. The
// shared_ptrs are immutable, so checkpoints hold them without copying matrices.
using SparamSnapshotsByGraph =
    std::map<std::string, std::map<std::string, std::shared_ptr<const FileBackedState>>>;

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
    // Stable record identity (TRS-99 follow-up 5): "g-" + 8 lowercase hex,
    // minted by the serializer when a record is created or loaded and never
    // changed by a rename. The container manifest indexes records by id and
    // active_graph names the active record's id; the id travels in the
    // document as graph_id (v1 shape) or graphs[i].id (v2 shape). Kept last
    // so the existing {name, state} aggregate initializers still compile.
    std::string id;
    // Loaded digital-step-attenuator responses of this record, keyed by component GUID. Each value
    // is the FileBackedState captured from the live engine, so an inactive record restores what it
    // loaded rather than re-reading its source files.
    std::map<std::string, std::shared_ptr<const FileBackedState>> sparam_snapshots;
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
