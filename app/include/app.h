#pragma once

#include "adc_engine.h"
#include "amplifier_engine.h"
#include "attenuator_engine.h"
#include "circuit_runtime.h"
#include "component_form_model.h"
#include "component_form_widget.h"
#include "component_library.h"

#include "component_registry.h"
#include "component_type_registry.h"
#include "editor_commands.h"
#include "equalizer_engine.h"
#include "extension_manager.h"
#include "extension_trust_store.h"
#include "external_tool_runner.h"
#include "filter_library_export.h"
#include "filter_synthesis_widget.h"
#include "frequency_plan_widget.h"
#include "git_status.h"
#include "graph_editor_actions.h"

#include "git_history_widget.h"
#include "git_overlay_model.h"
#include "git_overlay_view.h"
#include "help_widget.h"
#include "ideal_filter_engine.h"
#include "inspector_panel.h"
#include "layout_manager.h"
#include "library_browser_widget.h"
#include "logging_widget.h"
#include "mixer_engine.h"
#include "network_analyzer_engine.h"
#include "network_analyzer_widget.h"
#include "node_graph_engine.h"
#include "node_graph_widget.h"
#include "open_url.h"
#include "pfb_calculator_widget.h"
#include "pfb_channel_widget.h"
#include "pfb_channelizer_engine.h"
#include "pfb_view_manager.h"
#include "power_meter_engine.h"
#include "power_meter_widget.h"
#include "project_serializer.h"
#include "receiver_performance_measurement.h"
#include "receiver_requirements.h"
#include "receiver_requirements_widget.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_budget_widget.h"
#include "s_parameter_viewer_widget.h"
#include "schematic_export.h"
#include "session_state.h"
#include "settings_panel_widget.h"
#include "signal_generator_engine.h"
#include "signal_generator_widget.h"
#include "spectrum_analyzer_engine.h"
#include "spectrum_analyzer_widget.h"
#include "splitter_engine.h"
#include "test_flow_widget.h"
#include "tutorial_state.h"
#include "tutorial_widget.h"
#include "ui_font_controller.h"
#include "update_check.h"
#include "view_manager.h"

#include "agent_host.h"
#include "agent_panel_widget.h"
#include "agent_server.h"
#include "app_agent_host.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class FileDialogService;

std::unique_ptr<FileDialogService> makeAppFileDialogService();

// The running build's version, from CMakeLists.txt's project version.
std::string appVersion();

enum class PendingAction { None, New, Open, OpenRecent, Close, Exit, Tutorial, ReloadParts };

class RfSimulatorApp {
  public:
    RfSimulatorApp();
    explicit RfSimulatorApp(std::unique_ptr<FileDialogService> file_dialog_service);
    void draw_ui();
    void update_dsp();
    void refreshExtensions();
    void drawExtensionsPanel();
    // The Help-window toggle shared by Help > How to Use and F1.
    void toggleHelpWindow();
    std::vector<ExtensionMenuEntry> externalToolActions(const ExtensionManifest &manifest) const;
    void runExternalTool(const ExtensionManifest &manifest, std::string_view action_label = {});
    LoggingWidget m_log_widget;
    bool m_show_log = true;
    bool m_show_spectrum = true;
    bool m_show_na = false;
    bool m_show_sparam_viewer = false;
    bool m_show_git_history = false;
    // The Git label the title bar drew last frame, for the test seam.
    std::string m_last_git_title;
    bool m_show_receiver_requirements = false;
    bool m_show_rf_budget = false;
    bool m_show_frequency_planner = false;
    bool m_show_filter_designer = false;
    bool m_show_power_meter = false;
    // Test Flow panel visibility; persisted through SessionState
    // (WindowState/TestFlow) exactly like the other panel toggles.
    bool m_show_test_flow = false;
    bool m_show_properties = true;
    bool m_show_node_editor = true;
    bool m_show_help = false;
    // The Utility Space host window is its own OS window; View > Utility Space toggles it.
    bool m_show_utility_space = true;
    HelpWidget m_help_widget;
    bool m_show_tutorial = false;
    // Set on construction when no completion marker exists. Public so the UI
    // test harness can suppress the blocking modal (see test_engine/ui_tests.cpp).
    bool m_show_tutorial_first_run_prompt = false;
    TutorialWidget m_tutorial_widget;
    LayoutManager m_layout_manager;
    bool m_show_save_layout_dialog = false;
    bool m_show_manage_layouts_dialog = false;
    char m_layout_name_buf[128] = {};
    std::string m_rename_target;
    char m_rename_buf[128] = {};
    ExtensionManager m_extension_manager;
    ExternalToolRunner m_external_tool_runner;
    bool m_show_extensions = false;
    std::string m_extension_result_message;
    // Approvals for project-local extensions. Public (like the other UI state
    // below) so app-level tests can read it and redirect setStorePath() to a
    // temp file instead of the real <exe_dir>/extension_trust.json.
    ExtensionTrustStore m_extension_trust;
    std::optional<ExtensionManifest> m_pending_trust_manifest;
    bool m_show_extension_trust_prompt = false;

    // True when a project-local external tool has no approval yet; gating is
    // limited to that kind and provenance, so built-in/global extensions and
    // project-local data packs are unaffected.
    bool extensionRequiresTrust(const ExtensionManifest &manifest) const;
    // The `Tools` menu's payload: external tools minus the project-local ones
    // with no approval yet, whose manifest-controlled label must not appear.
    std::vector<const ExtensionManifest *> toolsMenuEntries() const;
    void requestExtensionTrust(const ExtensionManifest &manifest);
    // Trusting never runs anything: the user launches the tool separately.
    void grantPendingExtensionTrust();
    void denyPendingExtensionTrust();

    SessionState m_state;
    // The UI font choice. It reads the saved font in its constructor and installs it from
    // applyPendingUiFont(), which the frame loop calls between frames.
    UiFontController m_ui_font{m_state};
    TutorialState m_tutorial_state;
    // View > Preferences > UI Font... toggles the font picker window.
    bool m_show_settings = false;
    SettingsPanelWidget m_settings_panel;
    // Help > Check for Updates... opens this window and starts a check. The startup check runs
    // without opening it.
    bool m_show_update_check = false;
    simulator::update_check::UpdateChecker m_update_checker{appVersion()};
    // The startup check runs once, from main(), when [Updates] CheckOnStartup is on (default on).
    // It starts the same worker as Help > Check for Updates..., without opening its window.
    bool m_check_updates_on_startup = true;
    bool m_startup_update_check_started = false;
    void startStartupUpdateCheckIfEnabled();
    // The newest release the checker reported, shown as the title bar notice. It stays while a
    // re-check runs, and clears when a check reports the newest version.
    std::optional<simulator::update_check::ReleaseInfo> m_update_notice;
    // Opens the notice's release page. Tests replace it to record the URL instead of launching
    // a browser.
    std::function<bool(const std::string &)> m_open_release_page = openUrlInBrowser;
    // Help > About TRS... opens this window (version, git build hash, license).
    bool m_show_about = false;
    // The issue-report details view is shown for environment preview, and after a failed browser
    // launch it also exposes the template URL with a copy control.
    bool m_show_issue_report_details = false;
    bool m_issue_report_open_failed = false;
    std::function<bool(const std::string &)> m_open_issue_report = openUrlInBrowser;
    // Installs a queued UI font choice. Call between frames, before ImGui::NewFrame. Returns true
    // when the UI font changed.
    bool applyPendingUiFont() { return m_ui_font.applyPending(); }
    ~RfSimulatorApp();

    // Project save/load
    // Both return true on success. Agent tools call them directly, without a dialog.
    bool saveProject(const std::string &path);
    const std::vector<std::string> &lastSavedDataFiles() const { return m_last_saved_data_files; }
    bool loadProject(const std::string &path);
    // Re-reads the open container's parts from disk and adopts edits made
    // outside the app (File > Reload Parts from Disk, TRS-99 follow-up 8).
    // Refuses with a warning when no project file is open. False leaves the
    // save path, dirty state, and checkpoints untouched (a post-reset
    // restore failure is the one exception and mirrors a resetting load);
    // true mirrors loadProject()'s success follow-ups for the same path.
    bool reloadFromDisk();
    void newProject();
    // Switches to graph record |target| (see ProjectSerializer::switchGraph).
    // False, with the live circuit untouched, when the serializer refused the
    // target up front (out of range, malformed, or already active), or while
    // an agent test-flow run is in progress. A
    // restore failure after the reset reports false with the live graph empty
    // (the capture is safe in its record) — the same policy as a project
    // load's broadened catch. A pure switch leaves the dirty state exactly as
    // it was (the unsaved work lives in the graph that was active, and no
    // clean point can be claimed for it) and clears the undo history: a switch
    // replaces the engines and reuses node ids, like New and a project load.
    bool switchGraph(int target);
    // The app-level switch follow-ups (clearHistory, selection clear, view
    // sync, save-path clear, agent notify) without the capture a switch
    // performs: a removal abandons the live work instead of saving it.
    void afterGraphActivation();
    // Node Editor graph-management bar (TRS-2 step 3): the combo switches,
    // the name field feeds Add/Rename, Duplicate/Delete act on the active
    // graph. A deletion always confirms; the live work of the active graph
    // is discarded by that confirmation.
    void drawGraphBar();
    // Graphical overlay diff (TRS-68). rebuildGitOverlay() classifies the
    // widget's stored diff request against the live circuit into
    // m_git_overlay (a refusal leaves the previous overlay and shows its
    // status). drawGitOverlay() paints it in the editor canvas; the toggle
    // lives in the Git History tab.
    void rebuildGitOverlay();
    void drawGitOverlay(ImDrawList *draw_list);
    // Gathers the live circuit's components for the overlay's matcher, in
    // registry order, with grid positions from the widget.
    std::vector<simulator::git_overlay::OverlayLiveComponent> overlayLiveComponents();
    // The live wiring in the same registry index space, for old-link matching.
    std::vector<simulator::git_overlay::OverlayLiveLink> overlayLiveLinks();
    // Graph collection management (TRS-2 step 3). Each success marks the
    // project dirty; a refusal leaves everything untouched. deleteGraph on
    // the active record discards the live work (the UI confirms first) and
    // runs the app-level switch follow-ups against the next record without
    // capturing the abandoned circuit.
    bool addGraph(const std::string &name);
    bool renameGraph(int target, const std::string &name);
    bool duplicateGraph(int target, const std::string &name);
    bool deleteGraph(int target);
    // Derived from the editor command service's revision: dirty while the
    // revision differs from the one recorded by the last save/load/New.
    bool isDirty() const { return m_editor_commands.isDirty(); }
    // Monotonic project-edit counter; equality across an operation proves the
    // operation recorded no project edit, even from an already-dirty baseline.
    std::uint64_t projectRevision() const { return m_editor_commands.revision(); }
    size_t componentCount() const { return m_circuit_runtime.components().size(); }
    std::string m_current_project_path;
    void markDirty();
    // Re-evaluates the budget only when an input changed since the last evaluation.
    void refreshRfBudgetEvaluation();
    void testMakeDirty();
    // Drive the widget-edit coalescing directly: note keeps the first label, flush commits it
    // without the "a widget is still active" guard the frame loop uses.
    void testNoteWidgetEdit(std::string label) { noteWidgetEdit(std::move(label)); }
    void testFlushWidgetEdit() { commitPendingWidgetEdit(); }
    // Test-only access to checkpoint serialization and the replacement epoch.
    ProjectSerializer &testProjectSerializer() { return *m_serializer; }
    // The live graph collection (records + active index) for tests and the UI.
    const GraphCollection &graphCollection() const { return m_serializer->graphCollection(); }
    std::uint64_t testProjectEpoch() const { return m_circuit_runtime.epoch(); }

    // -- Agent API accessors -----------------------------------------------
    bool setAgentServerEnabled(bool enabled, std::string *error = nullptr);
    void startAgentServerIfEnabled();
    bool agentServerRunning() const;
    void revertAgentCheckpoint(std::uint64_t checkpoint_id);
    bool testStartAgentServer(AgentServerConfig config, std::string *error = nullptr);
    AgentServer *testAgentServer();
    AgentToolResult testAgentCall(const std::string &tool, nlohmann::ordered_json arguments);
    AppAgentHost &testAgentHost();
    // Test seam for agent-level state (e.g. flowRunActive) without a call.
    AgentApi &testAgentApi();
    AgentPanelWidget &testAgentPanelWidget() { return m_agent_panel_widget; }
    void testStartTutorial();
    simulator::update_check::UpdateChecker &testUpdateChecker() { return m_update_checker; }
    // The "X.Y.Z (hash)" label drawAbout() shows, for test assertions; defined in app.cpp.
    std::string testAppVersionLabel() const;
    // Test seam for the minimal, path-free issue-report summary.
    static std::string testIssueEnvironmentSummary();
    // The Git label the title bar draws, for test assertions; defined in app.cpp.
    std::string testGitStatusLabel() const { return m_last_git_title; }
    // Test-only commands keep fixture mutations explicit; read accessors below are const.
    IComponentEngine *testCreateComponent(std::string_view type, int engine_id);
    IComponentEngine *testCreateComponent(
        const std::function<IComponentEngine *(ComponentRegistry &, NodeGraphEngine &, int)>
            &factory,
        int engine_id);
    // Places a built-in or extension library part through EditorCommands::addLibraryPart().
    IComponentEngine *testAddLibraryPart(const std::string &part_number);
    // Calls the canvas insertion path to test editor-position reads before the first draw.
    IComponentEngine *testAddComponentAtPosition(std::string_view type, ImVec2 position);
    // Calls the context-menu duplicate path before its first draw.
    IComponentEngine *testDuplicateComponent(int graph_node_id);
    // Makes the next duplicate throw after its edit group opens, to exercise the guard.
    void testThrowOnNextDuplicate() { m_test_throw_on_next_duplicate = true; }
    // Replaces a placed component through the app's swap path, which also carries the canvas
    // position, selection, and instrument points over. Returns the refusal, or "" on success.
    std::string testSwapLibraryPart(int graph_node_id, const ComponentDefinition &definition);
    std::optional<int> testConnectLink(int start_pin_id, int end_pin_id);
    bool testDisconnectLink(int link_id);
    bool testRemoveComponent(int graph_node_id);
    bool testAddProbePin(int pin_id);
    bool testRemoveProbePin(int pin_id);
    int testCreateGroup(std::string name, std::vector<int> member_node_ids);
    bool testRemoveGroup(int group_id);
    bool testSetGroupCollapsed(int group_id, bool collapsed);
    EditorCommands &testEditorCommands() { return m_editor_commands; }
    const NodeGraphEngine &testGraphEngine() const { return m_circuit_runtime.graph(); }
    const ComponentRegistry &testComponents() const { return m_circuit_runtime.components(); }
    // The inspector panel, for Browse-completion tests.
    InspectorPanel &testInspectorPanel() { return *m_inspector_panel; }
    const ComponentLibrary &testComponentLibrary() const { return m_library; }
    SParameterViewerModel &testSparamViewerModel() { return m_sparam_viewer_model; }
    SParameterViewerWidget &testSparamViewerWidget() { return *m_sparam_viewer_widget; }
    NetworkAnalyzerEngine &testNetworkAnalyzerEngine() { return m_na_engine; }
    ReceiverPerformanceMeasurementEngine &testReceiverPerformanceMeasurementEngine() {
        return m_receiver_performance_engine;
    }
    SpectrumAnalyzerEngine &testSpectrumAnalyzerEngine() { return m_spectrum_engine; }
    const SpectrumAnalyzerWidget &testSpectrumWidget() const { return *m_spectrum_widget; }
    SpectrumAnalyzerWidget &testSpectrumWidget() { return *m_spectrum_widget; }
    NodeGraphWidget &testGraphWidget() { return *m_graph_widget; }
    std::string_view testProjectOperationNoticeAt(double now) const {
        return projectOperationNoticeAt(now);
    }
    PowerMeterWidget &testPowerMeterWidget() { return *m_power_meter_widget; }
    LayoutManager &testLayoutManager() { return m_layout_manager; }
    TutorialState &testTutorialState() { return m_tutorial_state; }
    ReceiverRequirementsSet &testReceiverRequirements() { return m_receiver_requirements; }
    RfBudget &testRfBudget() { return m_rf_budget; }
    FrequencyPlanWidget &testFrequencyPlanWidget() { return *m_frequency_plan_widget; }
    const RfBudgetEvaluation &testRfBudgetEvaluation() const { return m_rf_budget_evaluation; }
    const std::string &testRfBudgetWidgetError() const { return m_rf_budget_widget->error(); }
    ReceiverRequirementsState testReceiverRequirementsState() {
        return selectedReceiverRequirementsState(m_receiver_requirements);
    }
    // Replaces the set with one mode named "Default"; a default config leaves it unconfigured.
    void testSetSingleModeRequirements(const ReceiverRequirementsConfig &config) {
        m_receiver_requirements = ReceiverRequirementsSet{};
        ReceiverRequirementsMode mode;
        mode.name = "Default";
        if (!(config == ReceiverRequirementsConfig{}))
            mode.config = config;
        m_receiver_requirements.modes.push_back(std::move(mode));
        assignReceiverRequirementsModeIds(m_receiver_requirements);
        m_rf_budget_evaluation_dirty = true;
    }
    const std::string &testReceiverRequirementsError() const {
        return m_receiver_requirements_widget->error();
    }
    std::size_t testPfbViewCount() const { return m_pfb_views.size(); }
    PFBViewManager &testPfbViews() { return m_pfb_views; }
    // Test Flow panel model; app-level tests drive load/run/restore through it.
    TestFlowWidget &testTestFlowWidget() { return *m_test_flow_widget; }
    ExtensionManager &testExtensionManager() { return m_extension_manager; }
    const std::string &testExtensionResultMessage() const { return m_extension_result_message; }
    // Component-authoring form (issue #120): the form model and its save path
    // are private and normally driven by the library browser, so these
    // accessors let an app-level test seed and save an entry deterministically
    // — a temp destination root instead of the Project/Global buttons, and a
    // staged S-param path instead of the native file picker.
    void testOpenNewComponentForm(const std::string &type, const std::string &destination_root);
    void testOpenEditComponentForm(const ComponentDefinition &def);
    void testSetComponentFormDestinationRoot(const std::string &root) {
        m_component_form_destination_root = root;
    }
    ComponentFormModel &testComponentFormModel() { return *m_component_form_model; }
    bool testSaveComponentForm() { return saveComponentForm(); }

    void openFileDialog();
    void finishPendingActionAfterSave();
    void saveFileDialog();
    // File > Close Project: the unsaved-changes guard runs in the menu/shortcut
    // handler; this resets to untitled with the save path cleared (a later
    // Ctrl+S opens Save As, never the previous file).
    void closeProject();
    // File > Open Recent: the last kMaxRecentProjects distinct project paths,
    // newest first. Persisted through SessionState ([RecentFiles]) like the
    // panel toggles; never project data, so it neither marks the project dirty
    // nor undoes.
    static constexpr std::size_t kMaxRecentProjects = 10;
    const std::vector<std::string> &recentProjects() const { return m_recent_projects; }
    // Moves |path| to the front of the recent list (de-duplicated), trims to
    // kMaxRecentProjects, and persists it. saveProject() and loadProject()
    // call it on success.
    void noteRecentProject(const std::string &path);
    // Loads a path chosen from File > Open Recent. A failed load keeps the
    // live circuit intact, and the dead path is pruned from the list (and
    // persisted) so a missing file does not stay clickable forever.
    bool loadRecentProject(const std::string &path);
    // Test seam: empties the recent list and erases its SessionState keys, so
    // a case starts from a known list instead of the exe-relative app.ini a
    // prior run left behind.
    void testResetRecentProjects();
    // Native Test Flow dialogs. They own the pfd calls (the widget never does);
    // a canceled dialog returns an empty path and leaves the panel untouched.
    void openTestFlowDialog();
    void exportTestFlowDialog();
    void saveTestFlowDialog();
    // Native CSV save dialog for the Frequency Planner.
    void exportFrequencyPlanDialog();
    void exportPfbCoefficientsDialog(const PfbFilterDesign &design, PfbCoefficientFormat format);
    // Filter Designer's project-library export: resolves rf-sim-libraries beside the open
    // project (or the working directory), writes the S2P and its filter JSON, then rescans.
    bool exportFilterDesignerToLibrary(const filter_synthesis::Design &design,
                                       const std::string &part_number,
                                       const std::string &manufacturer,
                                       const std::string &description, std::string &error);
    // Writes the design-review report (HTML + sibling CSV) for the current
    // evaluated project. Public so tests can call it without the native dialog.
    bool exportDesignReport(const std::string &path, std::string &error);
    void exportDesignReportDialog();
    // Label rules the schematic exporter uses, built from ComponentTypeRegistry
    // with the same longest-prefix policy NodeGraphWidget applies.
    schematic_export::LabelStyle schematicLabelStyle() const;

  private:
    ReceiverMeasurementSnapshot measureReceiverRequirements();

    // The loaded/saved collection's location. A graph switch clears the save target, not
    // this binding: library discovery and viewport keys still belong to the same project.
    std::string m_bound_project_path;
    std::filesystem::path projectDirectory() const;
    std::filesystem::path projectLibraryRoot() const;
    // Writes the live pan (from the widget's cache — never ImNodes; the exit
    // paths may run after the context is destroyed) under the current key.
    void saveViewportPan();
    // Applies the stored pan for the current key through the widget. A missing
    // or malformed entry leaves the live pan untouched, which is also the
    // non-Windows behaviour (SessionState never persists there).
    void restoreViewportPan();
    // "" only when no key applies (no project path yet).
    std::string currentViewportPanKey() const;

    // Project operations share one short canvas outcome notice; their detailed failure
    // diagnostics remain in the Log.
    enum class ProjectOperation { Save, Open, Reload };
    enum class ProjectOperationOutcome {
        Success,
        Failed,
        ProjectKept,
        ProjectReset,
        NoProject,
        PersistFailed
    };
    void showProjectOperationOutcome(ProjectOperation operation, ProjectOperationOutcome outcome,
                                     std::string_view diagnostic = {});
    void drawProjectOperationNotice();
    std::string_view projectOperationNoticeAt(double now) const;
    // The side effects of a load (or reload) attempt whose restoration
    // already destroyed the live project: cleared save target, modified
    // state, cleared history, re-rooted extensions, panel reload, and the
    // agent's checkpoint/epoch notice. Shared by loadProject() and
    // reloadFromDisk(); the caller has already run syncComponentViews().
    void afterFailedLoadReset();

    // Node Editor graph-management bar state (TRS-2 step 3).
    std::array<char, 128> m_graph_name_buf{};
    std::array<char, 128> m_graph_rename_buf{};
    int m_graph_rename_target = -1;
    int m_graph_delete_target = -1;

    bool m_test_throw_on_next_duplicate = false;
    // Last copied component payload, kept across graph switches and project loads.
    std::string m_component_clipboard;

    // Widget parameter edits arrive as many small model writes while a control is dragged. The
    // first label is kept until the edit is flushed, so one gesture is one undo record.
    void noteWidgetEdit(std::string label);
    // Commits a pending widget edit once no widget control is still being dragged.
    void flushWidgetEdit();
    // Commits a pending widget edit regardless of the active control (test seam and agent begin).
    void commitPendingWidgetEdit();
    std::string m_pending_widget_edit;

    // Undo and redo from the Edit menu and the keyboard. Each shows the record's label as a
    // canvas notice.
    void undoEdit();
    void redoEdit();
    // Shows the removal notice when this call is the one that pushed a "Remove ..." record.
    // A removal inside an open edit group defers its record to the group's close, so the
    // monotonic push count says whether the record has already been pushed.
    void showRemovalNotice(std::size_t pushes_before);

    void load_window_states();
    // Runs the unsaved-changes guard, then starts the tutorial (directly if the
    // project is clean, otherwise via PendingAction::Tutorial).
    void requestTutorial();
    // Resets to a fresh seeded sandbox and activates the walkthrough.
    void startTutorial();
    bool duplicateComponent(int graph_node_id);
    // Component clipboard (Copy/Paste across graphs and projects). The payload is the JSON text
    // produced by EditorCommands::copyComponents(); the app-owned copy survives graph switches
    // and project loads.
    std::string componentClipboardText() const;
    bool componentClipboardAvailable() const;
    bool copySelectedComponents(const std::vector<int> &node_ids);
    NodeGraphPasteResult pasteComponentClipboard(LayoutPoint target_grid_position);
    void addComponent(const ComponentTypeDescriptor *desc, ImVec2 pos);
    // Reconciles component-bound views (per-PFB Channelizer views) with the live registry.
    // EditorCommands::onComponentsChanged and every project replacement (load, New) run it.
    void syncComponentViews();
    // Components whose linked S-parameter file the viewer can add: library definitions with an
    // s_parameters data file, then placed components whose engine carries one.
    std::vector<SParameterViewerWidget::Source> sparamViewerSources() const;
    // Opens the app dialog service for an arbitrary Touchstone file and adds the picked file
    // to the viewer. The shared reader applies the same size and format limits as linked files.
    void openSparamViewerFileDialog();
    void openNewComponentForm(const std::string &type);
    void openEditComponentForm(const ComponentDefinition &def);
    void drawComponentFormModal();
    void drawExtensionTrustPrompt();
    // The Check for Updates window: status, release page, and the manual
    // re-check/close actions. Never starts a check by itself.
    void drawUpdateCheck();
    // The title bar's update notice: a link that opens the release page. Draws nothing else.
    void drawUpdateNotice(const std::string &text, const std::string &url);
    void drawAbout();
    void drawIssueReportDetails();
    // The utility docking group's own top-level window ("Utility Space") with
    // its own dockspace. Views in the utility family open docked there by
    // default; View > Utility Space toggles the host.
    void drawUtilitySpace();
    // Rebuilds the main dockspace as the first-run factory layout
    // (View > Layout > Reset Layout).
    void resetDockLayout();
    // Set once the never-placed utility views have been docked into the
    // group; a view the user has already placed keeps its own settings.
    bool m_utility_layout_seeded = false;
    // Trust state, identity details, and the Trust/Revoke control for a
    // project-local external tool record in the Extensions panel.
    void drawExternalToolTrustControls(const ExtensionManifest &manifest, bool needs_trust);
    bool saveComponentForm();
    IComponentEngine *addLibraryPart(const ComponentDefinition &requested,
                                     std::string *feedback = nullptr);
    // Replaces a placed library component in place (EditorCommands::swapLibraryPart()) and carries
    // the canvas position, selection, and instrument points over.
    ComponentSwapResult swapLibraryPart(int graph_node_id, const ComponentDefinition &definition);

    // --- Measurement-chain host adapter ------------------------------------
    // The reusable network-analyzer runner depends only on common and
    // node_graph_engine. This app adapter resolves live engines through the
    // ComponentRegistry and provides a private graph/registry clone factory
    // through the ComponentTypeRegistry.
    class NaScratch;
    class NaHost final : public IMeasurementChainHost {
      public:
        explicit NaHost(const ComponentRegistry &components);
        IComponentEngine *componentForNode(int graph_node_id) const override;
        std::unique_ptr<IMeasurementChainScratch> beginScratchPass() const override;

      private:
        const ComponentRegistry &m_components;
    };
    class NaScratch final : public IMeasurementChainScratch {
      public:
        NaScratch();
        IComponentEngine *createClone(std::string_view type, int id) override;

      private:
        NodeGraphEngine m_graph;
        ViewManager m_view;
        ComponentRegistry m_registry; // constructed with (m_graph, m_view)
    };

    CircuitRuntime m_circuit_runtime;
    GraphEditorActions m_graph_editor_actions;
    EditorCommands m_editor_commands{m_circuit_runtime, m_graph_editor_actions};
    SpectrumAnalyzerEngine m_spectrum_engine;
    PowerMeterEngine m_power_meter_engine;
    std::unique_ptr<SpectrumAnalyzerWidget> m_spectrum_widget;
    std::unique_ptr<NetworkAnalyzerWidget> m_na_widget;
    SParameterViewerModel m_sparam_viewer_model;
    std::unique_ptr<SParameterViewerWidget> m_sparam_viewer_widget;
    simulator::git_history::GitHistoryModel m_git_history_model;
    std::unique_ptr<GitHistoryWidget> m_git_history_widget;
    std::unique_ptr<PowerMeterWidget> m_power_meter_widget;
    std::unique_ptr<ReceiverRequirementsWidget> m_receiver_requirements_widget;
    std::unique_ptr<RfBudgetWidget> m_rf_budget_widget;
    std::unique_ptr<FrequencyPlanWidget> m_frequency_plan_widget;
    std::unique_ptr<FilterSynthesisWidget> m_filter_synthesis_widget;
    std::unique_ptr<NodeGraphWidget> m_graph_widget;

    std::vector<std::unique_ptr<SignalGeneratorWidget>> m_generator_widgets;
    ComponentLibrary m_library;
    std::unique_ptr<LibraryBrowserWidget> m_library_browser;
    std::unique_ptr<PfbCalculatorWidget> m_calculator_widget;
    bool m_show_library = false;
    bool m_focus_settings = false;
    bool m_show_calculator = false;
    bool m_show_component_form = false;
    bool m_component_form_is_edit = false;
    int m_component_form_root_index = 0;
    std::size_t m_component_form_generation = 0;
    std::string m_component_form_destination_root;
    std::unique_ptr<ComponentFormModel> m_component_form_model;
    std::unique_ptr<ComponentFormWidget> m_component_form_widget;
    std::string m_component_form_error;
    // Async native file dialogs: the GUI thread never blocks on a dialog, and
    // the agent host reports the open dialog through appModalOpen() so the
    // agent pump parks while one is up. Constructed before m_inspector_panel
    // and the engines so reverse destruction stops the service first.
    std::unique_ptr<FileDialogService> m_file_dialog_service;
    std::unique_ptr<InspectorPanel> m_inspector_panel;

    // These depend on live runtime engines and must be destroyed before the runtime.
    std::unique_ptr<TestFlowWidget> m_test_flow_widget;
    PFBViewManager m_pfb_views;
    // The adapter and analyzer follow their dependencies and outlive the serializer.
    NaHost m_na_host{m_circuit_runtime.components()};
    ReceiverPerformanceMeasurementEngine m_receiver_performance_engine{m_circuit_runtime.graph(),
                                                                       m_na_host};
    NetworkAnalyzerEngine m_na_engine{m_circuit_runtime.graph(), m_na_host};
    ReceiverRequirementsSet m_receiver_requirements;
    RfBudget m_rf_budget;
    RfBudgetEvaluation m_rf_budget_evaluation;
    bool m_rf_budget_evaluation_dirty = true;
    std::uint64_t m_rf_budget_library_revision = 0;
    std::uint64_t m_library_revision = 0;
    std::unique_ptr<ProjectSerializer> m_serializer;
    std::vector<std::string> m_last_saved_data_files;
    std::string m_last_project_operation_diagnostic;
    std::string m_project_operation_notice;
    double m_project_operation_notice_shown_at = 0.0;
    // Graphical overlay diff (TRS-68): view state, rebuilt only on demand.
    bool m_show_git_overlay = false;
    // Side-by-side toggle: the old revision draws in its own pane instead of
    // over the canvas. View state, like the overlay itself.
    bool m_git_overlay_side_by_side = false;
    // Rebuild triggers: the runtime epoch (engines replaced), the widget's
    // diff serial (a new Summarize), and the project revision (an ordinary
    // component or link edit). Cleared when the toggle flips on.
    std::uint64_t m_git_overlay_epoch = 0;
    int m_git_overlay_diff_serial = 0;
    std::uint64_t m_git_overlay_revision = 0;
    simulator::git_overlay::GitOverlayModel m_git_overlay_model;
    simulator::git_overlay::OverlayGraph m_git_overlay;
    std::string m_git_overlay_summary;
    GitStatusMonitor m_git_status_monitor;
    PendingAction m_pending_action = PendingAction::None;
    // The recent path a click chose; consumed by PendingAction::OpenRecent.
    std::string m_pending_recent;
    bool m_show_unsaved_dialog = false;
    std::vector<std::string> m_recent_projects;

    [[noreturn]] void exitApplication();

    std::unique_ptr<AppAgentHost> m_agent_host;
    std::unique_ptr<AgentApi> m_agent_api;
    std::unique_ptr<AgentServer> m_agent_server;
    bool m_agent_server_enabled = false;
    std::string m_agent_startup_error;
    bool m_show_agent = false;
    AgentPanelWidget m_agent_panel_widget;
};
