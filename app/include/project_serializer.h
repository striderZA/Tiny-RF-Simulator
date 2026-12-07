#pragma once

#include "graph_record.h"
#include "receiver_requirements.h"
#include "rf_budget.h"
#include <array>
#include <filesystem>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class CircuitRuntime;
class GraphEditorActions;
class ComponentRegistry;
class NetworkAnalyzerEngine;
class NodeGraphEngine;
class NodeGraphWidget;
class PFBViewManager;

struct ProjectJsonOptions {
    std::optional<std::filesystem::path> sparam_root;
    bool window_state = true;
};

// Owns the .rfsim JSON save/load/new logic previously inlined in
// RfSimulatorApp (issue #51: 1320-line god-object).
class ProjectSerializer {
  public:
    ProjectSerializer(CircuitRuntime &runtime, GraphEditorActions &editor_actions,
                      NodeGraphWidget &graph_widget, PFBViewManager &pfb_views,
                      ReceiverRequirementsSet &receiver_requirements, RfBudget &rf_budget,
                      bool &show_log, bool &show_spectrum, bool &show_properties,
                      bool &show_node_editor, NetworkAnalyzerEngine &na_engine);

    // Build or restore project state without file I/O. Without sparam_root,
    // paths remain verbatim; window_state controls UI-flag writing/restoration.
    nlohmann::json toJson(const ProjectJsonOptions &options);
    bool fromJson(nlohmann::json root, const ProjectJsonOptions &options,
                  const std::string &source_label);

    // False on serialization, data-preservation, or write failure (logged); on
    // success, copied_data_files receives newly copied project-relative files.
    bool save(const std::string &path, std::vector<std::string> *copied_data_files = nullptr);
    bool load(const std::string &path); // false on file/parse/restoration failure (logged)
    // True when the latest restoration reset project state before returning.
    bool lastLoadReset() const { return m_last_load_reset; }
    // newProject: links, components, probes, counters. Clears PFB views because
    // it destroys every engine; the app re-syncs component-bound views after
    // reset() and every fromJson() restoration.
    void reset();

    // Test-only fault injection for the save path. Production code never sets
    // these; an empty function does nothing. Reset all with `testHooks() = {};`.
    struct TestHooks {
        std::function<bool()> failWrite;        // true: fail the temp-file write
        std::function<bool()> failRename;       // true: fail temp-to-target rename
        std::function<bool()> failStaleRemoval; // true: fail removing a stale <target>.tmp
        // Observers. afterStaleOpen gets the stale temp path once it is open;
        // beforeFailureCleanup gets the temp path before a failed save removes it.
        std::function<void(const std::filesystem::path &)> afterStaleOpen;
        std::function<void(const std::filesystem::path &)> beforeFailureCleanup;
    };
    static TestHooks &testHooks();

    // The graph collection the latest fromJson() restored: one implicit "Main"
    // record for a v1 file, or the file's records for a v2 one. Records carry
    // serialized payloads; only the active record is live in the runtime.
    const GraphCollection &graphCollection() const { return m_collection; }

    // True when the latest load saw a component record without a stable GUID
    // (absent, non-string, or malformed). The live circuit already carries
    // its GUIDs after that load; the flag marks that the next save persists
    // them, migrating the file (TRS-69).
    bool guidsMigrated() const { return m_guids_migrated; }

    // Switches the live graph: captures the live circuit into its record
    // (graphToJson with sparam_root = nullopt — live params are already
    // project-relative; resolving them again would double-apply), resets the
    // graph, and restores record |target|'s payload. App-level state
    // (receiver requirements, RF budget) is untouched; the caller owns the
    // editor-history clear, view sync, and agent notification. False when
    // |target| is out of range or its record fails the pre-restore validation
    // gates, in which case the live circuit is untouched. Refuses the active
    // record with a log line and returns false: a no-op switch is a refusal,
    // so callers cannot mistake it for a performed switch.
    bool switchGraph(int target);

    // Graph collection management (TRS-2 step 3). All ops touch only the
    // stored records; the live circuit moves only when a removal abandons the
    // active record (the next one goes live, like a switch). False refusals
    // leave the collection untouched: a duplicate or blank name, an
    // out-of-range index, or removing the last record.
    bool addGraph(const std::string &name);
    bool renameGraph(int target, const std::string &name);
    bool duplicateGraph(int target, const std::string &name);
    bool removeGraph(int target);

  private:
    // Canonical `window_state` scalar flags as (JSON key, live member). toJson()
    // writes them; fromJson() validates enabled flags and restores them from
    // this one list (issue #113).
    using WindowFlag = std::pair<const char *, bool *>;
    std::array<WindowFlag, 4> windowFlags();

    const ComponentRegistry &components() const;
    const NodeGraphEngine &graph() const;

    // One graph's serialized payload: the graph-scoped top-level keys of a
    // project file (components, links, probe_pins, network_analyzer, groups,
    // graph_state). Shared by the v1 top-level write and per-graph records.
    nlohmann::json graphToJson(const ProjectJsonOptions &options);
    // Restores one graph's payload into the live runtime. The caller owns the
    // reset and the app-level sections; the label names the load source.
    bool restoreGraphJson(const nlohmann::json &payload, const ProjectJsonOptions &options,
                          const std::string &source_label);
    // Shared shape/validation gate for a graph payload (or a v1 root).
    // window_state is app-level file state and is validated at the root in
    // fromJson, not here.
    bool validateGraphPayload(const nlohmann::json &payload, const std::string &path);
    // The pre-restore gates a stored record must pass before a switch resets
    // the live graph: the shared payload shape gate plus the field-level
    // guards (graph-state counter, ideal-filter band) fromJson runs before
    // its reset. |label| names the load source in every diagnostic. False
    // leaves the caller's state untouched.
    bool validateRecordForSwitch(const nlohmann::json &payload, const std::string &label);
    // The graph-scoped part of reset(): views, components, probes, groups,
    // Network Analyzer pins, and the position cache. reset() also clears the
    // app-level sections; a graph switch reuses this without touching them.
    void resetLiveGraph();

    CircuitRuntime &m_runtime;
    GraphEditorActions &m_editor_actions;
    NodeGraphWidget &m_graph_widget;
    PFBViewManager &m_pfb_views;
    ReceiverRequirementsSet &m_receiver_requirements;
    RfBudget &m_rf_budget;
    bool &m_show_log;
    bool &m_show_spectrum;
    bool &m_show_properties;
    bool &m_show_node_editor;
    NetworkAnalyzerEngine &m_na_engine;
    bool m_last_load_reset = false;
    bool m_guids_migrated = false;
    GraphCollection m_collection;
};
