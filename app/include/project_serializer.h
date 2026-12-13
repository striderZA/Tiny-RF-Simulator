#pragma once

#include "graph_record.h"
#include "project_store.h"
#include "receiver_requirements.h"
#include "rf_budget.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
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

// The rf_data copy of a stored data path, keyed by the component GUID, the state's control code and
// the stored path. Returns the copy's absolute path, or nullopt to keep the stored path.
using DataPathRetarget = std::function<std::optional<std::string>(const std::string &guid, int code,
                                                                  const std::string &path)>;
class DigitalStepAttenuatorEngine;
class FileBackedState;

// Per-save rf_data bookkeeping shared by every packager of one save: the copies the save used
// (project-relative), the files and directories it created (removed on failure), the destinations
// counted against the 256-file / 512 MiB budget, and their byte total.
struct ProjectDataSink {
    std::vector<std::string> saved_files;
    std::vector<std::filesystem::path> created_files;
    std::vector<std::filesystem::path> created_directories;
    std::vector<std::filesystem::path> destinations;
    std::uintmax_t bytes = 0;
};

// One digital step attenuator's responses as packaged by a save. `engine` holds the responses: the
// live engine, or for an inactive record a scratch engine restored from its snapshot (`owned`).
// `paths` maps each (control code, stored path) to its absolute rf_data copy. A record entry
// (record >= 0) is recaptured into that record's snapshot once the save succeeds.
struct LiveSparamRetarget {
    DigitalStepAttenuatorEngine *engine = nullptr;
    std::string guid;
    std::map<std::pair<int, std::string>, std::string> paths;
    // Declared before `owned`: the scratch engine refers to this graph, so the engine dies first.
    std::shared_ptr<NodeGraphEngine> graph;
    std::shared_ptr<DigitalStepAttenuatorEngine> owned;
    int record = -1;
};

// The logical project document: everything a project file records, held as
// live app state, and its transformation to and from the JSON root
// (toJson/fromJson). It performs no file I/O — persistence is a
// ProjectStore's job (project_store.h), and ProjectSerializer::save()/load()
// wire the two together. Agent checkpoints consume this same toJson/fromJson
// pair without any file.
class ProjectDocument {
  public:
    ProjectDocument(CircuitRuntime &runtime, GraphEditorActions &editor_actions,
                    NodeGraphWidget &graph_widget, PFBViewManager &pfb_views,
                    ReceiverRequirementsSet &receiver_requirements, RfBudget &rf_budget,
                    bool &show_log, bool &show_spectrum, bool &show_properties,
                    bool &show_node_editor, NetworkAnalyzerEngine &na_engine);

    // Build or restore project state without file I/O. Without sparam_root,
    // paths remain verbatim; window_state controls UI-flag writing/restoration.
    nlohmann::json toJson(const ProjectJsonOptions &options);
    bool fromJson(nlohmann::json root, const ProjectJsonOptions &options,
                  const std::string &source_label);

    // The reload pre-validation gate (TRS-99 follow-up 8): everything
    // fromJson() could reset on — both window_state gates (object shape,
    // then field-level booleans) — plus validateRecordForSwitch() over
    // every graph record (or the v1 root), so a bad external edit refuses
    // before any live state is touched. Runs entirely before fromJson();
    // |label| names the reload source (the project path) in every
    // diagnostic, with the offending part named.
    bool validateReloadRoot(const nlohmann::json &root, const std::string &label);

    // A load attempt begins with no recorded reset: ProjectSerializer::load()
    // calls this before it reads, so a store failure cannot report the
    // previous attempt's outcome, and fromJson() calls it when it starts
    // restoring.
    void beginLoadAttempt() { m_last_load_reset = false; }
    // True when the latest restoration reset project state before returning.
    bool lastLoadReset() const { return m_last_load_reset; }
    // The resetting fail-closed contract for a load that could not restore a
    // coherent project: record the reset and destroy the live state, exactly
    // as fromJson() does for a wrong-shaped section (issue #113). The facade
    // runs it when the store reports a structural container failure.
    void resetForFailedLoad() {
        m_last_load_reset = true;
        reset();
    }

    // newProject: links, components, probes, counters. Clears PFB views because
    // it destroys every engine; the app re-syncs component-bound views after
    // reset() and every fromJson() restoration.
    void reset();

    // The graph collection the latest fromJson() restored: one implicit "Main"
    // record for a v1 file, or the file's records for a v2 one. Records carry
    // serialized payloads; only the active record is live in the runtime.
    const GraphCollection &graphCollection() const { return m_collection; }
    // Loaded S-parameter responses by graph record id (see ProjectSerializer). Capture renews
    // duplicate GUIDs, so call it before toJson(); restore runs after fromJson() succeeds.
    SparamSnapshotsByGraph captureSparamSnapshotsByGraph();
    void restoreSparamSnapshotsByGraph(const SparamSnapshotsByGraph &snapshots);
    // Writes each live and inactive-record DSA's loaded responses into rf_data as normalized
    // lossless RI Touchstone copies, and rewrites the matching sparam_states entries of |root| to
    // them. Live responses come from the live engines; inactive records come from their snapshots,
    // never from their source files. Fails closed on any unloaded, failed or non-2-port response.
    // Engines and records change only through retargetLiveSparamStates(), after the save succeeds.
    bool packageLiveSparamStates(nlohmann::json &root, const std::filesystem::path &project_dir,
                                 ProjectDataSink &sink, std::vector<LiveSparamRetarget> &retargets);
    // Rebases each packaged DSA onto its copies: live engines take the new paths, and inactive
    // records get a recaptured snapshot and rewritten payload paths, so a later switch restores
    // them.
    void retargetLiveSparamStates(const std::vector<LiveSparamRetarget> &retargets);
    // Hands the live copies to |on_retarget| so editor history and its baseline rebase onto them.
    // History describes the live graph only, so inactive records are not part of this map.
    void retargetPackagedData(const std::function<void(const DataPathRetarget &)> &on_retarget,
                              const std::vector<LiveSparamRetarget> &retargets);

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
    // The window_state shape gate (issue #113): absent/null passes; every
    // declared flag must be a boolean, with |label| named in the diagnostic.
    // Shared by fromJson()'s root check and validateReloadRoot().
    bool windowStateShapeOk(const nlohmann::json &root, const std::string &label);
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
    // Loaded-response snapshots keyed by component GUID, and inactive GUID preparation.
    std::map<std::string, std::shared_ptr<const FileBackedState>> captureLiveSparamSnapshots();
    void restoreLiveSparamSnapshots(
        const std::map<std::string, std::shared_ptr<const FileBackedState>> &snapshots);
    void prepareInactiveRecordGuids();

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

// App-facing project persistence: the logical ProjectDocument plus the
// ProjectStore that keeps it. save() and load() are the assemble/split layer
// between them; every other call forwards to the document, so app code and
// tests keep one stable handle.
//
// Owns the .rfsim JSON save/load/new logic previously inlined in
// RfSimulatorApp (issue #51: 1320-line god-object).
class ProjectSerializer {
  public:
    ProjectSerializer(CircuitRuntime &runtime, GraphEditorActions &editor_actions,
                      NodeGraphWidget &graph_widget, PFBViewManager &pfb_views,
                      ReceiverRequirementsSet &receiver_requirements, RfBudget &rf_budget,
                      bool &show_log, bool &show_spectrum, bool &show_properties,
                      bool &show_node_editor, NetworkAnalyzerEngine &na_engine)
        : m_document(runtime, editor_actions, graph_widget, pfb_views, receiver_requirements,
                     rf_budget, show_log, show_spectrum, show_properties, show_node_editor,
                     na_engine) {}

    // Rebase app-owned snapshots after a successful data-file relocation.
    std::function<void(const DataPathRetarget &)> onRetargetPackagedData;

    nlohmann::json toJson(const ProjectJsonOptions &options) { return m_document.toJson(options); }
    bool fromJson(nlohmann::json root, const ProjectJsonOptions &options,
                  const std::string &source_label) {
        return m_document.fromJson(std::move(root), options, source_label);
    }

    // False on serialization, data-preservation, or write failure (logged); on
    // success, copied_data_files receives newly copied project-relative files.
    // Assembles the root (toJson, the project name, external RF data
    // packaging) and hands it to the store to serialize and write.
    bool save(const std::string &path, std::vector<std::string> *copied_data_files = nullptr);
    // false on file/parse/restoration failure (logged): the store reads and
    // parses the root, the document restores it. A structural container
    // failure (missing/mismatched parts) resets the project and forgets the
    // store identity; a rejected restore keeps both.
    bool load(const std::string &path);
    // Re-reads the container's parts from disk and adopts externally edited
    // content (TRS-99 follow-up 8): readForReload() takes a part-digest
    // mismatch as the edit being reloaded instead of a refusal, and
    // validateReloadRoot() gates the whole root through
    // validateRecordForSwitch() before fromJson() touches live state. False
    // leaves the live document untouched — a reload never runs the
    // resetting fail-closed contract (the one exception is an escape after
    // fromJson()'s own reset, reported through lastLoadReset() like load()).
    // A successful reload commits the adopted digests so the next save does
    // not warn about content it reloaded, but the manifest on disk still
    // declares the pre-edit digests: a caller that adopted parts
    // (reloadAdoptedParts()) must persist them with save() or the container
    // fails closed on its own next open — RfSimulatorApp::reloadFromDisk()
    // does this through saveProject().
    bool reload(const std::string &path);
    // True when the latest restoration reset project state before returning.
    bool lastLoadReset() const { return m_document.lastLoadReset(); }
    void reset() {
        m_document.reset();
        // New is a different project: the next save mints a fresh identity,
        // so a later Save As can never release the previous project's parts.
        m_store->forgetIdentity();
    }

    // The test-flow selection the next save() records (an absolute path,
    // empty for none) and the one the last load() restored; the store
    // derives the stored form against the save's folder. RfSimulatorApp
    // pushes the panel's selection before saveProject() and applies the
    // restored one to the panel after a successful loadProject().
    void setFlowReference(std::string flow_path) {
        m_store->setFlowReference(std::move(flow_path));
    }
    const std::optional<FlowReference> &flowReference() const { return m_store->flowReference(); }

    // True when the last reload() adopted at least one externally edited
    // part: the manifest on disk still declares the pre-edit digests, so
    // the caller must persist with save() before the project is clean (see
    // reload()).
    bool reloadAdoptedParts() const { return m_store->reloadAdoptedParts(); }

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
        // Container per-file faults: called with the file's id before
        // each container-internal write — "ownership", "journal", a manifest
        // part id ("document"), a section part id ("receiver_requirements",
        // "rf_budget"), or a graph part id ("graph:<id>") — and true fails
        // that write. The manifest itself stays on failWrite/failRename
        // above, so the single-file temp discipline keeps one seam for the
        // target file.
        std::function<bool(const std::string &file_id)> failContainerWrite;
    };
    static TestHooks &testHooks();

    const GraphCollection &graphCollection() const { return m_document.graphCollection(); }
    // Loaded S-parameter responses of every graph record, keyed by record id. Capture renews
    // duplicate GUIDs, so call it before toJson(). Restore applies a set after fromJson() succeeds:
    // each record takes its entry by id, and the active record's live engines take theirs by GUID.
    SparamSnapshotsByGraph captureSparamSnapshotsByGraph() {
        return m_document.captureSparamSnapshotsByGraph();
    }
    void restoreSparamSnapshotsByGraph(const SparamSnapshotsByGraph &snapshots) {
        m_document.restoreSparamSnapshotsByGraph(snapshots);
    }
    bool guidsMigrated() const { return m_document.guidsMigrated(); }
    bool switchGraph(int target) { return m_document.switchGraph(target); }
    bool addGraph(const std::string &name) { return m_document.addGraph(name); }
    bool renameGraph(int target, const std::string &name) {
        return m_document.renameGraph(target, name);
    }
    bool duplicateGraph(int target, const std::string &name) {
        return m_document.duplicateGraph(target, name);
    }
    bool removeGraph(int target) { return m_document.removeGraph(target); }

  private:
    ProjectDocument m_document;
    // The store save()/load() write through; ContainerProjectStore is the
    // only implementation (TRS-99 follow-up 4: the container format).
    std::unique_ptr<ProjectStore> m_store = std::make_unique<ContainerProjectStore>();
};
