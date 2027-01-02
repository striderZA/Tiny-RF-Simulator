#include "app.h"
#include "agent_api.h"
#include "agent_endpoint.h"
#include "antenna_engine.h"
#include "app_git_revision.h"
#include "attenuator_engine.h"
#include "coax_cable_engine.h"
#include "combiner_engine.h"
#include "component_params.h"
#include "component_provenance.h"
#include "component_type_registry.h"
#include "design_dependencies.h"
#include "design_report.h"
#include "file_dialog_service.h"
#include "frequency_plan_project.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imnodes.h"
#include "logging_core.h"
#include "logging_widget.h"
#include "output_snr.h"
#include "pfb_channelizer_engine.h"
#include "s_parameter_data.h"
#include "settings_store.h"
#include "ui_theme.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <sstream>

#include <string_view>
#include <unordered_map>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <climits>
#include <mach-o/dyld.h>
#else
#include <climits>
#include <unistd.h>
#endif
// The running build's version, used by the update check and its dialog.
std::string appVersion() { return APP_VERSION; }
namespace {
constexpr char kIssueReportUrl[] =
    "https://github.com/striderZA/Tiny-RF-Simulator/issues/new?template=bug_report.md";

std::filesystem::path globalLibraryRoot() {
#ifdef _WIN32
    const char *home = std::getenv("USERPROFILE");
#else
    const char *home = std::getenv("HOME");
#endif
    return home && *home
               ? std::filesystem::absolute(home).lexically_normal() / ".rf-sim" / "libraries"
               : std::filesystem::path{};
}

std::string libraryDefinitionLocation(const ComponentDefinition &definition) {
    return std::string(sourceName(definition.source)) + " - " + definition.source_path;
}

std::string libraryActionModel(const IComponentEngine &engine,
                               const std::vector<std::string> &diagnostics) {
    const auto provenance = componentProvenance(engine);
    std::string text = "\nModel: " + provenance.model;
    if (provenance.model == "Idealized model" &&
        (!diagnostics.empty() || !engine.sparamFilepath().empty()))
        text += " (fallback)";
    for (const auto &source : provenance.sources) {
        text += "\nData: " + source.status;
        if (!source.file.empty())
            text += " - " + source.file;
        if (!source.detail.empty())
            text += ". " + source.detail;
    }
    for (const auto &diagnostic : diagnostics)
        text += "\n" + diagnostic;
    return text;
}

std::string issueEnvironmentSummary() {
    std::ostringstream summary;
    summary << "TRS version: " << appVersion() << '\n';
#ifdef _WIN32
    summary << "OS: Windows\n";
#elif defined(__APPLE__)
    summary << "OS: macOS\n";
#elif defined(__linux__)
    summary << "OS: Linux\n";
#endif
#if defined(__clang__)
    summary << "Compiler: Clang " << __clang_major__ << '.' << __clang_minor__ << '\n';
#elif defined(__GNUC__)
    summary << "Compiler: GCC " << __GNUC__ << '.' << __GNUC_MINOR__ << '\n';
#elif defined(_MSC_VER)
    summary << "Compiler: MSVC " << _MSC_VER << '\n';
#endif
#if defined(APP_BUILD_CONFIG)
    constexpr std::string_view build_config = APP_BUILD_CONFIG;
    if (!build_config.empty())
        summary << "Build config: " << build_config << '\n';
#endif
    return summary.str();
}
} // namespace

std::string RfSimulatorApp::testIssueEnvironmentSummary() { return issueEnvironmentSummary(); }

// Directory of the running executable, for exe-relative data/layout lookup.
// Falls back to the current working directory if exe-path detection fails.
// Same convention as layout/ (LayoutManager) and tutorial/ (TutorialState).
static std::string appExeDir() {
    std::string exe_path;
#ifdef _WIN32
    char buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameA(nullptr, buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf))
        exe_path = buf;
#elif defined(__APPLE__)
    char buf[PATH_MAX] = {};
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) == 0)
        exe_path = buf;
#else
    char buf[PATH_MAX] = {};
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        exe_path = buf;
    }
#endif
    if (exe_path.empty())
        return std::filesystem::current_path().string();
    std::filesystem::path parent = std::filesystem::path(exe_path).parent_path();
    if (parent.empty())
        return std::filesystem::current_path().string();
    return parent.string();
}

// Local wall-clock time for the report header, so a reader knows when the
// project was evaluated. Deterministic tests pass their own text instead.
static std::string currentLocalTimestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32] = {};
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
    return text;
}

// The project file's stem, or "Untitled project" before the first save.
static std::string projectDisplayName(const std::string &path) {
    if (path.empty())
        return "Untitled project";
    const std::string name = std::filesystem::path(path).stem().string();
    return name.empty() ? "Untitled project" : name;
}

namespace {

// Closes an app-level edit group on every exit, including a throw: a group left open would refuse
// undo and redo and silence every later record until the project is replaced.
class EditGroupGuard {
  public:
    explicit EditGroupGuard(EditorCommands &commands) : m_commands(commands) {}
    ~EditGroupGuard() {
        if (m_closed)
            return;
        try {
            (void)m_commands.endEditGroup();
        } catch (...) {
        }
    }
    void close(std::optional<std::string> label = std::nullopt) {
        if (m_closed)
            return;
        m_closed = true;
        (void)m_commands.endEditGroup(std::move(label));
    }

  private:
    EditorCommands &m_commands;
    bool m_closed = false;
};

// FNV-1a 64 over the normalized project path and the graph name (the same
// constants projectDataHash uses): an INI key must not carry raw project data
// — '=' or path separators in a key would corrupt read-back. The "Pan_"
// prefix leaves room for a later zoom entry in the same [Viewport] section.
std::string viewportPanKey(const std::string &project_path, const std::string &graph_name) {
    std::uint64_t hash = 14695981039346656037ULL;
    const auto feed = [&hash](std::string_view text) {
        for (const unsigned char byte : text) {
            hash ^= byte;
            hash *= 1099511628211ULL;
        }
    };
    feed(std::filesystem::path(project_path).lexically_normal().string());
    feed("\n");
    feed(graph_name);
    char key[32];
    std::snprintf(key, sizeof(key), "Pan_%016llx", static_cast<unsigned long long>(hash));
    return key;
}

} // namespace

RfSimulatorApp::RfSimulatorApp() : RfSimulatorApp(makeAppFileDialogService()) {}

RfSimulatorApp::RfSimulatorApp(std::unique_ptr<FileDialogService> file_dialog_service)
    : m_graph_editor_actions(m_circuit_runtime),
      m_file_dialog_service(std::move(file_dialog_service)) {
    // The file-dialog service runs native dialogs off the GUI thread; the
    // agent host parks the agent queue while one is open (see appModalOpen()).
    m_editor_commands.onComponentsChanged = [this]() { syncComponentViews(); };

    // The Team library root is persisted in SettingsStore and rescanned with the catalog.
    m_settings_panel.setFileDialogService(m_file_dialog_service.get());
    m_settings_panel.setOnTeamRootChanged([this](const std::string &root) {
        SettingsStore store;
        store.save("Library", "TeamRoot", root.c_str());
        refreshExtensions();
    });

    // The widget's edit requests are forwarded verbatim: EditorCommands owns
    // each edit's side effects (group boundaries, view sync, revision), so the
    // editor and the test commands below cannot diverge.
    NodeGraphWidgetActions editor_actions;
    editor_actions.connectLink = [this](int start_pin, int end_pin) {
        return m_editor_commands.connectWithReason(start_pin, end_pin);
    };
    editor_actions.disconnectLink = [this](int link_id) {
        return m_editor_commands.disconnect(link_id);
    };
    editor_actions.removeComponent = [this](int id) {
        const std::size_t pushes = m_editor_commands.pushCount();
        const bool removed = m_editor_commands.removeComponent(id);
        if (removed)
            showRemovalNotice(pushes);
        return removed;
    };
    editor_actions.duplicateComponent = [this](int id) { return duplicateComponent(id); };
    editor_actions.addProbePin = [this](int pin_id) {
        return m_editor_commands.addProbePin(pin_id);
    };
    editor_actions.removeProbePin = [this](int pin_id) {
        return m_editor_commands.removeProbePin(pin_id);
    };
    editor_actions.createGroup = [this](std::string name, std::vector<int> members) {
        return m_editor_commands.createGroup(std::move(name), std::move(members));
    };
    editor_actions.removeGroup = [this](int group_id) {
        return m_editor_commands.removeGroup(group_id);
    };
    editor_actions.renameGroup = [this](int group_id, std::string name) {
        return m_editor_commands.renameGroup(group_id, std::move(name));
    };
    editor_actions.setGroupCollapsed = [this](int group_id, bool collapsed) {
        return m_editor_commands.setGroupCollapsed(group_id, collapsed);
    };
    editor_actions.selectGroup = [this](int group_id) { m_editor_commands.selectGroup(group_id); };
    editor_actions.moveNodes = [this](const std::vector<LayoutMove> &moves) {
        return m_editor_commands.moveNodes(moves);
    };
    editor_actions.rotateNodes = [this](const std::vector<int> &node_ids) {
        return m_editor_commands.rotateNodes(node_ids);
    };
    editor_actions.autoLayoutNodes = [this](const std::vector<LayoutMove> &moves) {
        return m_editor_commands.autoLayout(moves);
    };
    editor_actions.copyComponents = [this](const std::vector<int> &node_ids) {
        return copySelectedComponents(node_ids);
    };
    editor_actions.pasteComponents = [this](LayoutPoint target_grid_position) {
        return pasteComponentClipboard(target_grid_position);
    };
    editor_actions.canPasteComponents = [this]() { return componentClipboardAvailable(); };
    editor_actions.beginEditGroup = [this](std::string label) {
        m_editor_commands.beginEditGroup(std::move(label));
    };
    editor_actions.endEditGroup = [this]() {
        const std::size_t pushes = m_editor_commands.pushCount();
        const bool committed = m_editor_commands.endEditGroup();
        showRemovalNotice(pushes);
        return committed;
    };
    m_graph_widget =
        std::make_unique<NodeGraphWidget>(m_circuit_runtime.graph(), std::move(editor_actions));
    m_graph_widget->drawAboveEditor = [this]() { drawGraphBar(); };
    m_graph_widget->drawOverlay = [this](ImDrawList *draw_list) { drawGitOverlay(draw_list); };
    // Layout commands read and write node positions through the widget, which owns them.
    m_editor_commands.readNodePosition = [this](int node_id) {
        const ImVec2 position = m_graph_widget->editorPositionForSave(node_id);
        return LayoutPoint{position.x, position.y};
    };
    m_editor_commands.writeNodePosition = [this](int node_id, LayoutPoint position) {
        m_graph_widget->setNodeEditorSpacePosition(node_id, ImVec2(position.x, position.y));
    };
    // Undo records grid positions, so a pan never looks like an edit.
    m_editor_commands.readNodeGridPosition = [this](int node_id) {
        const ImVec2 position = m_graph_widget->gridPositionForSave(node_id);
        return LayoutPoint{position.x, position.y};
    };
    m_editor_commands.writeNodeGridPosition = [this](int node_id, LayoutPoint position) {
        m_graph_widget->setNodeGridPosition(node_id, ImVec2(position.x, position.y));
    };
    // Undoable state the command layer cannot see. Every key is always present: a key missing on
    // one side would make the creation of that state a one-sided record.
    m_editor_commands.captureAppState = [this]() {
        std::map<std::string, nlohmann::json> state;
        nlohmann::json requirements = receiverRequirementsToJson(m_receiver_requirements);
        // Which mode is selected is view state; an undo keeps the mode the user is looking at.
        requirements.erase("selected_mode");
        state["receiver_requirements"] = std::move(requirements);
        state["rf_budget"] = rfBudgetToJson(m_rf_budget);
        state["frequency_plan"] = frequencyPlanInputsToJson(m_frequency_plan_widget->inputs());
        state["na_points"] =
            nlohmann::json::array({m_na_engine.pointAPin(), m_na_engine.pointBPin()});
        state["na_noise_figure"] =
            nlohmann::json{{"mode", m_na_engine.noiseFigureMode() ==
                                            NetworkAnalyzerEngine::NoiseFigureMode::YFactor
                                        ? "yfactor"
                                        : "kt"},
                           {"enr_db", m_na_engine.sourceEnrDb()}};
        state["na_conversion"] = m_na_engine.conversionSettings();
        return state;
    };
    m_editor_commands.applyAppState = [this](const std::string &key, const nlohmann::json &value) {
        if (key == "receiver_requirements") {
            // Keep the selected mode across the restore while its id still exists.
            std::uint32_t selected_id = 0;
            if (m_receiver_requirements.selected < m_receiver_requirements.modes.size())
                selected_id = m_receiver_requirements.modes[m_receiver_requirements.selected].id;
            ReceiverRequirementsSet restored = receiverRequirementsFromJson(value);
            restored.selected = 0;
            if (selected_id != 0) {
                for (std::size_t i = 0; i < restored.modes.size(); ++i) {
                    if (restored.modes[i].id == selected_id) {
                        restored.selected = i;
                        break;
                    }
                }
            }
            m_receiver_requirements = std::move(restored);
            m_rf_budget_evaluation_dirty = true;
            return;
        }
        if (key == "rf_budget") {
            m_rf_budget = rfBudgetFromJson(value);
            m_rf_budget_evaluation_dirty = true;
            return;
        }
        if (key == "frequency_plan") {
            m_frequency_plan_widget->inputs() = frequencyPlanInputsFromJson(value);
            return;
        }
        if (key == "na_points" && value.is_array() && value.size() == 2) {
            m_na_engine.setPointA(value[0].get<int>());
            m_na_engine.setPointB(value[1].get<int>());
            return;
        }
        if (key == "na_noise_figure" && value.is_object()) {
            const std::string mode = value.value("mode", std::string("kt"));
            m_na_engine.setNoiseFigureMode(mode == "yfactor"
                                               ? NetworkAnalyzerEngine::NoiseFigureMode::YFactor
                                               : NetworkAnalyzerEngine::NoiseFigureMode::kT);
            m_na_engine.setSourceEnrDb(value.value("enr_db", 15.0));
        }
        if (key == "na_conversion")
            m_na_engine.restoreConversionSettings(value);
    };
    m_frequency_plan_widget = std::make_unique<FrequencyPlanWidget>();
    m_frequency_plan_widget->onChange = [this]() {
        markDirty();
        noteWidgetEdit("Edit frequency plan");
    };
    m_serializer = std::make_unique<ProjectSerializer>(
        m_circuit_runtime, m_graph_editor_actions, *m_graph_widget, m_pfb_views,
        m_receiver_requirements, m_rf_budget, m_frequency_plan_widget->inputs(), m_show_log,
        m_show_spectrum, m_show_properties, m_show_node_editor, m_na_engine);

    std::vector<NodeGraphWidget::AddableComponent> addable;
    for (const auto *desc : ComponentTypeRegistry::instance().all()) {
        addable.push_back(
            {desc->menu_label, [this, desc](ImVec2 pos) { addComponent(desc, pos); }});
        m_graph_widget->registerNodeKind(desc->label_prefix, desc->kind, desc->abbrev);
    }
    m_graph_widget->setAddableComponents(std::move(addable));
    // A drag fires once on mouse release, and snapping moves nodes through the same path, so each
    // is one record.
    m_graph_widget->onNodeMoved = [this]() {
        markDirty();
        m_editor_commands.commitEdit("Move nodes");
    };
    m_graph_widget->onNodeHover = [this](int id) {
        NodeHoverInfo info;
        info.summary = m_circuit_runtime.components().hoverSummary(id);
        if (IComponentEngine *component = m_circuit_runtime.components().find(id)) {
            const OutputSnr snr = computeOutputSnr(*component, 0, m_spectrum_engine);
            info.snr_dB = snr.snr_dB;
            if (snr.basis == SnrBasis::PfbChannel)
                info.snr_note = "Active channel: strongest passband tone / integrated noise";
        }
        return info;
    };

    if (const auto *descriptor = ComponentTypeRegistry::instance().find("generator")) {
        if (auto *engine = m_circuit_runtime.createComponent(descriptor->create))
            static_cast<SignalGeneratorEngine *>(engine)->addTone(100e6, -20.0);
    }
    if (const auto *descriptor = ComponentTypeRegistry::instance().find("amplifier"))
        m_circuit_runtime.createComponent(descriptor->create);
    // The seed is the starting circuit, not an edit: without this the first undo record would
    // contain it and undo would delete the default circuit.
    m_editor_commands.clearHistory();

    m_inspector_panel = std::make_unique<InspectorPanel>(
        m_circuit_runtime.graph(), m_circuit_runtime.components(), m_editor_commands);
    m_inspector_panel->registerDrawers(ComponentTypeRegistry::instance());
    if (m_file_dialog_service)
        m_inspector_panel->setFileDialogService(m_file_dialog_service.get());
    m_inspector_panel->onRemoveNode = [this](int graph_node_id) {
        const std::size_t pushes = m_editor_commands.pushCount();
        if (m_editor_commands.removeComponent(graph_node_id))
            showRemovalNotice(pushes);
    };
    m_inspector_panel->libraryParts = [this]() { return m_library.parts(); };
    m_inspector_panel->onSwapLibraryPart = [this](int graph_node_id,
                                                  const ComponentDefinition &definition) {
        const auto part = m_library.findPart(definition.type, definition.part_number);
        const auto *effective = part.effective();
        if (!effective)
            return std::pair{graph_node_id,
                             "Replace refused: " +
                                 part.diagnostic(definition.type, definition.part_number)};
        const auto swap = swapLibraryPart(graph_node_id, *effective);
        const auto location = libraryDefinitionLocation(*effective);
        if (!swap.component)
            return std::pair{graph_node_id, "Replace refused: " + effective->part_number +
                                                "\nDefinition: " + location + "\n" + swap.error};
        return std::pair{swap.new_graph_node_id,
                         "Replaced with " + effective->part_number + "\nDefinition: " + location +
                             libraryActionModel(*swap.component, swap.library_diagnostics)};
    };

    m_inspector_panel->setViewToggles(
        {&m_show_log, &m_show_spectrum, &m_show_properties, &m_show_node_editor});
    m_inspector_panel->onParamChange = [this](const IComponentEngine &engine) {
        markDirty();
        noteWidgetEdit("Edit " + InspectorPanel::componentLabel(engine));
    };
    m_graph_widget->drawComponentProperties = [this](int node_id) {
        auto *engine = m_circuit_runtime.components().find(node_id);
        if (!engine)
            return false;
        ImGui::TextWrapped("Properties: %s", InspectorPanel::componentLabel(*engine).c_str());
        ImGui::Separator();
        m_inspector_panel->drawComponentParameters(*engine);
        return true;
    };

    m_library_browser = std::make_unique<LibraryBrowserWidget>(m_library);
    refreshExtensions();
    m_library_browser->onInsert = [this](const ComponentDefinition &def) {
        // Placement and its position are one undo record.
        m_editor_commands.beginEditGroup("Add " + def.part_number);
        EditGroupGuard group(m_editor_commands);
        std::string feedback;
        if (const auto *component = addLibraryPart(def, &feedback)) {
            const int node_id = component->graphNodeId();
            m_graph_widget->placeInView(node_id);
            m_graph_widget->selectNode(node_id);
            m_show_node_editor = true;
            m_graph_widget->showNotice("Added " + def.part_number + " · Ctrl+Z to undo",
                                       ImGui::GetTime());
        }
        group.close();
        return feedback;
    };

    m_library_browser->onNewComponent = [this]() { openNewComponentForm("amplifier"); };
    m_library_browser->onRefresh = [this]() { refreshExtensions(); };
    m_library_browser->onTeamSettings = [this]() {
        m_show_settings = true;
        m_focus_settings = true;
    };
    m_library_browser->onEditComponent = [this](const ComponentDefinition &def) {
        openEditComponentForm(def);
    };
    m_library_browser->onDeleteComponent = [this](const ComponentDefinition &def) {
        namespace fs = std::filesystem;
        std::vector<fs::path> roots{projectLibraryRoot()};
        if (auto global = globalLibraryRoot(); !global.empty())
            roots.push_back(std::move(global));
        const auto location = libraryDefinitionLocation(def);
        const auto name = def.part_number;
        const auto result = m_library.removeEntry(def, roots);
        if (result.status == ComponentLibraryDeleteStatus::Deleted) {
            LOG_INFO("ComponentLibrary: deleted %s", location.c_str());
            refreshExtensions();
            if (result.message.empty())
                return "Deleted " + name + "\nDefinition: " + location;
            return "Deleted " + name + " with file errors\nDefinition: " + location + "\n" +
                   result.message;
        }
        return "Delete failed: " + name + "\nDefinition: " + location + "\n" + result.message;
    };

    m_spectrum_widget = std::make_unique<SpectrumAnalyzerWidget>(m_spectrum_engine,
                                                                 m_circuit_runtime.viewManager());
    m_na_widget = std::make_unique<NetworkAnalyzerWidget>(m_na_engine, m_circuit_runtime.graph());
    m_sparam_viewer_widget = std::make_unique<SParameterViewerWidget>(m_sparam_viewer_model);
    m_sparam_viewer_widget->onAddFile = [this]() { openSparamViewerFileDialog(); };
    m_git_history_widget = std::make_unique<GitHistoryWidget>(m_git_history_model);
    m_filter_synthesis_widget = std::make_unique<FilterSynthesisWidget>();
    m_receiver_requirements_widget = std::make_unique<ReceiverRequirementsWidget>();
    m_receiver_requirements_widget->onChange = [this]() {
        markDirty();
        m_rf_budget_evaluation_dirty = true;
        noteWidgetEdit("Edit requirements");
    };
    m_receiver_requirements_widget->onOpenNetworkAnalyzer = [this]() {
        m_show_utility_space = true;
        m_show_na = true;
        ImGui::SetWindowFocus("Network Analyzer");
    };
    m_receiver_requirements_widget->onShowMeasuredFailure = [this](double frequency,
                                                                   const char *metric) {
        m_na_widget->showFailure(frequency, metric);
        m_show_utility_space = true;
        m_show_na = true;
        ImGui::SetWindowFocus("Network Analyzer");
    };
    m_rf_budget_widget = std::make_unique<RfBudgetWidget>();
    m_rf_budget_widget->onChange = [this]() {
        markDirty();
        m_rf_budget_evaluation_dirty = true;
        noteWidgetEdit("Edit RF budget");
    };
    m_rf_budget_widget->onRefresh = [this]() { m_rf_budget_evaluation_dirty = true; };
    m_power_meter_widget =
        std::make_unique<PowerMeterWidget>(m_power_meter_engine, m_circuit_runtime.graph());
    // Sweep-param/Point A/B edits in the Network Analyzer panel are project
    // state (persisted by ProjectSerializer) — mark the project dirty exactly
    // like InspectorPanel::onParamChange does for component params.
    m_na_widget->onParamChange = [this]() {
        markDirty();
        noteWidgetEdit("Set analyzer points");
    };
    m_calculator_widget = std::make_unique<PfbCalculatorWidget>(m_circuit_runtime.components());
    m_calculator_widget->onParamChange = [this]() {
        markDirty();
        noteWidgetEdit("Edit filter design");
    };
    m_calculator_widget->onExport = [this](const PfbFilterDesign &design,
                                           PfbCoefficientFormat format) {
        exportPfbCoefficientsDialog(design, format);
    };
    m_test_flow_widget =
        std::make_unique<TestFlowWidget>(m_circuit_runtime.components(), m_circuit_runtime.graph());
    m_test_flow_widget->circuitVersion = [this]() {
        return std::pair{m_circuit_runtime.epoch(), m_editor_commands.revision()};
    };

    // Ensure all engine nodes are registered with the widget's imnodes context
    // so saveProject() can read node positions (GetNodeEditorSpacePos) without
    // crashing even before the first render frame.
    m_graph_widget->syncNodesFromEngine();

    load_window_states();

    // Offer the guided walkthrough once, on the first launch of a given build.
    // Tutorial visibility itself is transient session state, so it is not
    // persisted through SessionState — only the completion marker is durable.
    m_show_tutorial_first_run_prompt = !m_tutorial_state.completed();

    // --- Agent host & API -------------------------------------------------
    AppAgentHost::Hooks agent_hooks;
    agent_hooks.capture = [this]() { return m_serializer->toJson({std::nullopt, false}); };
    agent_hooks.project_name = [this]() -> std::optional<std::string> {
        if (m_current_project_path.empty())
            return std::nullopt;
        return std::filesystem::path(m_current_project_path).stem().string();
    };
    agent_hooks.project_path = [this]() -> std::optional<std::string> {
        if (m_current_project_path.empty())
            return std::nullopt;
        return m_current_project_path;
    };
    agent_hooks.project_library_root = [this]() { return projectLibraryRoot().string(); };
    agent_hooks.save_project = [this](const std::string &path) { return saveProject(path); };
    agent_hooks.graph_list = [this]() -> AgentGraphList {
        AgentGraphList list;
        for (const auto &record : m_serializer->graphCollection().graphs)
            list.names.push_back(record.name);
        list.active = m_serializer->graphCollection().active;
        return list;
    };
    agent_hooks.switch_graph = [this](int index) { return switchGraph(index); };
    agent_hooks.saved_project_data_files = [this]() { return m_last_saved_data_files; };
    agent_hooks.receiver_requirements = [this]() { return m_receiver_requirements; };
    // The agent API opens the checkpoint and calls EditorCommands::markModified() itself.
    agent_hooks.set_receiver_requirements = [this](const ReceiverRequirementsSet &set) {
        m_receiver_requirements = set;
        m_rf_budget_evaluation_dirty = true;
    };
    agent_hooks.rf_budget = [this]() { return m_rf_budget; };
    agent_hooks.set_rf_budget = [this](const RfBudget &budget) {
        m_rf_budget = budget;
        m_rf_budget_evaluation_dirty = true;
    };
    agent_hooks.frequency_plan_inputs = [this]() { return m_frequency_plan_widget->inputs(); };
    agent_hooks.set_frequency_plan_inputs = [this](const FrequencyPlanWidget::Inputs &inputs) {
        m_frequency_plan_widget->inputs() = inputs;
    };
    agent_hooks.refresh_component_library = [this]() { refreshExtensions(); };
    agent_hooks.export_design_report = [this](const std::string &path, std::string &error) {
        return exportDesignReport(path, error);
    };
    // One undo record per tool call. A widget edit still pending when the call begins is committed
    // into it rather than left for the next frame.
    agent_hooks.begin_edit_group = [this]() {
        commitPendingWidgetEdit();
        m_editor_commands.beginEditGroup("Agent");
    };
    agent_hooks.end_edit_group = [this](const std::string &label) {
        (void)m_editor_commands.endEditGroup(label);
    };
    agent_hooks.load_project = [this](const std::string &path) {
        AgentProjectLoadResult result;
        result.loaded = loadProject(path);
        // A failed load that reset the serializer still replaced the open circuit.
        result.cleared = !result.loaded && m_serializer->lastLoadReset();
        return result;
    };
    m_agent_host = std::make_unique<AppAgentHost>(*m_graph_widget, std::move(agent_hooks));
    if (m_file_dialog_service)
        m_agent_host->setFileDialogService(m_file_dialog_service.get());

    m_agent_api = std::make_unique<AgentApi>(AgentApiContext{m_editor_commands, m_circuit_runtime,
                                                             m_library, m_na_engine, m_na_host,
                                                             m_spectrum_engine, *m_agent_host});

    m_agent_server =
        std::make_unique<AgentServer>(*m_agent_api, *m_agent_host, AgentServerConfig{});
    m_agent_panel_widget.onServerToggled = [this](bool enabled) {
        std::string error;
        if (!setAgentServerEnabled(enabled, &error))
            LOG_ERROR("Could not start agent server: %s", error.c_str());
    };
    m_agent_panel_widget.onRevert = [this](std::uint64_t checkpoint_id) {
        revertAgentCheckpoint(checkpoint_id);
    };
}

bool RfSimulatorApp::setAgentServerEnabled(bool enabled, std::string *error) {
    if (error)
        error->clear();

    if (!enabled) {
        if (m_agent_server)
            m_agent_server->stop();
        m_agent_server_enabled = false;
        m_agent_startup_error.clear();
        m_state.saveBool("Agent", "ServerEnabled", false);
        return true;
    }

    // Persist the user's opt-in even if startup fails so the next launch can
    // retry on the next process start.
    m_agent_server_enabled = true;
    m_state.saveBool("Agent", "ServerEnabled", true);
    if (m_agent_server && m_agent_server->running()) {
        m_agent_startup_error.clear();
        return true;
    }

    const auto fail = [this, error](const std::string &message) {
        m_agent_startup_error = message;
        if (error)
            *error = message;
        return false;
    };
    std::string start_error;
    try {
        const auto endpoint_directory = defaultAgentEndpointDirectory(&start_error);
        if (!endpoint_directory)
            return fail(start_error.empty() ? "could not determine agent endpoint directory"
                                            : start_error);
        if (!ensurePrivateDirectory(*endpoint_directory, &start_error))
            return fail(start_error.empty() ? "could not prepare agent endpoint directory"
                                            : start_error);

        AgentServerConfig config;
        config.endpoint_file = *endpoint_directory /
                               agentEndpointFileName(agentInstallKey(currentExecutableDirectory()));
        config.app_version = APP_VERSION;
        m_agent_server =
            std::make_unique<AgentServer>(*m_agent_api, *m_agent_host, std::move(config));
        if (!m_agent_server->start(&start_error))
            return fail(start_error.empty() ? "could not start agent server" : start_error);
        m_agent_startup_error.clear();
        return true;
    } catch (const std::exception &exception) {
        return fail(exception.what());
    }
}

void RfSimulatorApp::startAgentServerIfEnabled() {
    if (!m_agent_server_enabled)
        return;

    std::string error;
    if (!setAgentServerEnabled(true, &error))
        LOG_ERROR("Could not start agent server: %s", error.c_str());
}

bool RfSimulatorApp::agentServerRunning() const {
    return m_agent_server && m_agent_server->running();
}

bool RfSimulatorApp::testStartAgentServer(AgentServerConfig config, std::string *error) {
    if (m_agent_server)
        m_agent_server->stop();
    m_agent_server = std::make_unique<AgentServer>(*m_agent_api, *m_agent_host, std::move(config));
    return m_agent_server->start(error);
}

AgentServer *RfSimulatorApp::testAgentServer() { return m_agent_server.get(); }

AgentToolResult RfSimulatorApp::testAgentCall(const std::string &tool,
                                              nlohmann::ordered_json arguments) {
    AgentCall call{tool, std::move(arguments), "test"};
    return m_agent_api->execute(call);
}

AppAgentHost &RfSimulatorApp::testAgentHost() { return *m_agent_host; }

AgentApi &RfSimulatorApp::testAgentApi() { return *m_agent_api; }

// --- Measurement-chain host adapter ----------------------------------------
// The app resolves live engines through ComponentRegistry and creates each
// private clone pass with its own graph/registry and type-registry factory.

RfSimulatorApp::NaHost::NaHost(const ComponentRegistry &components) : m_components(components) {}

IComponentEngine *RfSimulatorApp::NaHost::componentForNode(int graph_node_id) const {
    return m_components.find(graph_node_id);
}

std::unique_ptr<IMeasurementChainScratch> RfSimulatorApp::NaHost::beginScratchPass() const {
    return std::make_unique<RfSimulatorApp::NaScratch>();
}

RfSimulatorApp::NaScratch::NaScratch() : m_registry(m_graph, m_view) {}

IComponentEngine *RfSimulatorApp::NaScratch::createClone(std::string_view type, int id) {
    const auto *desc = ComponentTypeRegistry::instance().find(type);
    if (!desc)
        return nullptr;
    return desc->create(m_registry, m_graph, id);
}

void RfSimulatorApp::addComponent(const ComponentTypeDescriptor *desc, ImVec2 pos) {
    // One record: the node, where the canvas placed it, and anything the factory configured.
    m_editor_commands.beginEditGroup("Add component");
    EditGroupGuard group(m_editor_commands);
    IComponentEngine *comp = m_editor_commands.createComponent(desc->create);
    if (!comp)
        return;
    m_graph_widget->setNodeEditorSpacePosition(comp->graphNodeId(), pos);
    std::string label = "Add component";
    for (const GraphNode &node : m_circuit_runtime.graph().nodes()) {
        if (node.node_id == comp->graphNodeId())
            label = "Add " + node.label;
    }
    group.close(label);
}

void RfSimulatorApp::syncComponentViews() {
    m_pfb_views.sync(m_circuit_runtime.components(), m_state);
}

std::vector<SParameterViewerWidget::Source> RfSimulatorApp::sparamViewerSources() const {
    std::vector<SParameterViewerWidget::Source> sources;
    for (const ComponentDefinition *definition : m_library.all()) {
        const auto path = componentDataFilePath(*definition, "s_parameters");
        if (!path)
            continue;
        std::string label =
            definition->part_number.empty() ? definition->description : definition->part_number;
        if (!definition->manufacturer.empty())
            label += " (" + definition->manufacturer + ")";
        label += " (library)";
        sources.push_back({"library:" + definition->source_path, label, path->string()});
    }
    for (const GraphNode &node : m_circuit_runtime.graph().nodes()) {
        const IComponentEngine *component = m_circuit_runtime.components().find(node.node_id);
        if (component == nullptr)
            continue;
        const std::string &path = component->sparamFilepath();
        if (path.empty())
            continue;
        std::string label = node.part_number.empty() ? node.label : node.part_number;
        if (label.empty())
            label = std::string(component->type_name());
        label += " (placed #" + std::to_string(node.node_id) + ")";
        sources.push_back({"placed:" + std::to_string(node.node_id) + ":" + path, label, path});
    }
    return sources;
}

void RfSimulatorApp::openSparamViewerFileDialog() {
    if (!m_file_dialog_service)
        return;
    m_file_dialog_service->requestOpenFile(
        "Open S-Parameter File",
        {"S-parameter Files", "*.s1p *.s2p *.s3p *.s4p *.s5p *.s6p *.s7p *.s8p *.s9p"},
        [this](const std::vector<std::string> &paths) {
            if (paths.empty() || paths.front().empty())
                return;
            const std::string &path = paths.front();
            std::string label = std::filesystem::path(path).filename().string();
            if (label.empty())
                label = path;
            label += " (file)";
            m_sparam_viewer_widget->addSource("file:" + path, label, path);
        });
}

void RfSimulatorApp::load_window_states() {
    m_show_log = m_state.loadBool("WindowState", "Log", true);
    m_show_spectrum = m_state.loadBool("WindowState", "SpectrumAnalyzer", true);
    m_show_na = m_state.loadBool("WindowState", "NetworkAnalyzer", false);
    m_show_sparam_viewer = m_state.loadBool("WindowState", "SParameterViewer", false);
    m_show_git_history = m_state.loadBool("WindowState", "GitHistory", false);
    m_show_power_meter = m_state.loadBool("WindowState", "PowerMeter", false);
    m_show_properties = m_state.loadBool("WindowState", "Properties", true);
    m_show_node_editor = m_state.loadBool("WindowState", "NodeEditor", true);
    m_show_help = m_state.loadBool("WindowState", "Help", false);
    // SessionState persists only on Windows; elsewhere the toggle resets to on.
    m_show_utility_space = m_state.loadBool("WindowState", "UtilitySpace", true);
    m_show_receiver_requirements = m_state.loadBool("WindowState", "ReceiverRequirements", false);
    m_show_rf_budget = m_state.loadBool("WindowState", "RfBudget", false);
    m_show_frequency_planner = m_state.loadBool("WindowState", "FrequencyPlanner", false);
    m_show_filter_designer = m_state.loadBool("WindowState", "FilterDesigner", false);
    m_show_calculator = m_state.loadBool("WindowState", "FilterCalculator", false);
    m_show_test_flow = m_state.loadBool("WindowState", "TestFlow", false);
    m_show_agent = m_state.loadBool("WindowState", "Agent", false);
    m_agent_server_enabled = m_state.loadBool("Agent", "ServerEnabled", false);
    // The startup check is on unless Settings turned it off. SessionState persists this on Windows.
    m_check_updates_on_startup = m_state.loadBool("Updates", "CheckOnStartup", true);
    // The recent-project list is session state like the panel toggles: it
    // survives a run (Windows only) and never enters the project file. A
    // missing key reads as "", which terminates the list below.
    m_recent_projects.clear();
    for (std::size_t i = 0; i < kMaxRecentProjects; ++i) {
        const std::string entry =
            m_state.load("RecentFiles", ("File" + std::to_string(i)).c_str(), "");
        if (entry.empty())
            break;
        m_recent_projects.push_back(entry);
    }
    // Markers are display cursors, not project data: like the panel toggles they
    // persist through SessionState (Windows only) and never enter the serializer.
    const std::string marker_state = m_state.load("SpectrumAnalyzer", "Markers", "");
    if (!marker_state.empty() && m_spectrum_widget)
        m_spectrum_widget->setMarkerSessionState(marker_state);
    // The peak table is view state too; only its visibility needs to survive a run.
    if (m_spectrum_widget)
        m_spectrum_widget->setPeakTableVisible(
            m_state.loadBool("SpectrumAnalyzer", "PeakTable", false));
    // The harmonic measurement follows the same rule: its visibility is view state.
    if (m_spectrum_widget)
        m_spectrum_widget->setHarmonicsVisible(
            m_state.loadBool("SpectrumAnalyzer", "Harmonics", false));
    // The IM3 measurement is view state on the same terms.
    if (m_spectrum_widget)
        m_spectrum_widget->setIm3Visible(m_state.loadBool("SpectrumAnalyzer", "Im3", false));
    // Channel power / ACLR and occupied bandwidth are view state too.
    if (m_spectrum_widget)
        m_spectrum_widget->setChannelPowerVisible(
            m_state.loadBool("SpectrumAnalyzer", "ChannelPower", false));
    if (m_spectrum_widget)
        m_spectrum_widget->setOccupiedBandwidthVisible(
            m_state.loadBool("SpectrumAnalyzer", "OccupiedBandwidth", false));
}

bool RfSimulatorApp::duplicateComponent(int graph_node_id) {
    IComponentEngine *src = m_circuit_runtime.components().find(graph_node_id);
    if (!src)
        return false;

    // Capture source position before creating the new node
    ImNodes::EditorContextSet(m_graph_widget->context());
    ImVec2 src_pos = ImNodes::GetNodeEditorSpacePos(graph_node_id);
    constexpr float OFFSET = 40.0f;

    // Capture the source label and part number for the duplicate and its undo label.
    std::string src_part_number;
    std::string src_label = "component";
    int src_rotation = 0;
    int src_footprint_rotation = 0;
    for (const auto &gn : m_circuit_runtime.graph().nodes()) {
        if (gn.node_id == graph_node_id) {
            src_part_number = gn.part_number;
            src_label = gn.label;
            src_rotation = gn.rotation_quarters;
            src_footprint_rotation = gn.footprint_rotation_quarters;
            break;
        }
    }

    // Clone via the registry: create a default engine, then copy params through
    // serialize/deserialize inside the factory, so component-bound views are
    // created for the fully configured copy.
    const auto *desc = ComponentTypeRegistry::instance().find(src->type_name());
    if (!desc)
        return false;
    // One record: the copy, its placement, and the library part number it carries.
    m_editor_commands.beginEditGroup("Duplicate component");
    EditGroupGuard group(m_editor_commands);
    if (m_test_throw_on_next_duplicate) {
        m_test_throw_on_next_duplicate = false;
        throw std::runtime_error("test duplicate failure");
    }
    IComponentEngine *copy = m_editor_commands.createComponent(
        [desc, src](ComponentRegistry &components, NodeGraphEngine &graph, int id) {
            IComponentEngine *engine = desc->create(components, graph, id);
            if (engine)
                engine->copyConfigurationFrom(*src);
            return engine;
        });
    if (!copy)
        return false;
    int new_nid = copy->graphNodeId();
    // Register with imnodes pool and set position
    m_graph_widget->setNodeEditorSpacePosition(new_nid,
                                               ImVec2(src_pos.x + OFFSET, src_pos.y + OFFSET));
    // Copy library part number
    if (!src_part_number.empty())
        m_graph_editor_actions.setNodePartNumber(new_nid, src_part_number);
    // Copy the glyph rotation (TRS-90) and the footprint rotation (TRS-112)
    if (src_rotation != 0)
        m_graph_editor_actions.setNodeRotation(new_nid, src_rotation);
    if (src_footprint_rotation != 0)
        m_graph_editor_actions.setNodeFootprintRotation(new_nid, src_footprint_rotation);
    group.close("Duplicate " + src_label);
    return true;
}

std::string RfSimulatorApp::componentClipboardText() const { return m_component_clipboard; }

bool RfSimulatorApp::componentClipboardAvailable() const {
    const std::string text = componentClipboardText();
    return !text.empty() && componentClipboardIsValid(text);
}

bool RfSimulatorApp::copySelectedComponents(const std::vector<int> &node_ids) {
    const std::string payload = m_editor_commands.copyComponents(node_ids);
    if (payload.empty())
        return false;
    m_component_clipboard = payload;
    return true;
}

NodeGraphPasteResult RfSimulatorApp::pasteComponentClipboard(LayoutPoint target_grid_position) {
    NodeGraphPasteResult outcome;
    const std::string payload = componentClipboardText();
    if (payload.empty()) {
        outcome.error = "There are no copied components to paste.";
        return outcome;
    }
    ComponentPasteResult pasted = m_editor_commands.pasteComponents(payload, target_grid_position);
    outcome.node_ids = std::move(pasted.node_ids);
    outcome.error = std::move(pasted.error);
    return outcome;
}

IComponentEngine *RfSimulatorApp::addLibraryPart(const ComponentDefinition &requested,
                                                 std::string *feedback) {
    const auto part = m_library.findPart(requested.type, requested.part_number);
    const auto *effective = part.effective();
    if (!effective) {
        const auto error = part.diagnostic(requested.type, requested.part_number);
        LOG_WARN("%s", error.c_str());
        if (feedback)
            *feedback = "Add refused: " + error;
        return nullptr;
    }
    const auto result = m_editor_commands.addLibraryPart(m_library, *effective);
    if (feedback) {
        const auto location = libraryDefinitionLocation(*effective);
        if (result.component)
            *feedback = "Added " + effective->part_number + "\nDefinition: " + location +
                        libraryActionModel(*result.component, result.library_diagnostics);
        else
            *feedback = "Add refused: " + effective->part_number + "\nDefinition: " + location +
                        "\n" + result.library_diagnostics.front();
    }
    return result.component;
}

ComponentSwapResult RfSimulatorApp::swapLibraryPart(int graph_node_id,
                                                    const ComponentDefinition &definition) {
    if (!m_circuit_runtime.components().find(graph_node_id)) {
        ComponentSwapResult missing;
        missing.error = "The component is no longer in the circuit.";
        return missing;
    }
    // The replacement takes the predecessor's canvas spot and keeps its instrument points. The
    // Network Analyzer Point A/B and the Power Meter source are app state the command cannot see.
    const ImVec2 position = m_graph_widget->editorPositionForSave(graph_node_id);
    // The predecessor's label is read now: the swap retires its graph node.
    std::string old_label = "component";
    for (const GraphNode &node : m_circuit_runtime.graph().nodes()) {
        if (node.node_id == graph_node_id)
            old_label = node.label;
    }
    const std::vector<int> instrument_pins = {m_na_engine.pointAPin(), m_na_engine.pointBPin(),
                                              m_power_meter_widget->sourcePin()};
    // The successor is a new engine under a new graph node, so sync() builds its views with the
    // defaults for a new PFB. Read the PFB Channels visibility set on the predecessor first.
    const auto visibility = m_pfb_views.gridVisibilityFor(graph_node_id);
    // One record: the swap and the canvas spot the successor inherits.
    m_editor_commands.beginEditGroup("Change component");
    EditGroupGuard group(m_editor_commands);
    auto swap =
        m_editor_commands.swapLibraryPart(m_library, definition, graph_node_id, instrument_pins);
    if (!swap.component)
        return swap;

    if (visibility)
        m_pfb_views.setGridVisibilityFor(swap.new_graph_node_id, *visibility);

    const auto moved = [&swap](int pin) {
        const auto it = swap.pin_map.find(pin);
        return it == swap.pin_map.end() ? pin : it->second;
    };
    m_na_engine.setPointA(moved(m_na_engine.pointAPin()));
    m_na_engine.setPointB(moved(m_na_engine.pointBPin()));
    m_power_meter_widget->setSourcePin(moved(m_power_meter_widget->sourcePin()));
    m_graph_widget->setNodeEditorSpacePosition(swap.new_graph_node_id, position);
    m_graph_widget->selectNode(swap.new_graph_node_id);
    group.close("Change " + old_label + " to " + definition.part_number);
    return swap;
}

void RfSimulatorApp::closeProject() { newProject(); }

void RfSimulatorApp::newProject() {
    // The outgoing project's viewport is saved under its own key before the
    // collection resets; the fresh untitled project has no key until it gets a
    // path through Save As or a load.
    saveViewportPan();
    m_bound_project_path.clear();
    m_power_meter_widget->clearSource();
    m_serializer->reset();
    syncComponentViews();
    m_spectrum_widget->setProbes({});
    m_na_widget->clearFailure();
    m_current_project_path.clear();
    refreshExtensions();
    m_git_history_widget->setProjectPath({});
    m_editor_commands.markClean();
    m_editor_commands.clearHistory();
    // The reset replaced every engine, so the panel's snapshots and result refer
    // to a circuit that no longer exists. The retained flow selection is
    // revalidated against the new circuit by the panel itself.
    m_test_flow_widget->resetAfterCircuitReload();

    m_agent_host->clearCheckpoints();
    m_agent_api->noteProjectReplaced(AgentReplacementCause::NewProject);
}

bool RfSimulatorApp::switchGraph(const int target) {
    // A pending widget edit belongs to the graph it was made on: commit it
    // before anything else, including the refusal checks, exactly as
    // agent_hooks.begin_edit_group() does (app.cpp). The edit lands in the
    // old record even when the switch is then refused.
    commitPendingWidgetEdit();
    // A refused switch must leave everything else untouched: the refusal
    // checks run before any capture.
    if (m_agent_api->flowRunActive() || m_test_flow_widget->runActive()) {
        LOG_WARN("Graph switch refused while a test flow run is in progress");
        return false;
    }
    // The outgoing graph's viewport goes under its own key before the active
    // record changes; the path member survives the switch (the records still
    // belong to that project's collection), so restore applies to the target
    // graph under the same project.
    saveViewportPan();
    if (!m_serializer->switchGraph(target))
        return false;
    restoreViewportPan();

    // The switch replaced every engine and reused node ids, like New and a
    // project load: undo must not carry records across graphs (a kept history
    // would restore stale NA pin ids into the new graph, because captureAppState
    // mixes project-level keys with graph-coupled na_points). clearHistory()
    // recaptures the baseline only; the dirty state is untouched.
    m_editor_commands.clearHistory();
    afterGraphActivation();
    return true;
}

void RfSimulatorApp::afterGraphActivation() {
    // Stale selection IDs can re-target nodes or links in the new graph.
    ImNodes::EditorContextSet(m_graph_widget->context());
    ImNodes::ClearNodeSelection();
    ImNodes::ClearLinkSelection();

    // Component-bound views follow the replacement, in newProject()'s order.
    syncComponentViews();
    m_power_meter_widget->clearSource();
    m_spectrum_widget->setProbes({});
    m_na_widget->clearFailure();
    m_test_flow_widget->resetAfterCircuitReload();

    // The on-disk file held whichever record was active at save time, not the
    // graph that is live now: keeping the path would let Ctrl+S overwrite that
    // file with the switched record's state while the dirty check never fires
    // (a switch leaves dirty untouched). Clearing it forces Save As without
    // changing the collection's bound project directory or its catalog.
    m_current_project_path.clear();
    m_git_history_widget->setProjectPath({});

    m_agent_host->clearCheckpoints();
    m_agent_api->noteProjectReplaced(AgentReplacementCause::SwitchedGraph);
}

bool RfSimulatorApp::addGraph(const std::string &name) {
    if (!m_serializer->addGraph(name))
        return false;
    markDirty();
    return true;
}

bool RfSimulatorApp::renameGraph(const int target, const std::string &name) {
    if (!m_serializer->renameGraph(target, name))
        return false;
    markDirty();
    return true;
}

bool RfSimulatorApp::duplicateGraph(const int target, const std::string &name) {
    if (!m_serializer->duplicateGraph(target, name))
        return false;
    markDirty();
    return true;
}

bool RfSimulatorApp::deleteGraph(const int target) {
    const bool was_active = target == m_serializer->graphCollection().active;
    // Deleting the active graph replaces the live circuit under a running
    // test flow, so the refusal check runs before any mutation — the same
    // policy switchGraph enforces.
    if (was_active && (m_agent_api->flowRunActive() || m_test_flow_widget->runActive())) {
        LOG_WARN("Graph deletion refused while a test flow run is in progress");
        return false;
    }
    if (!m_serializer->removeGraph(target))
        return false;
    // A removal that abandons the active record restored the next one; its
    // app-level follow-ups run here, like a switch. A switch also clears the
    // save path, and here that is correct: the on-disk file no longer matches
    // the collection this project holds, so a bare Ctrl+S must not write it.
    if (was_active) {
        m_editor_commands.clearHistory();
        // Restore the successor's viewport without saving the removed graph's pan.
        restoreViewportPan();
        afterGraphActivation();
    }
    markDirty();
    return true;
}

// ---- Graphical overlay diff (TRS-68) ----

// Gathers the live circuit's components for the overlay's matcher, in registry
// order, with grid positions from the widget. Links use the same index
// space: component i of the registry order is old-revision component i.
std::vector<simulator::git_overlay::OverlayLiveComponent> RfSimulatorApp::overlayLiveComponents() {
    std::vector<simulator::git_overlay::OverlayLiveComponent> live;
    const std::filesystem::path project_dir =
        m_current_project_path.empty()
            ? std::filesystem::path()
            : std::filesystem::path(m_current_project_path).parent_path();
    live.reserve(m_circuit_runtime.components().size());
    for (IComponentEngine *component : m_circuit_runtime.components().all()) {
        simulator::git_overlay::OverlayLiveComponent entry;
        entry.node_id = component->graphNodeId();
        const auto *desc = ComponentTypeRegistry::instance().find(component->type_name());
        entry.type = desc ? desc->project_type : std::string(component->type_name());
        entry.params = component->serialize();
        relativizeSparamParams(entry.params, project_dir);
        // The owning node's stable identity (TRS-69).
        for (const GraphNode &node : m_circuit_runtime.graph().nodes()) {
            if (node.node_id == component->graphNodeId()) {
                entry.guid = node.guid;
                break;
            }
        }
        const ImVec2 position = m_graph_widget->gridPositionForSave(component->graphNodeId());
        entry.has_pos = true;
        entry.x = position.x;
        entry.y = position.y;
        live.push_back(std::move(entry));
    }
    return live;
}

// Classifies the widget's stored diff request against the live circuit. The
// old revision text comes from the model's last successful diff (already
// fetched); no new git call happens here. A refusal replaces the overlay with
// a status-only graph so the editor shows the reason.
void RfSimulatorApp::rebuildGitOverlay() {
    m_git_overlay = simulator::git_overlay::OverlayGraph{};
    if (!m_git_history_widget->lastDiffReady()) {
        m_git_overlay.status = "Summarize a diff in the Git History tab first.";
        return;
    }
    const GraphCollection &collection = m_serializer->graphCollection();
    const std::string graph_name =
        collection.graphs.empty()
            ? std::string(kDefaultGraphName)
            : collection.graphs[static_cast<std::size_t>(collection.active)].name;
    // The overlay compares the old revision against the live circuit, not the
    // diff's newer commit, so the summary says so on the right side.
    const std::string summary = m_git_history_model.diff().old_label + " -> live";
    m_git_overlay_model.build(m_git_history_model.lastOldText(), overlayLiveComponents(),
                              graph_name, overlayLiveLinks());
    m_git_overlay = m_git_overlay_model.graph();
    m_git_overlay.summary = summary;
}

// Gathers the live wiring in the registry's component-index space, matching
// graphToJson()'s pin-map walk: links whose pin is unknown are skipped.
std::vector<simulator::git_overlay::OverlayLiveLink> RfSimulatorApp::overlayLiveLinks() {
    std::vector<simulator::git_overlay::OverlayLiveLink> links;
    const std::span<IComponentEngine *const> components = m_circuit_runtime.components().all();
    struct PinInfo {
        std::size_t comp;
        int port;
        bool is_output;
    };
    std::unordered_map<int, PinInfo> pin_map;
    for (std::size_t i = 0; i < components.size(); ++i) {
        const int nid = components[i]->graphNodeId();
        for (const GraphNode &node : m_circuit_runtime.graph().nodes()) {
            if (node.node_id == nid) {
                for (std::size_t p = 0; p < node.input_pin_ids.size(); ++p)
                    pin_map[node.input_pin_ids[p]] = {i, static_cast<int>(p), false};
                for (std::size_t p = 0; p < node.output_pin_ids.size(); ++p)
                    pin_map[node.output_pin_ids[p]] = {i, static_cast<int>(p), true};
                break;
            }
        }
    }
    for (const GraphLink &link : m_circuit_runtime.graph().links()) {
        const auto from_it = pin_map.find(link.start_pin_id);
        const auto to_it = pin_map.find(link.end_pin_id);
        if (from_it == pin_map.end() || to_it == pin_map.end())
            continue;
        simulator::git_overlay::OverlayLiveLink entry;
        entry.from = static_cast<int>(from_it->second.comp);
        entry.from_port = from_it->second.port;
        entry.to = static_cast<int>(to_it->second.comp);
        entry.to_port = to_it->second.port;
        links.push_back(entry);
    }
    return links;
}

// Paints the classified overlay over the editor canvas. Both diff sides are
// grid-space (the committed file pos and the live read), so a ghost draws at
// the stored position offset by gridToScreenOffset(): grid-space -> screen.
void RfSimulatorApp::drawGitOverlay(ImDrawList *draw_list) {
    if (!m_show_git_overlay || draw_list == nullptr || !m_git_overlay.status.empty())
        return;
    if (m_git_overlay_side_by_side) {
        // The old revision in its own corner pane, docked inside the editor
        // window; the live canvas keeps its own drawing.
        const ImVec2 window_pos = ImGui::GetWindowPos();
        const ImVec2 pane_pos(window_pos.x + 8.0f, window_pos.y + 28.0f);
        ImGui::SetNextWindowPos(pane_pos, ImGuiCond_Appearing);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoSavedSettings;
        const std::string title =
            "Old revision##git_overlay_pane" + std::string(m_git_overlay.summary);
        if (ImGui::Begin(title.c_str(), nullptr, flags)) {
            ImDrawList *pane_list = ImGui::GetWindowDrawList();
            const ImVec2 pane_origin = ImGui::GetCursorScreenPos();
            drawOldGraphPane(pane_list, m_git_overlay, pane_origin);
            float max_x = pane_origin.x;
            float max_y = pane_origin.y;
            for (const auto &node : m_git_overlay.nodes)
                if (node.has_pos) {
                    max_x = std::max(max_x, pane_origin.x + node.old_x + 96.0f);
                    max_y = std::max(max_y, pane_origin.y + node.old_y + 64.0f);
                }
            ImGui::Dummy(ImVec2(max_x - pane_origin.x, max_y - pane_origin.y));
        }
        ImGui::End();
        return;
    }
    drawOverlayDiff(draw_list, m_git_overlay, m_graph_widget->gridToScreenOffset());
}

void RfSimulatorApp::drawGraphBar() {
    const GraphCollection &collection = m_serializer->graphCollection();
    if (collection.graphs.empty())
        return;
    if (collection.active < 0 || collection.active >= static_cast<int>(collection.graphs.size()))
        return;

    // The bar draws as an ordinary row of the Node Editor window, before
    // ImNodes::BeginNodeEditor() opens its canvas child (see the
    // drawAboveEditor hook in NodeGraphWidget::draw). Because the canvas
    // child begins below this row, nothing covers it: the widgets always
    // receive mouse input, and their row is visible whenever the Node Editor
    // itself is visible — no screen-anchored overlay that a canvas pan can
    // carry away, as the previous "##graph_bar" overlay window did.

    // The combo labels each item by its record's name. Selecting a different
    // entry switches graphs; a refused switch moves the highlight back on the
    // next frame because the cached preview reads the live active index.
    // Both fields keep a fixed width: an inline row stretches widgets to the
    // window's remaining width by default, and a value that changes width
    // must move no field.
    ImGui::SetNextItemWidth(180.0f);
    if (ImGui::BeginCombo("##graph_select", collection.graphs[collection.active].name.c_str())) {
        for (int index = 0; index < static_cast<int>(collection.graphs.size()); ++index) {
            const bool selected = index == collection.active;
            if (ImGui::Selectable(collection.graphs[index].name.c_str(), selected) && !selected)
                switchGraph(index);
        }
        ImGui::EndCombo();
    }

    // Name field feeding Add/Rename. An inline row takes the window's full
    // remaining width by default, which would push the Add/Rename/Duplicate/
    // Delete buttons onto their own lines, so the field keeps a fixed width.
    ImGui::PushID("graph_name");
    ImGui::SetNextItemWidth(180.0f);
    ImGui::InputText("##name", m_graph_name_buf.data(), m_graph_name_buf.size());
    ImGui::PopID();
    ImGui::SameLine();
    if (ImGui::Button("Add")) {
        if (addGraph(std::string(m_graph_name_buf.data())))
            m_graph_name_buf[0] = '\0';
    }
    ImGui::SameLine();
    if (ImGui::Button("Rename")) {
        m_graph_rename_target = collection.active;
        std::snprintf(m_graph_rename_buf.data(), m_graph_rename_buf.size(), "%s",
                      collection.graphs[collection.active].name.c_str());
        ImGui::OpenPopup("Rename graph?");
    }
    ImGui::SameLine();
    if (ImGui::Button("Duplicate")) {
        std::string base = collection.graphs[collection.active].name + " copy";
        std::string name = base;
        int suffix = 2;
        while (std::any_of(collection.graphs.begin(), collection.graphs.end(),
                           [&](const GraphRecord &record) { return record.name == name; }))
            name = base + " " + std::to_string(suffix++);
        duplicateGraph(collection.active, name);
    }
    // Delete sits behind the danger gap and always confirms first.
    ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button("Delete")) {
        m_graph_delete_target = collection.active;
        ImGui::OpenPopup("Delete graph?");
    }

    // Rename modal.
    if (m_graph_rename_target >= 0 &&
        ImGui::BeginPopupModal("Rename graph?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("##rename", m_graph_rename_buf.data(), m_graph_rename_buf.size());
        if (ImGui::Button("Cancel", ImVec2(120, 0))) {
            m_graph_rename_target = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Rename", ImVec2(120, 0))) {
            if (renameGraph(m_graph_rename_target, std::string(m_graph_rename_buf.data()))) {
                m_graph_rename_target = -1;
                ImGui::CloseCurrentPopup();
            }
            // A refusal (blank or taken name) keeps the modal open with the
            // typed text, like the Add button keeps its field.
        }
        ImGui::EndPopup();
    }

    // Delete modal: the live work of the active graph is discarded.
    if (m_graph_delete_target >= 0 &&
        ImGui::BeginPopupModal("Delete graph?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const int target = m_graph_delete_target;
        ImGui::Text("Delete graph \"%s\"? Its live work is discarded.",
                    collection.graphs[static_cast<size_t>(target)].name.c_str());
        if (ImGui::Button("Keep graph", ImVec2(120, 0))) {
            m_graph_delete_target = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
        if (ui::dangerButton("Delete", ImVec2(120, 0))) {
            if (deleteGraph(target)) {
                m_graph_delete_target = -1;
                ImGui::CloseCurrentPopup();
            }
            // A refusal (the last record, or a flow run in progress) keeps
            // the modal open; the log line names the reason.
        }
        ImGui::EndPopup();
    }
}

void RfSimulatorApp::requestTutorial() {
    // Same guard New/Open/Exit use — startTutorial() discards the current
    // project, so the user must get the chance to save first.
    if (isDirty()) {
        m_pending_action = PendingAction::Tutorial;
        m_show_unsaved_dialog = true;
    } else
        startTutorial();
}

void RfSimulatorApp::startTutorial() {
    // Reset to the same Generator + Amplifier pair the app seeds on first launch,
    // so every step's instruction matches what the user is actually looking at.
    newProject();
    if (const auto *descriptor = ComponentTypeRegistry::instance().find("generator")) {
        if (auto *engine = m_circuit_runtime.createComponent(descriptor->create))
            static_cast<SignalGeneratorEngine *>(engine)->addTone(100e6, -20.0);
    }
    if (const auto *descriptor = ComponentTypeRegistry::instance().find("amplifier"))
        m_circuit_runtime.createComponent(descriptor->create);
    // The tutorial seed is the starting circuit, not an edit (see the constructor).
    m_editor_commands.clearHistory();
    m_graph_widget->syncNodesFromEngine();

    // Every panel a step highlights must be on screen for the highlight to
    // resolve — the Component Library in particular is hidden by default.
    // The later feature steps (RF Budget, Receiver Requirements, Test Flow,
    // Agent) name their own View menu path, so their instruction opens the
    // panel; pre-opening it here would make that instruction toggle it closed.
    m_show_node_editor = true;
    m_show_properties = true;
    m_show_spectrum = true;
    m_show_library = true;

    m_tutorial_state.start();
    m_show_tutorial = true;
    m_na_widget->clearFailure();

    m_agent_api->noteProjectReplaced(AgentReplacementCause::Tutorial);
}

void RfSimulatorApp::testStartTutorial() { startTutorial(); }

void RfSimulatorApp::testMakeDirty() { markDirty(); }

// The test commands below forward to the same EditorCommands the editor uses,
// so fixtures built through them carry the editor's side effects (group
// boundaries, component-bound views, project revision).
IComponentEngine *RfSimulatorApp::testCreateComponent(std::string_view type, int engine_id) {
    const ComponentTypeDescriptor *descriptor = ComponentTypeRegistry::instance().find(type);
    return descriptor ? testCreateComponent(descriptor->create, engine_id) : nullptr;
}

IComponentEngine *RfSimulatorApp::testAddComponentAtPosition(std::string_view type,
                                                             ImVec2 position) {
    const ComponentTypeDescriptor *descriptor = ComponentTypeRegistry::instance().find(type);
    if (!descriptor)
        return nullptr;
    const std::size_t component_count = m_circuit_runtime.components().all().size();
    addComponent(descriptor, position);
    const auto components = m_circuit_runtime.components().all();
    return components.size() == component_count + 1 ? components.back() : nullptr;
}

IComponentEngine *RfSimulatorApp::testDuplicateComponent(int graph_node_id) {
    const std::size_t component_count = m_circuit_runtime.components().all().size();
    if (!duplicateComponent(graph_node_id))
        return nullptr;
    const auto components = m_circuit_runtime.components().all();
    return components.size() == component_count + 1 ? components.back() : nullptr;
}

IComponentEngine *RfSimulatorApp::testAddLibraryPart(const std::string &part_number) {
    for (const ComponentDefinition *definition : m_library.all()) {
        if (definition && definition->part_number == part_number)
            return addLibraryPart(*definition);
    }
    return nullptr;
}

std::string RfSimulatorApp::testSwapLibraryPart(int graph_node_id,
                                                const ComponentDefinition &definition) {
    return swapLibraryPart(graph_node_id, definition).error;
}

IComponentEngine *RfSimulatorApp::testCreateComponent(
    const std::function<IComponentEngine *(ComponentRegistry &, NodeGraphEngine &, int)> &factory,
    int engine_id) {
    if (!factory)
        return nullptr;
    // The fixture picks the engine id, so the runtime's counter is restored and
    // a later default-id component cannot collide with the test-chosen one.
    const int next_component_id = m_circuit_runtime.nextComponentId();
    const auto test_factory = [&factory, engine_id](ComponentRegistry &components,
                                                    NodeGraphEngine &graph, int) {
        return factory(components, graph, engine_id);
    };
    try {
        IComponentEngine *engine = m_editor_commands.createComponent(test_factory);
        m_circuit_runtime.setNextComponentId(next_component_id);
        return engine;
    } catch (...) {
        m_circuit_runtime.setNextComponentId(next_component_id);
        throw;
    }
}

std::optional<int> RfSimulatorApp::testConnectLink(int start_pin_id, int end_pin_id) {
    return m_editor_commands.connect(start_pin_id, end_pin_id);
}

bool RfSimulatorApp::testDisconnectLink(int link_id) {
    return m_editor_commands.disconnect(link_id);
}

bool RfSimulatorApp::testRemoveComponent(int graph_node_id) {
    return m_editor_commands.removeComponent(graph_node_id);
}

bool RfSimulatorApp::testAddProbePin(int pin_id) { return m_editor_commands.addProbePin(pin_id); }

bool RfSimulatorApp::testRemoveProbePin(int pin_id) {
    return m_editor_commands.removeProbePin(pin_id);
}

int RfSimulatorApp::testCreateGroup(std::string name, std::vector<int> member_node_ids) {
    return m_editor_commands.createGroup(std::move(name), std::move(member_node_ids));
}

bool RfSimulatorApp::testRemoveGroup(int group_id) {
    return m_editor_commands.removeGroup(group_id);
}

bool RfSimulatorApp::testSetGroupCollapsed(int group_id, bool collapsed) {
    return m_editor_commands.setGroupCollapsed(group_id, collapsed);
}

void RfSimulatorApp::markDirty() { m_editor_commands.markModified(); }

void RfSimulatorApp::noteWidgetEdit(std::string label) {
    // The first label of a gesture names the whole gesture.
    if (m_pending_widget_edit.empty())
        m_pending_widget_edit = std::move(label);
}

void RfSimulatorApp::flushWidgetEdit() {
    // A control that is still being dragged keeps writing; commit once it is released.
    if (ImGui::IsAnyItemActive())
        return;
    commitPendingWidgetEdit();
}

void RfSimulatorApp::commitPendingWidgetEdit() {
    if (m_pending_widget_edit.empty())
        return;
    std::string label = std::move(m_pending_widget_edit);
    m_pending_widget_edit.clear();
    m_editor_commands.commitEdit(label);
}

void RfSimulatorApp::undoEdit() {
    // The label names the record being undone, so it is read while the record still exists.
    const std::string label = m_editor_commands.undoLabel();
    if (m_editor_commands.undo())
        m_graph_widget->showNotice("Undo: " + label, ImGui::GetTime());
}

void RfSimulatorApp::redoEdit() {
    const std::string label = m_editor_commands.redoLabel();
    if (m_editor_commands.redo())
        m_graph_widget->showNotice("Redo: " + label, ImGui::GetTime());
}

void RfSimulatorApp::showRemovalNotice(std::size_t pushes_before) {
    // Only a record this entry point just pushed. The push counter is monotonic, so it still
    // answers after the history reached its cap and the push evicted the oldest record. Inside
    // an open edit group the record is pushed later, by the group's close, which shows the
    // notice itself.
    if (m_editor_commands.pushCount() == pushes_before)
        return;
    constexpr std::string_view kRemovePrefix = "Remove ";
    const std::string label = m_editor_commands.undoLabel();
    if (label.rfind(kRemovePrefix, 0) != 0)
        return;
    m_graph_widget->showNotice("Removed " + label.substr(kRemovePrefix.size()) +
                                   " \xC2\xB7 Ctrl+Z to undo",
                               ImGui::GetTime());
}

void RfSimulatorApp::refreshRfBudgetEvaluation() {
    if (!m_rf_budget_evaluation_dirty && m_rf_budget_library_revision == m_library_revision)
        return;
    m_rf_budget_evaluation = evaluateRfBudget(m_rf_budget, m_receiver_requirements, m_library);
    m_rf_budget_evaluation_dirty = false;
    m_rf_budget_library_revision = m_library_revision;
}

std::filesystem::path RfSimulatorApp::projectDirectory() const {
    namespace fs = std::filesystem;
    const auto &path =
        m_current_project_path.empty() ? m_bound_project_path : m_current_project_path;
    return path.empty() ? fs::current_path() : fs::absolute(path).parent_path().lexically_normal();
}

std::filesystem::path RfSimulatorApp::projectLibraryRoot() const {
    return projectDirectory() / "rf-sim-libraries";
}

void RfSimulatorApp::refreshExtensions() {
    namespace fs = std::filesystem;
    ++m_library_revision;
    m_rf_budget_evaluation_dirty = true;

    const auto project_root = projectDirectory();
    m_extension_manager.rescan(project_root);
    m_library = ComponentLibrary{};

    // Precedence (highest first): Project > Team > Global > Built-in >
    // extension data packs. Each scan records its DefinitionSource.
    LibraryRootsView roots;
    roots.project = (project_root / "rf-sim-libraries").string();
    m_library.scan(roots.project, DefinitionSource::Project);
    auto team_setting = SettingsStore{}.load("Library", "TeamRoot", "");
    if (!team_setting.empty()) {
        std::error_code ec;
        const auto path = fs::absolute(team_setting, ec);
        roots.team = ec ? team_setting : path.string();
    }
    roots.team_status = m_library.scan(roots.team, DefinitionSource::Team);
    m_settings_panel.setTeamRoot(std::move(team_setting));
    roots.global = globalLibraryRoot().string();
    m_library.scan(roots.global, DefinitionSource::Global);
    // Built-in examples: prefer the exe-relative install location
    // (<exe_dir>/component_data/library) so installed binaries find their
    // shipped data; fall back to the source-tree-relative path (CWD == repo
    // root) when running from a build tree. Same exe-relative convention as
    // layout/ and SessionState.
    const auto exe_builtin_library = fs::path(appExeDir()) / "component_data" / "library";
    const auto source_builtin_library = fs::absolute("component_data/library");
    roots.built_in = (fs::exists(exe_builtin_library) || !fs::exists(source_builtin_library)
                          ? exe_builtin_library
                          : source_builtin_library)
                         .string();
    m_library.scan(roots.built_in, DefinitionSource::BuiltIn);
    m_library_browser->setRoots(std::move(roots));

    for (const auto *pack : m_extension_manager.dataPacks()) {
        for (const auto &root : pack->library_roots)
            m_library.scan(root.string(), DefinitionSource::Extension);
    }
}

std::vector<ExtensionMenuEntry>
RfSimulatorApp::externalToolActions(const ExtensionManifest &manifest) const {
    if (!manifest.menus.empty())
        return manifest.menus;
    return {ExtensionMenuEntry{"tools", manifest.name}};
}

void RfSimulatorApp::runExternalTool(const ExtensionManifest &manifest,
                                     std::string_view action_label) {
    namespace fs = std::filesystem;

    // Fail closed for any caller: a tool that ships with the open project must
    // be explicitly trusted before its entry point is launched (issue #45).
    if (extensionRequiresTrust(manifest)) {
        m_extension_result_message = "Extension run failed: " + manifest.name +
                                     " is not trusted (it ships with the open project)";
        requestExtensionTrust(manifest);
        return;
    }

    const std::string effective_action_label =
        action_label.empty() ? manifest.name : std::string(action_label);
    const fs::path project_root = projectDirectory();
    const fs::path selected_path =
        m_current_project_path.empty() ? fs::path{} : fs::path(m_current_project_path);

    // Extension workspaces live under a canonical temp root. Manifest ids are
    // allowlist-validated at parse time, but a hand-built manifest could still
    // smuggle traversal into the workspace path, so refuse unless the
    // canonical workspace stays inside the run root (issue #80).
    const fs::path workspace_root = fs::temp_directory_path() / "rf-sim-extension-run";
    std::error_code ec;
    fs::create_directories(workspace_root, ec);
    if (ec || !canonicalPathWithinRoot(workspace_root, workspace_root / manifest.id)) {
        m_extension_result_message =
            "Extension run failed: extension id is not allowed for execution";
        return;
    }

    // The runner derives a fresh per-invocation workspace below this root, so
    // no stale-result cleanup is needed here (issue #80).
    const ExternalToolRequest request{"1", effective_action_label, project_root, selected_path,
                                      workspace_root / manifest.id};

    const auto result = m_external_tool_runner.run(manifest, request);
    m_extension_result_message = result.ok ? "Extension run succeeded: " + manifest.name
                                           : "Extension run failed: " + result.message;
    if (result.ok)
        refreshExtensions();
}

// Exhaustive so a new ExtensionStatusKind cannot silently report "Invalid" in
// the Extensions panel.
static const char *extensionStatusName(ExtensionStatusKind status) {
    switch (status) {
    case ExtensionStatusKind::Ok:
        return "Ok";
    case ExtensionStatusKind::Incompatible:
        return "Incompatible";
    case ExtensionStatusKind::Shadowed:
        return "Shadowed";
    case ExtensionStatusKind::Invalid:
        break;
    }
    return "Invalid";
}

void RfSimulatorApp::drawUpdateCheck() {
    if (!m_show_update_check)
        return;

    ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Check for Updates", &m_show_update_check,
                     ImGuiWindowFlags_AlwaysAutoResize)) {
        const auto &result = m_update_checker.result();
        for (const std::string &line : simulator::update_check::statusLines(result))
            ImGui::TextWrapped("%s", line.c_str());

        if (result.outcome == simulator::update_check::Outcome::UpdateAvailable &&
            ImGui::Button("Copy release page"))
            ImGui::SetClipboardText(result.release_url.c_str());

        ImGui::Separator();
        ImGui::BeginDisabled(m_update_checker.isChecking());
        if (ImGui::Button("Check again"))
            m_update_checker.start();
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Close"))
            m_show_update_check = false;
        ImGui::TextDisabled("A check runs at startup unless View > Preferences turns that off.");
        ImGui::TextDisabled("Otherwise a check happens only when you click Check for Updates.");
    }
    ImGui::End();
}

void RfSimulatorApp::startStartupUpdateCheckIfEnabled() {
    // Once per launch: main() calls this after construction, and the flag keeps a second call from
    // starting another fetch.
    if (m_startup_update_check_started)
        return;
    m_startup_update_check_started = true;
    if (!m_check_updates_on_startup)
        return;
    // Starts a detached worker and returns at once. A failure stays in the checker's result and
    // shows nothing; the title bar notice appears only for a newer release.
    m_update_checker.start();
}

void RfSimulatorApp::drawUpdateNotice(const std::string &text, const std::string &url) {
    // The amber tone the Settings window uses for its notes.
    constexpr ImVec4 kNoticeColor(1.0f, 0.75f, 0.35f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, kNoticeColor);
    const bool clicked = ImGui::Selectable(text.c_str(), false, ImGuiSelectableFlags_None,
                                           ImVec2(ImGui::CalcTextSize(text.c_str()).x, 0.0f));
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Open the release page: %s", url.c_str());
    if (!clicked)
        return;
    if (!simulator::update_check::isReleasePageUrl(url)) {
        LOG_WARN("Update notice: not opening %s, which is not a github.com release page",
                 url.c_str());
        return;
    }
    if (!m_open_release_page(url))
        LOG_WARN("Update notice: could not open %s in a browser", url.c_str());
}

// The "X.Y.Z (hash)" label drawAbout() shows, for test assertions.
std::string RfSimulatorApp::testAppVersionLabel() const {
    std::string version = appVersion();
    if (const std::string_view git_hash = APP_GIT_HASH; !git_hash.empty())
        version += " (" + std::string(git_hash) + ")";
    return version;
}

void RfSimulatorApp::drawAbout() {
    if (!m_show_about)
        return;

    ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("About TRS", &m_show_about, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Tiny RF Simulator (TRS)");
        const std::string version = testAppVersionLabel();
        ImGui::Text("Version %s", version.c_str());
        ImGui::TextDisabled("Apache License 2.0 — see LICENSE for the full text.");
        ImGui::Separator();
        ImGui::TextWrapped(
            "A node-based RF link-budget and spectrum simulator. Project, issues and "
            "releases: https://github.com/striderZA/Tiny-RF-Simulator");
        ImGui::Spacing();
        if (ImGui::Button("Copy version"))
            ImGui::SetClipboardText(version.c_str());
        ImGui::SameLine();
        if (ImGui::Button("Close"))
            m_show_about = false;
    }
    ImGui::End();
}

void RfSimulatorApp::drawIssueReportDetails() {
    if (!m_show_issue_report_details)
        return;

    ImGui::SetNextWindowSize(ImVec2(560.0f, 0.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Issue Report Details", &m_show_issue_report_details,
                     ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped(m_issue_report_open_failed
                               ? "Could not open the browser. Copy this URL into your browser:"
                               : "If the browser did not open, you can copy this URL:");
        ImGui::TextWrapped("%s", kIssueReportUrl);
        if (ImGui::Button("Copy report URL"))
            ImGui::SetClipboardText(kIssueReportUrl);
        ImGui::Separator();

        ImGui::TextWrapped("Environment summary preview — paste into the GitHub report if useful:");
        const std::string summary = issueEnvironmentSummary();
        std::vector<char> summary_buffer(summary.begin(), summary.end());
        summary_buffer.push_back('\0');
        ImGui::InputTextMultiline("Environment summary", summary_buffer.data(),
                                  summary_buffer.size(),
                                  ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 4.0f),
                                  ImGuiInputTextFlags_ReadOnly);
        if (ImGui::Button("Copy environment summary"))
            ImGui::SetClipboardText(summary.c_str());
        ImGui::SameLine();
        if (ImGui::Button("Close"))
            m_show_issue_report_details = false;
    }
    ImGui::End();
}

void RfSimulatorApp::drawExtensionsPanel() {
    if (!m_show_extensions)
        return;

    if (ImGui::Begin("Extensions", &m_show_extensions)) {
        if (ImGui::Button("Refresh"))
            refreshExtensions();
        if (!m_extension_result_message.empty())
            ImGui::TextWrapped("%s", m_extension_result_message.c_str());
        else
            ImGui::TextDisabled("No extension actions run yet.");

        ImGui::Separator();

        for (const auto &record : m_extension_manager.all()) {
            const bool has_manifest = record.manifest.has_value();
            const std::string label =
                has_manifest ? record.manifest->name : record.manifest_path.filename().string();

            ImGui::Text("%s [%s]", label.c_str(), extensionStatusName(record.status));
            if (has_manifest && record.status == ExtensionStatusKind::Ok &&
                record.manifest->kind == ExtensionKind::ExternalTool) {
                const bool needs_trust = extensionRequiresTrust(*record.manifest);
                if (m_extension_manager.isProjectLocal(*record.manifest))
                    drawExternalToolTrustControls(*record.manifest, needs_trust);
                if (!needs_trust) {
                    const auto actions = externalToolActions(*record.manifest);
                    for (std::size_t i = 0; i < actions.size(); ++i) {
                        ImGui::SameLine();
                        const std::string button_label = record.manifest->menus.empty()
                                                             ? "Run##" + record.manifest->id
                                                             : actions[i].label + "##" +
                                                                   record.manifest->id + "-" +
                                                                   std::to_string(i);
                        if (ImGui::Button(button_label.c_str()))
                            runExternalTool(*record.manifest, actions[i].label);
                    }
                }
            }

            if (!record.shadow_detail.empty()) {
                ImGui::Indent();
                ImGui::TextWrapped("Ignored: %s", record.shadow_detail.c_str());
                ImGui::Unindent();
            }

            if (!record.issues.empty()) {
                ImGui::Indent();
                for (const auto &issue : record.issues)
                    ImGui::TextWrapped("%s: %s", issue.field.c_str(), issue.message.c_str());
                ImGui::Unindent();
            }
        }
    }
    ImGui::End();
}

bool RfSimulatorApp::extensionRequiresTrust(const ExtensionManifest &manifest) const {
    return manifest.kind == ExtensionKind::ExternalTool &&
           m_extension_manager.isProjectLocal(manifest) &&
           !m_extension_trust.isApproved(manifest.root_dir);
}

std::vector<const ExtensionManifest *> RfSimulatorApp::toolsMenuEntries() const {
    std::vector<const ExtensionManifest *> entries;
    for (const auto *tool : m_extension_manager.externalTools()) {
        if (tool && !extensionRequiresTrust(*tool))
            entries.push_back(tool);
    }
    return entries;
}

void RfSimulatorApp::requestExtensionTrust(const ExtensionManifest &manifest) {
    m_pending_trust_manifest = manifest;
    m_show_extension_trust_prompt = true;
}

void RfSimulatorApp::grantPendingExtensionTrust() {
    if (m_pending_trust_manifest && !m_extension_trust.approve(*m_pending_trust_manifest))
        m_extension_result_message =
            "Extension trust could not be saved: " + m_extension_trust.storePath().string();
    m_pending_trust_manifest.reset();
    m_show_extension_trust_prompt = false;
}

void RfSimulatorApp::denyPendingExtensionTrust() {
    m_pending_trust_manifest.reset();
    m_show_extension_trust_prompt = false;
}

// The manifest supplies name and entry point, so the panel spells out the
// project-local origin and the exact file that would run before offering the
// only two actions: trust the folder, or revoke a previous decision.
void RfSimulatorApp::drawExternalToolTrustControls(const ExtensionManifest &manifest,
                                                   bool needs_trust) {
    ImGui::Indent();
    if (needs_trust)
        ImGui::TextWrapped("Untrusted (ships with the open project). Trust it to run it.");
    else
        ImGui::TextWrapped("Trusted (ships with the open project)");
    ImGui::TextWrapped("Entry point: %s", manifest.entry_path.string().c_str());
    ImGui::TextWrapped("Extension root: %s", manifest.root_dir.string().c_str());

    const auto entry = m_extension_trust.entryFor(manifest.root_dir);
    if (entry && (entry->id != manifest.id || entry->version != manifest.version ||
                  entry->entry_path != manifest.entry_path.generic_string()))
        ImGui::TextWrapped(
            "Trusted for a different manifest (id '%s', version %s, entry %s); revoke to review.",
            entry->id.c_str(), entry->version.c_str(), entry->entry_path.c_str());

    if (needs_trust) {
        if (ImGui::Button(("Trust...##" + manifest.id).c_str()))
            requestExtensionTrust(manifest);
    } else if (ImGui::Button(("Revoke trust##" + manifest.id).c_str())) {
        if (!m_extension_trust.revoke(manifest.root_dir))
            m_extension_result_message =
                "Extension trust could not be saved: " + m_extension_trust.storePath().string();
    }
    ImGui::Unindent();
}

void RfSimulatorApp::drawExtensionTrustPrompt() {
    if (m_show_extension_trust_prompt) {
        ImGui::OpenPopup("Untrusted Extension");
    }
    if (!ImGui::BeginPopupModal("Untrusted Extension", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;

    if (m_pending_trust_manifest) {
        const ExtensionManifest &manifest = *m_pending_trust_manifest;
        ImGui::TextWrapped("Run code from the project you have open?");
        ImGui::Separator();
        ImGui::Text("Name: %s", manifest.name.c_str());
        ImGui::Text("Id: %s", manifest.id.c_str());
        ImGui::Text("Version: %s", manifest.version.c_str());
        if (!manifest.author.empty())
            ImGui::Text("Author: %s", manifest.author.c_str());
        ImGui::TextWrapped("Entry point: %s", manifest.entry_path.string().c_str());
        ImGui::TextWrapped("Extension root: %s", manifest.root_dir.string().c_str());
        ImGui::Separator();
        ImGui::TextWrapped("This code ships with the open project and runs with your account's "
                           "rights. Trust it only if you have read it.");
    }

    ImGui::Spacing();
    if (ImGui::Button("Trust", ImVec2(140, 0))) {
        grantPendingExtensionTrust();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(140, 0))) {
        denyPendingExtensionTrust();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void RfSimulatorApp::noteRecentProject(const std::string &path) {
    if (path.empty())
        return;
    // One entry per project; the re-saved or re-opened file moves to the front.
    for (std::size_t i = 0; i < m_recent_projects.size(); ++i) {
        if (m_recent_projects[i] == path) {
            m_recent_projects.erase(m_recent_projects.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }
    m_recent_projects.insert(m_recent_projects.begin(), path);
    if (m_recent_projects.size() > kMaxRecentProjects)
        m_recent_projects.resize(kMaxRecentProjects);
    for (std::size_t i = 0; i < m_recent_projects.size(); ++i) {
        m_state.save("RecentFiles", ("File" + std::to_string(i)).c_str(),
                     m_recent_projects[i].c_str());
    }
    // Erase the key that would trail the shortened list.
    m_state.save("RecentFiles", ("File" + std::to_string(m_recent_projects.size())).c_str(), "");
}

bool RfSimulatorApp::loadRecentProject(const std::string &path) {
    if (loadProject(path))
        return true;
    // The failed load left the live circuit and its own path intact, so only
    // the dead recent entry goes. Re-persist through noteRecentProject() with
    // the entry erased from the in-memory list.
    for (std::size_t i = 0; i < m_recent_projects.size(); ++i) {
        if (m_recent_projects[i] == path) {
            m_recent_projects.erase(m_recent_projects.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }
    for (std::size_t i = 0; i < m_recent_projects.size(); ++i) {
        m_state.save("RecentFiles", ("File" + std::to_string(i)).c_str(),
                     m_recent_projects[i].c_str());
    }
    m_state.save("RecentFiles", ("File" + std::to_string(m_recent_projects.size())).c_str(), "");
    return false;
}

void RfSimulatorApp::testResetRecentProjects() {
    for (std::size_t i = 0; i < kMaxRecentProjects; ++i)
        m_state.save("RecentFiles", ("File" + std::to_string(i)).c_str(), "");
    m_recent_projects.clear();
}

std::string RfSimulatorApp::currentViewportPanKey() const {
    if (m_bound_project_path.empty())
        return {};
    const GraphCollection &collection = m_serializer->graphCollection();
    // An empty collection is the fresh app's implicit "Main" live graph — the
    // same name a v1 load gives it; rebuildGitOverlay() derives it the same way.
    const std::string graph_name =
        collection.graphs.empty()
            ? std::string(kDefaultGraphName)
            : collection.graphs[static_cast<std::size_t>(collection.active)].name;
    return viewportPanKey(m_bound_project_path, graph_name);
}

void RfSimulatorApp::saveViewportPan() {
    const std::string key = currentViewportPanKey();
    if (key.empty())
        return;
    // From the widget's cache only: on the window-close path src/main.cpp has
    // already destroyed the ImNodes context by the time the destructor runs.
    const ImVec2 pan = m_graph_widget->cachedPanning();
    // The default viewport is never stored: a project the user never panned
    // adds no entry (absent ≡ default), while a live pan back to (0,0) still
    // rewrites an existing entry so no stale non-default value survives.
    if (pan.x == 0.0f && pan.y == 0.0f && !m_state.loadPan(key.c_str()))
        return;
    m_state.savePan(key.c_str(), pan.x, pan.y);
}

void RfSimulatorApp::restoreViewportPan() {
    const std::string key = currentViewportPanKey();
    if (key.empty())
        return;
    const auto pan = m_state.loadPan(key.c_str());
    if (!pan)
        return;
    m_graph_widget->setPanning(ImVec2(pan->first, pan->second));
}

void RfSimulatorApp::showProjectOperationOutcome(ProjectOperation operation,
                                                 ProjectOperationOutcome outcome,
                                                 std::string_view diagnostic) {
    std::string message;
    switch (operation) {
    case ProjectOperation::Save:
        message = outcome == ProjectOperationOutcome::Success ? "Project saved." : "Save failed";
        break;
    case ProjectOperation::Open:
        switch (outcome) {
        case ProjectOperationOutcome::Success:
            message = "Project opened.";
            break;
        case ProjectOperationOutcome::ProjectReset:
            message = "Open failed; project reset";
            break;
        default:
            message = "Open failed; current project kept";
            break;
        }
        break;
    case ProjectOperation::Reload:
        switch (outcome) {
        case ProjectOperationOutcome::Success:
            message = "Project reloaded.";
            break;
        case ProjectOperationOutcome::ProjectReset:
            message = "Reload failed; project reset";
            break;
        case ProjectOperationOutcome::NoProject:
            message = "Reload failed; no project is open";
            break;
        case ProjectOperationOutcome::PersistFailed:
            message = "Project reloaded; save failed, changes remain unsaved";
            break;
        default:
            message = "Reload failed; current project kept";
            break;
        }
        break;
    }
    m_last_project_operation_diagnostic.assign(diagnostic);
    if (!diagnostic.empty()) {
        constexpr std::size_t kMaxNoticeDiagnosticBytes = 48;
        if (diagnostic.size() > kMaxNoticeDiagnosticBytes) {
            diagnostic.remove_prefix(diagnostic.size() - kMaxNoticeDiagnosticBytes);
            while (!diagnostic.empty() &&
                   (static_cast<unsigned char>(diagnostic.front()) & 0xC0) == 0x80)
                diagnostic.remove_prefix(1);
            message += ": ...";
        } else {
            message += ": ";
        }
        message.append(diagnostic);
    }
    m_project_operation_notice = std::move(message);
    m_project_operation_notice_shown_at = ImGui::GetTime();
}

std::string_view RfSimulatorApp::projectOperationNoticeAt(double now) const {
    constexpr double kNoticeLifetime = 4.0;
    if (m_project_operation_notice.empty() ||
        now - m_project_operation_notice_shown_at >= kNoticeLifetime)
        return {};
    return m_project_operation_notice;
}

void RfSimulatorApp::drawProjectOperationNotice() {
    const std::string_view notice = projectOperationNoticeAt(ImGui::GetTime());
    if (notice.empty())
        return;

    ImGuiViewport *const viewport = ImGui::GetMainViewport();
    const ImGuiStyle &style = ImGui::GetStyle();
    constexpr float kMarginPx = 10.0f;
    constexpr float kMaxWidthPx = 640.0f;
    const float available_width =
        viewport->WorkSize.x - 2.0f * kMarginPx - 2.0f * style.FramePadding.x;
    if (available_width <= 0.0f || viewport->WorkSize.y <= 0.0f)
        return;
    const float wrap_width = std::min(kMaxWidthPx, available_width);
    const ImVec2 text_size =
        ImGui::CalcTextSize(notice.data(), notice.data() + notice.size(), false, wrap_width);
    const ImVec2 box_size(text_size.x + 2.0f * style.FramePadding.x,
                          text_size.y + 2.0f * style.FramePadding.y);
    const float box_x = viewport->WorkPos.x + viewport->WorkSize.x - kMarginPx - box_size.x;
    const float box_y = viewport->WorkPos.y +
                        std::min(kMarginPx, std::max(0.0f, viewport->WorkSize.y - box_size.y));
    const ImVec2 box_min(box_x, box_y);
    const ImVec2 box_max(box_x + box_size.x, box_y + box_size.y);
    ImDrawList *const draw_list = ImGui::GetForegroundDrawList(viewport);
    draw_list->PushClipRect(viewport->WorkPos,
                            ImVec2(viewport->WorkPos.x + viewport->WorkSize.x,
                                   viewport->WorkPos.y + viewport->WorkSize.y),
                            true);
    draw_list->AddRectFilled(box_min, box_max, ImGui::GetColorU32(ImGuiCol_PopupBg),
                             style.PopupRounding);
    draw_list->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                       ImVec2(box_min.x + style.FramePadding.x, box_min.y + style.FramePadding.y),
                       ImGui::GetColorU32(ImGuiCol_Text), notice.data(),
                       notice.data() + notice.size(), wrap_width);
    draw_list->PopClipRect();
}

bool RfSimulatorApp::saveProject(const std::string &path) {
    // The panel's current selection is this save's flow reference: an empty
    // selection clears a previous entry, and the store re-derives the stored
    // form against |path|'s folder (relative inside, absolute with
    // non_portable outside), so Save As re-keys it.
    m_serializer->setFlowReference(m_test_flow_widget->selectedPath());
    // Only a successful write may clear dirty state or adopt the path: a
    // failed save must leave the project dirty on its previous path (issue #77).
    std::vector<std::string> copied_data_files;
    std::string save_diagnostic;
    bool saved = false;
    {
        ScopedLogCapture capture;
        saved = m_serializer->save(path, &copied_data_files);
        save_diagnostic = capture.lastDiagnostic();
    }
    if (!saved) {
        m_last_saved_data_files.clear();
        showProjectOperationOutcome(ProjectOperation::Save, ProjectOperationOutcome::Failed,
                                    save_diagnostic);
        return false;
    }
    m_last_saved_data_files = std::move(copied_data_files);
    const auto previous_directory = projectDirectory();
    // Save As re-keys the viewport: the previous path keeps its entry under the
    // old key, the adopted path takes the live pan (a same-path Ctrl+S writes
    // the same key once). The whole collection moves with the file, so every
    // graph's stored entry migrates — not just the active one's, because
    // switchGraph clears the save path and forces this Save As.
    if (m_bound_project_path != path) {
        for (const auto &record : m_serializer->graphCollection().graphs) {
            const auto pan =
                m_state.loadPan(viewportPanKey(m_bound_project_path, record.name).c_str());
            if (pan)
                m_state.savePan(viewportPanKey(path, record.name).c_str(), pan->first, pan->second);
        }
        saveViewportPan();
    }
    m_current_project_path = path;
    m_bound_project_path = path;
    if (projectDirectory() != previous_directory)
        refreshExtensions();
    saveViewportPan();
    m_git_history_widget->setProjectPath(path);
    m_editor_commands.markClean();
    noteRecentProject(path);
    showProjectOperationOutcome(ProjectOperation::Save, ProjectOperationOutcome::Success,
                                save_diagnostic);
    return true;
}

bool RfSimulatorApp::loadProject(const std::string &path) {
    // The outgoing project's viewport goes under its own key before the
    // collection is replaced.
    saveViewportPan();
    bool loaded = false;
    std::string load_diagnostic;
    {
        ScopedLogCapture capture;
        loaded = m_serializer->load(path);
        load_diagnostic = capture.lastDiagnostic();
    }
    // Every outcome re-syncs component-bound views: a successful or resetting
    // load replaced the components, and an intact failure leaves them as-is.
    syncComponentViews();
    if (!loaded) {
        const bool reset = m_serializer->lastLoadReset();
        if (reset)
            afterFailedLoadReset();
        showProjectOperationOutcome(ProjectOperation::Open,
                                    reset ? ProjectOperationOutcome::ProjectReset
                                          : ProjectOperationOutcome::ProjectKept,
                                    load_diagnostic);
        return false;
    }
    m_power_meter_widget->clearSource();
    m_current_project_path = path;
    m_bound_project_path = path;
    // The loaded collection's active graph now owns the key; a project or
    // graph with no stored entry keeps the live pan untouched.
    restoreViewportPan();
    noteRecentProject(path);
    refreshExtensions();
    m_git_history_widget->setProjectPath(path);
    m_editor_commands.markClean();
    m_editor_commands.clearHistory();
    // A load that replaced the circuit — this successful one, or a failed one
    // that reset it (handled above) — is a circuit reload for the panel, so its
    // latch and stale result are cleared; a failed load that left the live
    // circuit intact must not discard them. The retained flow selection is
    // validated against the new circuit by the panel itself.
    m_test_flow_widget->resetAfterCircuitReload();
    m_na_widget->clearFailure();

    // The container's flow selection replaces the panel's after the reload
    // cleared the latch: the stored flow (resolved against this project's
    // folder) loads as the selection — a missing or invalid file leaves the
    // selection in place and states the failure in the panel; a project that
    // saved no flows leaves the panel's selection alone.
    if (const auto &flow_ref = m_serializer->flowReference())
        m_test_flow_widget->loadFlow(flow_ref->path);

    m_agent_host->clearCheckpoints();
    m_agent_api->noteProjectReplaced(AgentReplacementCause::OpenedProject);
    showProjectOperationOutcome(ProjectOperation::Open, ProjectOperationOutcome::Success,
                                load_diagnostic);
    return true;
}

// The resetting-failure side effects, shared by loadProject() and
// reloadFromDisk(): the failed attempt's restoration already destroyed the
// live project (issue #113), so the previous file must never remain the
// next Ctrl+S save target, the history and checkpoints that described the
// destroyed circuit go with it, and extension discovery re-roots at the CWD.
// The caller has already run syncComponentViews().
void RfSimulatorApp::afterFailedLoadReset() {
    m_power_meter_widget->clearSource();
    m_current_project_path.clear();
    // The destroyed project's viewport keying goes with it; the outgoing pan
    // was already saved at the top of the load/reload attempt.
    m_bound_project_path.clear();
    m_git_history_widget->setProjectPath({});
    m_editor_commands.markModified();
    m_editor_commands.clearHistory();
    m_na_widget->clearFailure();
    // Extension discovery is rooted at the project directory, so it must be
    // re-derived once the path is gone: otherwise the destroyed project's
    // project-local tools and data packs stay active under the now-untitled
    // project. Clear-then-refresh is the same order as newProject(), so the
    // rescan re-roots at the CWD.
    refreshExtensions();
    // The failed attempt already destroyed the live circuit, so this is a
    // reload like any other: the panel's latch, its notice, and its stale
    // result all describe a circuit that no longer exists. A failure that
    // leaves the circuit intact must not touch them. The retained flow
    // selection is revalidated against the emptied circuit by the panel itself.
    m_test_flow_widget->resetAfterCircuitReload();

    m_agent_host->clearCheckpoints();
    m_agent_api->noteProjectReplaced(AgentReplacementCause::OpenedProject);
}

// File > Reload Parts from Disk (TRS-99 follow-up 8): re-read the open
// container's parts and adopt edits made outside the app. A refused read or
// a payload that fails validation leaves everything untouched — unlike a
// load, a reload never runs the resetting fail-closed contract — and a
// success mirrors loadProject()'s follow-ups for the same path, because the
// adopted document replaced the live circuit exactly as a load would. An
// adoption is then persisted through saveProject(): the manifest still
// declares the pre-edit digests, and a clean project whose manifest never
// catches up fails closed on its own next open.
bool RfSimulatorApp::reloadFromDisk() {
    if (m_current_project_path.empty()) {
        ScopedLogCapture capture;
        LOG_WARN("Reload Parts from Disk needs an open project file");
        showProjectOperationOutcome(ProjectOperation::Reload, ProjectOperationOutcome::NoProject,
                                    capture.lastDiagnostic());
        return false;
    }
    // The outgoing project's viewport goes under its own key before the
    // collection is replaced, exactly as loadProject() does.
    saveViewportPan();
    m_bound_project_path = m_current_project_path;
    bool reloaded = false;
    std::string reload_diagnostic;
    {
        ScopedLogCapture capture;
        reloaded = m_serializer->reload(m_current_project_path);
        reload_diagnostic = capture.lastDiagnostic();
    }
    syncComponentViews();
    if (!reloaded) {
        const bool reset = m_serializer->lastLoadReset();
        if (reset)
            afterFailedLoadReset();
        showProjectOperationOutcome(ProjectOperation::Reload,
                                    reset ? ProjectOperationOutcome::ProjectReset
                                          : ProjectOperationOutcome::ProjectKept,
                                    reload_diagnostic);
        return false;
    }
    m_power_meter_widget->clearSource();
    // The loaded collection's active graph now owns the key; a project or
    // graph with no stored entry keeps the live pan untouched.
    restoreViewportPan();
    noteRecentProject(m_current_project_path);
    refreshExtensions();
    m_git_history_widget->setProjectPath(m_current_project_path);
    // Undo history must not carry records across the replaced engines (same
    // rule as a load or a graph switch); clearHistory() recaptures the
    // baseline only, so the dirty state below is decided by the persist.
    m_editor_commands.clearHistory();
    m_na_widget->clearFailure();
    m_test_flow_widget->resetAfterCircuitReload();

    // The container's flow selection replaces the panel's after the reload
    // cleared the latch, exactly as loadProject() restores it. It runs
    // before the persist so a saveProject() here pushes this selection.
    if (const auto &flow_ref = m_serializer->flowReference())
        m_test_flow_widget->loadFlow(flow_ref->path);

    m_agent_host->clearCheckpoints();
    m_agent_api->noteProjectReplaced(AgentReplacementCause::OpenedProject);

    bool persisted = true;
    std::string persist_diagnostic;
    if (m_serializer->reloadAdoptedParts()) {
        // Persist the adoption: the manifest still declares the pre-edit
        // digests, so an unpersisted adoption would fail closed on the
        // project's own next open and clear this save path behind it.
        // saveProject() marks clean on success; on failure (issue #77) the
        // explicit markModified() keeps the project dirty so the user is
        // prompted and Ctrl+S retries the persist.
        persisted = saveProject(m_current_project_path);
        persist_diagnostic = m_last_project_operation_diagnostic;
        if (!persisted)
            m_editor_commands.markModified();
    } else {
        // Nothing adopted: the document matches the file byte for byte.
        m_editor_commands.markClean();
    }
    const std::string &operation_diagnostic =
        persisted && persist_diagnostic.empty() ? reload_diagnostic : persist_diagnostic;
    showProjectOperationOutcome(ProjectOperation::Reload,
                                persisted ? ProjectOperationOutcome::Success
                                          : ProjectOperationOutcome::PersistFailed,
                                operation_diagnostic);
    return true;
}

void RfSimulatorApp::revertAgentCheckpoint(std::uint64_t checkpoint_id) {
    const AgentCheckpoint *checkpoint = m_agent_host->findCheckpoint(checkpoint_id);
    if (!checkpoint) {
        LOG_WARN("Cannot revert missing or stale agent checkpoint %llu",
                 static_cast<unsigned long long>(checkpoint_id));
        return;
    }

    const nlohmann::json snapshot = checkpoint->snapshot;
    if (!m_serializer->fromJson(snapshot, {std::nullopt, false}, "agent checkpoint")) {
        LOG_ERROR("Could not restore agent checkpoint %llu",
                  static_cast<unsigned long long>(checkpoint_id));
        return;
    }

    syncComponentViews();
    m_power_meter_widget->clearSource();
    m_na_widget->clearFailure();
    m_test_flow_widget->resetAfterCircuitReload();
    // The restored snapshot replaces the budget and requirements. Refresh the library/evaluation
    // inputs so both views show the restored state instead of the pre-revert verdicts.
    refreshExtensions();
    markDirty();
    // The reverted state replaces the live project: the old edits can no longer be undone onto
    // it, so the history starts over from the restored checkpoint.
    m_editor_commands.clearHistory();
    m_agent_api->noteProjectReplaced(AgentReplacementCause::Reverted,
                                     m_agent_host->removeCheckpointsFrom(checkpoint_id));
}

void RfSimulatorApp::openTestFlowDialog() {
    m_file_dialog_service->requestOpenFile("Open Test Flow", {"JSON flow (*.json)", "*.json"},
                                           [this](const std::vector<std::string> &result) {
                                               if (!result.empty())
                                                   m_test_flow_widget->loadFlow(result[0]);
                                           });
}

void RfSimulatorApp::exportTestFlowDialog() {
    m_file_dialog_service->requestSaveFile("Export Test Flow Results",
                                           {"JSON results (*.json)", "*.json"}, ".",
                                           [this](const std::vector<std::string> &result) {
                                               if (!result.empty())
                                                   m_test_flow_widget->exportResult(result[0]);
                                           });
}

void RfSimulatorApp::saveTestFlowDialog() {
    const bool replacement_save = m_test_flow_widget->requestingReplacementSave();
    if (!m_file_dialog_service->requestSaveFile(
            "Save Test Flow", {"JSON flow (*.json)", "*.json"}, ".",
            [this, replacement_save](const std::vector<std::string> &result) {
                const bool saved = !result.empty() && m_test_flow_widget->saveFlow(result[0]);
                if (replacement_save)
                    m_test_flow_widget->finishReplacementSave(saved);
            }) &&
        replacement_save)
        m_test_flow_widget->finishReplacementSave(false);
}

void RfSimulatorApp::exportFrequencyPlanDialog() {
    m_file_dialog_service->requestSaveFile("Export Frequency Plan", {"CSV (*.csv)", "*.csv"}, ".",
                                           [this](const std::vector<std::string> &result) {
                                               if (!result.empty())
                                                   m_frequency_plan_widget->exportCsv(result[0]);
                                           });
}

void RfSimulatorApp::exportPfbCoefficientsDialog(const PfbFilterDesign &design,
                                                 PfbCoefficientFormat format) {
    const PfbFilterDesign design_snapshot = design;
    m_file_dialog_service->requestSaveFile(
        "Export PFB Coefficients", {"Text coefficients (*.txt)", "*.txt"}, "pfb-coefficients.txt",
        [design_snapshot, format](const std::vector<std::string> &result) {
            if (result.empty())
                return;
            std::string error;
            const std::string text = formatPfbCoefficients(design_snapshot.taps(), format, error);
            if (!error.empty()) {
                LOG_ERROR("PFB coefficient export failed: %s", error.c_str());
                return;
            }
            std::ofstream output(result[0], std::ios::binary);
            if (!output) {
                LOG_ERROR("PFB coefficient export failed: could not open %s", result[0].c_str());
                return;
            }
            output.write(text.data(), static_cast<std::streamsize>(text.size()));
            output.close();
            if (!output) {
                LOG_ERROR("PFB coefficient export failed while writing %s", result[0].c_str());
                return;
            }
            LOG_INFO("PFB coefficients exported to %s", result[0].c_str());
        });
}

bool RfSimulatorApp::exportFilterDesignerToLibrary(const filter_synthesis::Design &design,
                                                   const std::string &part_number,
                                                   const std::string &manufacturer,
                                                   const std::string &description,
                                                   std::string &error) {
    filter_library_export::FilterLibraryExportRequest request;
    request.design = design;
    request.part_number = part_number;
    request.manufacturer = manufacturer;
    request.description = description;
    request.library_root = projectLibraryRoot();
    const auto result = filter_library_export::exportFilterToLibrary(request);
    if (!result.ok) {
        error = result.error;
        return false;
    }
    refreshExtensions();
    return true;
}

// Label rules for the schematic exporter: the registry's prefix table with
// NodeGraphWidget's longest-matching-prefix policy (abbrev empty → full label).
schematic_export::LabelStyle RfSimulatorApp::schematicLabelStyle() const {
    struct Entry {
        std::string prefix;
        NodeKind kind;
        std::string abbrev;
    };
    auto table = std::make_shared<std::vector<Entry>>();
    for (const auto *desc : ComponentTypeRegistry::instance().all())
        table->push_back(Entry{desc->label_prefix, desc->kind, desc->abbrev});

    schematic_export::LabelStyle style;
    style.kind_for_label = [table](const std::string &label) {
        const Entry *best = nullptr;
        for (const auto &entry : *table) {
            if (label.rfind(entry.prefix, 0) != 0)
                continue;
            if (!best || entry.prefix.size() > best->prefix.size())
                best = &entry;
        }
        return best ? best->kind : NodeKind::Unknown;
    };
    style.abbreviated_label = [table](const std::string &label) {
        const Entry *best = nullptr;
        for (const auto &entry : *table) {
            if (label.rfind(entry.prefix, 0) != 0)
                continue;
            if (!best || entry.prefix.size() > best->prefix.size())
                best = &entry;
        }
        if (!best || best->abbrev.empty())
            return label;
        return best->abbrev + label.substr(best->prefix.size());
    };
    return style;
}

ReceiverMeasurementSnapshot RfSimulatorApp::measureReceiverRequirements() {
    const auto state = selectedReceiverRequirementsState(m_receiver_requirements);
    const ReceiverRequirementsConfig defaults;
    const auto &config = state.config && state.invalid_reason.empty() ? *state.config : defaults;
    const bool conversion =
        m_na_engine.measurementMode() == NetworkAnalyzerEngine::MeasurementMode::SingleConversion;
    const std::vector<double> empty;
    const auto &frequencies = conversion ? empty : m_na_engine.sweepFrequencies();
    const int a = m_na_engine.pointAPin();
    const int b = m_na_engine.pointBPin();
    m_receiver_performance_engine.update(config, a, b, frequencies, m_na_engine.stimulusPower());
    const auto &measurements = m_receiver_performance_engine.measurements();
    // The measured OOB checks extend the same A/B sweep with the engine's sample at each OOB
    // point not already on the analyzer grid. Every other series is padded with NaN there so
    // their in-band assessments stay aligned; OOB frequencies lie outside the requirement band.
    const double unavailable = std::numeric_limits<double>::quiet_NaN();
    std::vector<double> evaluation_frequencies = frequencies;
    std::vector<double> evaluation_gain = conversion ? empty : m_na_engine.gainDb();
    std::vector<double> evaluation_nf = conversion ? empty : m_na_engine.noiseFigureDb();
    std::vector<double> evaluation_power = measurements.output_power_dBm;
    std::vector<double> evaluation_iip3 = measurements.iip3_dBm;
    std::vector<double> evaluation_p1db = measurements.input_p1db_dBm;
    std::vector<double> evaluation_snr = measurements.snr_dB;
    if (!conversion && config.gain && !config.oob_suppression.empty()) {
        const auto oob_frequencies = receiverOOBSuppressionFrequencies(config);
        const auto &oob_gain = measurements.oob_gain_dB;
        for (std::size_t i = 0; i < oob_frequencies.size(); ++i) {
            const double frequency = oob_frequencies[i];
            const bool on_grid = std::any_of(frequencies.begin(), frequencies.end(), [&](double f) {
                return std::isfinite(f) && std::abs(f - frequency) <= 1.0;
            });
            if (on_grid)
                continue;
            evaluation_frequencies.push_back(frequency);
            evaluation_gain.push_back(i < oob_gain.size() ? oob_gain[i] : unavailable);
            evaluation_nf.push_back(unavailable);
            evaluation_power.push_back(unavailable);
            evaluation_iip3.push_back(unavailable);
            evaluation_p1db.push_back(unavailable);
            evaluation_snr.push_back(unavailable);
        }
    }
    auto result = evaluateReceiverRequirements(
        state, m_na_engine.startFrequency(), m_na_engine.stopFrequency(), evaluation_frequencies,
        evaluation_gain, evaluation_nf, evaluation_power, evaluation_iip3, true, evaluation_snr,
        evaluation_p1db);
    auto context =
        receiverMeasurementContext(m_circuit_runtime.graph(), m_na_host, a, b, frequencies, config,
                                   result, m_receiver_performance_engine.isInProgress());
    if (conversion)
        context.reason = "Measured requirements need a Same Plane analyzer sweep.";
    if (!conversion && context.supported_path && !m_receiver_requirements.modes.empty()) {
        context.path_identity =
            ReceiverPathIdentity{m_circuit_runtime.epoch(),
                                 m_editor_commands.revision(),
                                 m_library_revision,
                                 m_receiver_requirements.modes[m_receiver_requirements.selected].id,
                                 a,
                                 b};
    }
    return {std::move(result), std::move(context)};
}

bool RfSimulatorApp::exportDesignReport(const std::string &path, std::string &error) {
    // Export fingerprints disk inputs. Evaluate the budget from those files rather than
    // using the interactive cache, which is keyed by edits and library refreshes.
    const auto budget_evaluation =
        evaluateRfBudget(m_rf_budget, m_receiver_requirements, m_library);
    design_report::Inputs inputs;
    inputs.project_name = projectDisplayName(m_current_project_path);
    inputs.project_path = m_current_project_path;
    const GraphCollection &collection = graphCollection();
    if (collection.active >= 0 &&
        static_cast<std::size_t>(collection.active) < collection.graphs.size())
        inputs.active_graph = collection.graphs[collection.active].name;
    inputs.app_version = appVersion();
    inputs.generated_at = currentLocalTimestamp();
    inputs.font_family = m_ui_font.appliedFamily();
    inputs.requirements = &m_receiver_requirements;
    inputs.evaluation = &budget_evaluation;
    inputs.frequency_plan = &m_frequency_plan_widget->inputs();
    std::optional<ReceiverMeasurementSnapshot> measured;
    if (!m_receiver_requirements.modes.empty()) {
        const auto &mode = m_receiver_requirements.modes[m_receiver_requirements.selected];
        if (mode.config) {
            if (m_na_engine.measurementMode() == NetworkAnalyzerEngine::MeasurementMode::SamePlane)
                m_na_engine.update();
            measured = measureReceiverRequirements();
            inputs.measured = &*measured;
            if (measured->context.sweep_points != 0)
                inputs.measurement_stimulus_dBm = m_na_engine.stimulusPower();
            inputs.measurement_correspondence = m_receiver_requirements_widget->correspondenceText(
                &measured->context, findRfBudgetModeResult(budget_evaluation, mode.id), mode.id);
            if (m_na_engine.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::YFactor)
                inputs.measurement_y_factor_enr_dB = m_na_engine.sourceEnrDb();
        }
    }
    const std::optional<FlowResult> &flow = m_test_flow_widget->result();
    inputs.flow = flow ? &*flow : nullptr;

    // Schematic snapshot: copy the live graph's topology and take positions
    // from the widget's grid-position source (the same gridPositionForSave()
    // data the project file carries), then resolve labels from the registry.
    // syncNodesFromEngine() first, as the save path does, so nodes added
    // without a render frame are registered before their positions are read.
    m_graph_widget->syncNodesFromEngine();
    auto snapshot = std::make_shared<schematic_export::GraphSnapshot>();
    snapshot->graph = m_circuit_runtime.graph();
    inputs.placed_components.reserve(snapshot->graph.nodes().size());
    auto live_parameters = nlohmann::json::array();
    for (const auto &node : snapshot->graph.nodes()) {
        if (const auto *engine = m_circuit_runtime.components().find(node.node_id)) {
            inputs.placed_components.push_back(
                {node.label, node.part_number, componentProvenance(*engine)});
            auto loaded_files = nlohmann::json::object();
            const auto record = [&](const std::string &path, const std::string &digest) {
                if (!path.empty() && !digest.empty())
                    loaded_files[path] = digest;
            };
            if (const auto *data = engine->sparamDataPtr())
                record(engine->sparamFilepath(), data->fileSha256());
            if (const auto *amp = dynamic_cast<const AmplifierEngine *>(engine)) {
                if (const auto *data = amp->ampData())
                    record(amp->ampFilepath(), data->file_sha256);
                if (const auto *data = amp->ampfData())
                    record(amp->ampfFilepath(), data->file_sha256);
            }
            live_parameters.push_back(
                {{"params", engine->serialize()}, {"loaded_files", std::move(loaded_files)}});
        }
    }
    for (const auto &node : snapshot->graph.nodes())
        snapshot->positions[node.node_id] = [this, id = node.node_id] {
            const ImVec2 p = m_graph_widget->gridPositionForSave(id);
            return schematic_export::Point{p.x, p.y};
        }();
    snapshot->style = schematicLabelStyle();
    inputs.schematic = std::move(snapshot);
    const auto &loaded_flow = m_test_flow_widget->loadState();
    inputs.dependencies = design_report::collectDependencies(
        m_current_project_path, isDirty(), m_test_flow_widget->selectedPath(),
        m_test_flow_widget->draftActive(), loaded_flow.ok ? &loaded_flow.spec : nullptr,
        live_parameters, m_rf_budget, m_library, m_extension_manager.dataPacks(),
        inputs.app_version, APP_GIT_HASH, issueEnvironmentSummary());
    return design_report::writeReport(path, inputs, error);
}

void RfSimulatorApp::exportDesignReportDialog() {
    m_file_dialog_service->requestSaveFile(
        "Export Design Report", {"HTML report (*.html)", "*.html"}, "design-report.html",
        [this](const std::vector<std::string> &result) {
            if (result.empty())
                return;
            std::string error;
            if (!exportDesignReport(result[0], error)) {
                LOG_ERROR("Design report export failed: %s", error.c_str());
                return;
            }
            LOG_INFO("Design report written to %s with CSV and dependency manifest companions.",
                     result[0].c_str());
        });
}

void RfSimulatorApp::openFileDialog() {
    m_file_dialog_service->requestOpenFile(
        "Open Project", {"RF Simulator Project (*.rfsim)", "*.rfsim", "All Files", "*"},
        [this](const std::vector<std::string> &result) {
            if (!result.empty())
                loadProject(result[0]);
        });
}

void RfSimulatorApp::saveFileDialog() {
    m_file_dialog_service->requestSaveFile("Save Project As",
                                           {"RF Simulator Project (*.rfsim)", "*.rfsim"}, ".",
                                           [this](const std::vector<std::string> &result) {
                                               if (!result.empty())
                                                   saveProject(result[0]);
                                           });
}

// The Save branch of the Unsaved Changes popup runs once the save has gone
// through: dispatch the pending action that asked for the save. Only a
// non-dirty project counts as saved, so a cancelled or failed save keeps
// the pending action (the popup itself is already closed by then; the user
// retries the menu item and the popup reopens because the project is still
// dirty).
void RfSimulatorApp::finishPendingActionAfterSave() {
    if (isDirty())
        return;
    auto action = m_pending_action;
    m_pending_action = PendingAction::None;
    m_show_unsaved_dialog = false;
    switch (action) {
    case PendingAction::New:
        newProject();
        break;
    case PendingAction::Open:
        openFileDialog();
        break;
    case PendingAction::OpenRecent:
        loadRecentProject(m_pending_recent);
        break;
    case PendingAction::Close:
        closeProject();
        break;
    case PendingAction::Exit:
        exitApplication();
        break;
    case PendingAction::Tutorial:
        startTutorial();
        break;
    case PendingAction::ReloadParts:
        reloadFromDisk();
        break;
    default:
        break;
    }
}

void RfSimulatorApp::openNewComponentForm(const std::string &type) {
    const auto *descriptor = ComponentTypeRegistry::instance().find(type);
    if (!descriptor)
        return;
    m_component_form_is_edit = false;
    m_component_form_root_index = 0;
    m_component_form_destination_root.clear();
    ++m_component_form_generation;
    m_component_form_model = std::make_unique<ComponentFormModel>(*descriptor);
    m_component_form_widget = std::make_unique<ComponentFormWidget>(*m_component_form_model);
    m_component_form_error.clear();
    m_show_component_form = true;
}

void RfSimulatorApp::openEditComponentForm(const ComponentDefinition &def) {
    if (def.source != DefinitionSource::Project && def.source != DefinitionSource::Global)
        return;
    const auto *descriptor = ComponentTypeRegistry::instance().find(def.type);
    if (!descriptor)
        return;
    m_component_form_is_edit = true;
    m_component_form_destination_root.clear();
    ++m_component_form_generation;
    m_component_form_model = std::make_unique<ComponentFormModel>(*descriptor);
    m_component_form_model->loadFrom(def);
    m_component_form_widget = std::make_unique<ComponentFormWidget>(*m_component_form_model);
    m_component_form_error.clear();
    m_show_component_form = true;
}

// Test-only entry points for the authoring form (issue #120); see app.h. They
// open the real form and let a test choose a destination root or a staged
// S-param path that the UI would otherwise supply through a button / file
// picker, so the save path under test is the production one.
void RfSimulatorApp::testOpenNewComponentForm(const std::string &type,
                                              const std::string &destination_root) {
    openNewComponentForm(type);
    m_component_form_destination_root = destination_root;
}

void RfSimulatorApp::testOpenEditComponentForm(const ComponentDefinition &def) {
    openEditComponentForm(def);
}

bool RfSimulatorApp::saveComponentForm() {
    namespace fs = std::filesystem;
    auto &model = *m_component_form_model;
    auto def = model.buildDefinition();

    const auto destination = model.destinationPath(m_component_form_destination_root);
    if (destination.empty()) {
        m_component_form_error = "Choose a destination (Project or Global) before saving.";
        return false;
    }
    if (!m_component_form_is_edit) {
        def.source = fs::absolute(m_component_form_destination_root).lexically_normal() ==
                             projectLibraryRoot()
                         ? DefinitionSource::Project
                         : DefinitionSource::Global;
        def.source_path = destination.string();
        if (fs::exists(destination)) {
            m_component_form_error = "A component already exists at " + def.source_path;
            return false;
        }
    }
    if (auto issues = model.validate(m_library); !issues.empty()) {
        m_component_form_error = issues.front().message;
        return false;
    }
    if (auto attachment = model.checkSparamAttachment(); !attachment.error.empty()) {
        m_component_form_error = std::move(attachment.error);
        return false;
    }

    if (auto error = m_library.validateMeasuredDsaFiles(def); !error.empty()) {
        m_component_form_error = std::move(error);
        return false;
    }

    // Preflight the S-parameter destination before staging it beside the component JSON.
    const bool has_sparam_pick = !model.sparamSourcePath().empty();
    fs::path dest_sparam;
    bool destination_exists = false;
    if (has_sparam_pick) {
        // Issue #120: never join an unchecked data-file name onto dest_dir.
        // ComponentFormModel::buildDefinition() already derives the name from a
        // sanitized part number, so through the authoring form this gate cannot
        // currently fire — it is deliberate defence in depth for a definition
        // that reaches this point by any other route. The gate's rejection table
        // is unit-tested against dataFileCopyDestination(), and the save path
        // around it (both the new-entry and the edit coordinate) end to end in
        // tests/test_path_containment.cpp.
        const std::string data_name =
            def.data_files.empty() ? std::string() : def.data_files.front().path;
        fs::path dest_dir = fs::path(def.source_path).parent_path();
        const auto copy_destination = dataFileCopyDestination(dest_dir.string(), data_name);
        if (!copy_destination) {
            m_component_form_error = "Refusing unsafe S-parameter file name '" + data_name +
                                     "': expected a plain file name inside the library root.";
            return false;
        }
        dest_sparam = *copy_destination;
        std::error_code ec;
        const auto destination_status = fs::symlink_status(dest_sparam, ec);
        if (ec == std::errc::no_such_file_or_directory) {
            ec.clear();
        } else if (ec) {
            m_component_form_error = "Could not inspect S-parameter destination: " + ec.message();
            return false;
        }
        if (!ec && fs::is_symlink(destination_status)) {
            m_component_form_error = "Refusing to overwrite symbolic link '" + data_name + "'.";
            return false;
        }

        destination_exists = !ec && fs::exists(destination_status);
        if (destination_exists) {
            const auto path_references_destination = [&](const std::string &path,
                                                         const std::string &source_path) {
                if (source_path.empty())
                    return false;
                fs::path referenced_path(path);
                for (const auto &part : referenced_path)
                    if (part == "..")
                        return false;
                const fs::path definition_directory = fs::path(source_path).parent_path();
                if (definition_directory.empty())
                    return false;
                if (!referenced_path.is_absolute())
                    referenced_path = definition_directory / referenced_path;

                std::error_code containment_error;
                const fs::path canonical_root =
                    fs::weakly_canonical(definition_directory, containment_error);
                if (containment_error)
                    return false;
                containment_error.clear();
                const fs::path canonical_reference =
                    fs::weakly_canonical(referenced_path, containment_error);
                if (containment_error)
                    return false;
                auto root_part = canonical_root.begin();
                auto reference_part = canonical_reference.begin();
                for (; root_part != canonical_root.end(); ++root_part, ++reference_part)
                    if (reference_part == canonical_reference.end() ||
                        *root_part != *reference_part)
                        return false;

                std::error_code compare_error;
                return fs::equivalent(canonical_reference, dest_sparam, compare_error) &&
                       !compare_error;
            };
            bool belongs_to_edited_component = false;
            if (m_component_form_is_edit) {
                for (const auto &file : model.originalDataFiles()) {
                    if (file.type == "s_parameters" &&
                        path_references_destination(file.path, model.sourcePath())) {
                        belongs_to_edited_component = true;
                        break;
                    }
                }
                for (const char *key : kPathParameterKeys) {
                    const auto path = model.parameter(key);
                    if (path.is_string() &&
                        path_references_destination(path.get<std::string>(), model.sourcePath())) {
                        belongs_to_edited_component = true;
                        break;
                    }
                }
            }

            bool referenced_by_another_component = false;
            if (belongs_to_edited_component) {
                for (const auto *other : m_library.all()) {
                    if (!other || other->source_path == model.sourcePath())
                        continue;
                    for (const auto &file : other->data_files) {
                        if (file.type == "s_parameters" &&
                            path_references_destination(file.path, other->source_path)) {
                            referenced_by_another_component = true;
                            break;
                        }
                    }
                    if (referenced_by_another_component || !other->parameters.is_object())
                        continue;
                    for (const char *key : kPathParameterKeys) {
                        if (!other->parameters.contains(key))
                            continue;
                        const auto &path = other->parameters[key];
                        if (path.is_string() && path_references_destination(path.get<std::string>(),
                                                                            other->source_path)) {
                            referenced_by_another_component = true;
                            break;
                        }
                    }
                    if (referenced_by_another_component)
                        break;
                }
            }

            if (!belongs_to_edited_component || referenced_by_another_component) {
                m_component_form_error = "Refusing to overwrite existing S-parameter file '" +
                                         data_name +
                                         "'; it may be referenced by another component.";
                return false;
            }
        }
    }

    if (!m_component_form_is_edit) {
        std::error_code ec;
        fs::create_directories(destination.parent_path(), ec);
        if (ec) {
            m_component_form_error = "Could not create directory: " + ec.message();
            return false;
        }
    }

    nlohmann::json j;
    j["schema_version"] = def.schema_version;
    j["type"] = def.type;
    j["part_number"] = def.part_number;
    j["manufacturer"] = def.manufacturer;
    j["description"] = def.description;
    j["parameters"] = def.parameters;
    if (!def.test_conditions.empty())
        j["test_conditions"] = def.test_conditions;
    j["notes"] = def.notes;
    if (!def.data_files.empty()) {
        j["data_files"] = nlohmann::json::array();
        for (const auto &df : def.data_files)
            j["data_files"].push_back(dataFileRefToJson(df));
    }

    static unsigned long long save_sequence = 0;
    const std::string save_id =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
        std::to_string(++save_sequence);
    fs::path definition_temp = def.source_path;
    definition_temp += ".component-tmp-" + save_id;
    fs::path sparam_temp;
    fs::path sparam_backup;
    if (has_sparam_pick) {
        sparam_temp = dest_sparam;
        sparam_temp += ".sparam-tmp-" + save_id;
        sparam_backup = dest_sparam;
        sparam_backup += ".sparam-bak-" + save_id;
    }

    const auto temp_path_available = [](const fs::path &path) {
        std::error_code check_ec;
        const auto status = fs::symlink_status(path, check_ec);
        if (check_ec == std::errc::no_such_file_or_directory)
            return true;
        return !check_ec && !fs::exists(status) && !fs::is_symlink(status);
    };
    if (!temp_path_available(definition_temp) ||
        (has_sparam_pick &&
         (!temp_path_available(sparam_temp) || !temp_path_available(sparam_backup)))) {
        m_component_form_error = "Could not reserve temporary component-save paths.";
        return false;
    }

    const auto remove_temp = [](const fs::path &path) {
        if (path.empty())
            return;
        std::error_code ignored;
        fs::remove(path, ignored);
    };
    std::ofstream out(definition_temp, std::ios::binary | std::ios::trunc);
    if (!out) {
        m_component_form_error = "Could not open temporary component file for writing.";
        return false;
    }
    out << j.dump(2);
    out.flush();
    if (!out) {
        out.close();
        remove_temp(definition_temp);
        m_component_form_error = "Could not write temporary component file.";
        return false;
    }
    out.close();
    if (!out) {
        remove_temp(definition_temp);
        m_component_form_error = "Could not close temporary component file.";
        return false;
    }

    std::error_code ec;
    if (has_sparam_pick) {
        fs::copy_file(model.sparamSourcePath(), sparam_temp, fs::copy_options::none, ec);
        if (ec) {
            remove_temp(definition_temp);
            remove_temp(sparam_temp);
            m_component_form_error = "Failed to stage S-parameter file: " + ec.message();
            return false;
        }

        ec.clear();
        const auto current_status = fs::symlink_status(dest_sparam, ec);
        if (ec == std::errc::no_such_file_or_directory) {
            ec.clear();
        } else if (ec) {
            remove_temp(definition_temp);
            remove_temp(sparam_temp);
            m_component_form_error = "Could not recheck S-parameter destination: " + ec.message();
            return false;
        }
        if (!ec && fs::is_symlink(current_status)) {
            remove_temp(definition_temp);
            remove_temp(sparam_temp);
            m_component_form_error =
                "Refusing to overwrite symbolic link '" + dest_sparam.filename().string() + "'.";
            return false;
        }
        const bool destination_still_exists = !ec && fs::exists(current_status);
        if (destination_still_exists != destination_exists) {
            remove_temp(definition_temp);
            remove_temp(sparam_temp);
            m_component_form_error = "S-parameter destination changed while saving.";
            return false;
        }

        if (destination_exists) {
            ec.clear();
            fs::rename(dest_sparam, sparam_backup, ec);
            if (ec) {
                remove_temp(definition_temp);
                remove_temp(sparam_temp);
                m_component_form_error =
                    "Could not preserve existing S-parameter file: " + ec.message();
                return false;
            }
        }
        ec.clear();
        fs::rename(sparam_temp, dest_sparam, ec);
        if (ec) {
            std::error_code rollback_ec;
            if (destination_exists)
                fs::rename(sparam_backup, dest_sparam, rollback_ec);
            remove_temp(definition_temp);
            remove_temp(sparam_temp);
            m_component_form_error = "Could not install S-parameter file: " + ec.message();
            if (rollback_ec)
                m_component_form_error +=
                    "; restoring the original also failed: " + rollback_ec.message();
            return false;
        }
    }

    ec.clear();
    fs::rename(definition_temp, def.source_path, ec);
    if (ec) {
        std::error_code rollback_ec;
        if (has_sparam_pick) {
            if (destination_exists)
                fs::rename(sparam_backup, dest_sparam, rollback_ec);
            else
                fs::remove(dest_sparam, rollback_ec);
        }
        remove_temp(definition_temp);
        m_component_form_error = "Could not replace component file: " + ec.message();
        if (rollback_ec)
            m_component_form_error +=
                "; restoring the previous S-parameter asset also failed: " + rollback_ec.message();
        return false;
    }

    if (has_sparam_pick && destination_exists) {
        ec.clear();
        fs::remove(sparam_backup, ec);
        if (ec)
            LOG_WARN("Could not remove S-parameter backup %s: %s", sparam_backup.string().c_str(),
                     ec.message().c_str());
    }

    def.issues = m_library.validate(def.type, def.parameters);
    m_library.upsert(def);
    ++m_library_revision;
    m_library_browser->revealSaved(def, "Saved " + def.part_number +
                                            "\nDefinition: " + libraryDefinitionLocation(def));
    return true;
}

void RfSimulatorApp::drawComponentFormModal() {
    if (!m_show_component_form)
        return;
    ImGui::OpenPopup("Component Form");
    ImGui::SetNextWindowSize(ImVec2(480, 520), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Component Form", &m_show_component_form)) {
        ImGui::TextUnformatted(m_component_form_is_edit ? "Edit Component" : "New Component");
        ImGui::Separator();
        if (!m_component_form_is_edit) {
            std::vector<const ComponentTypeDescriptor *> authorable;
            for (auto *d : ComponentTypeRegistry::instance().all())
                if (d->authorable)
                    authorable.push_back(d);
            static int type_idx = 0;
            for (size_t i = 0; i < authorable.size(); ++i)
                if (m_component_form_model->descriptor().type == authorable[i]->type)
                    type_idx = static_cast<int>(i);
            std::vector<const char *> type_names;
            for (auto *d : authorable)
                type_names.push_back(d->type.c_str());
            if (ImGui::Combo("Type", &type_idx, type_names.data(),
                             static_cast<int>(type_names.size()))) {
                auto next = std::make_unique<ComponentFormModel>(*authorable[type_idx]);
                next->carryDraftFrom(*m_component_form_model);
                m_component_form_model = std::move(next);
                m_component_form_widget =
                    std::make_unique<ComponentFormWidget>(*m_component_form_model);
                ++m_component_form_generation;
                m_component_form_error.clear();
            }

            static const char *roots[] = {"Project (rf-sim-libraries)",
                                          "Global (~/.rf-sim/libraries)"};
            ImGui::Combo("Save To", &m_component_form_root_index, roots, 2);
            m_component_form_destination_root =
                (m_component_form_root_index == 0 ? projectLibraryRoot() : globalLibraryRoot())
                    .string();
            ImGui::Separator();
        }

        const bool save_clicked = m_component_form_widget->draw(
            m_library, m_component_form_destination_root,
            [this](std::string title, std::vector<std::string> filters) {
                if (!m_file_dialog_service)
                    return false;
                return m_file_dialog_service->requestOpenFile(
                    std::move(title), std::move(filters),
                    [this, generation = m_component_form_generation](
                        const std::vector<std::string> &result) {
                        if (result.empty() || !m_show_component_form ||
                            generation != m_component_form_generation)
                            return;
                        m_component_form_model->setSparamSourcePath(result.front());
                        m_component_form_widget->invalidateAttachmentCheck();
                        m_component_form_error.clear();
                    });
            },
            m_file_dialog_service && m_file_dialog_service->busy());
        if (!m_component_form_error.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s",
                               m_component_form_error.c_str());

        if (save_clicked) {
            if (saveComponentForm()) {
                m_show_component_form = false;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            m_show_component_form = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void RfSimulatorApp::update_dsp() {
    // Deliver finished async file dialogs before the agent pump, so a dialog
    // that just closed releases the parked queue on this frame.
    if (m_file_dialog_service)
        m_file_dialog_service->pump();

    if (m_agent_server)
        m_agent_server->pump();
    m_test_flow_widget->advanceRun();

    m_circuit_runtime.update(0.0);

    const auto &graph = m_circuit_runtime.graph();
    const auto &view_manager = m_circuit_runtime.viewManager();
    // Update spectrum view based on probed pins. Each probe resolves to a
    // (node, output-index) pair so OUT2 of a splitter/PFB probes the right
    // Spectrum instead of always outputs[0].
    const auto probed_sources = graph.probedSignalNodes();
    const auto &probe_pins = graph.probePins();
    std::vector<SpectrumAnalyzerWidget::Probe> probes;
    probes.reserve(probed_sources.size());
    for (size_t i = 0; i < probed_sources.size(); ++i) {
        const auto &ps = probed_sources[i];
        const int pin_id = probe_pins[i];
        auto &probe = probes.emplace_back(pin_id, ps.node, ps.output_index, std::string{},
                                          graph.probeColorSlotForPin(pin_id), std::string{});
        auto &label = probe.label;
        if (ps.node) {
            const AntennaEngine *antenna = nullptr;
            for (const auto &node : graph.nodes()) {
                if (node.signal_node == ps.node) {
                    label = node.label + " OUT";
                    if (ps.output_index > 0)
                        label += std::to_string(ps.output_index + 1);
                    if (const auto *engine = dynamic_cast<const AntennaEngine *>(
                            m_circuit_runtime.components().find(node.node_id)))
                        antenna = engine;
                    if (ps.output_index == 1 &&
                        dynamic_cast<const PFBChannelizerEngine *>(
                            m_circuit_runtime.components().find(node.node_id)))
                        label += " (channelized reconstruction)";
                    break;
                }
            }
            if (antenna) {
                const bool rx = antenna->role() == AntennaEngine::Role::Rx;
                const std::string_view output_label =
                    rx ? AntennaEngine::kReceivedOutputPinLabel : AntennaEngine::kOutputPinLabel;
                label += " - " + std::string(output_label);
                const double p_in = antenna->portPower_dBm();
                if (!std::isnan(p_in)) {
                    std::ostringstream readout;
                    if (rx) {
                        const double frequency_Hz = antenna->strongestToneFrequency_Hz();
                        const double path_loss = antenna->pathLoss_dB(frequency_Hz);
                        const double received = antenna->outputTonePower_dBm(frequency_Hz);
                        readout << output_label << ": EIRP input " << p_in << " dBm, G_eff "
                                << antenna->effectiveGain_dB() << " dB, L_path ";
                        if (std::isfinite(path_loss))
                            readout << path_loss << " dB";
                        else
                            readout << "unavailable";
                        if (std::isfinite(frequency_Hz))
                            readout << " at " << frequency_Hz << " Hz";
                        readout << ", P_received at input peak " << received << " dBm, T_ant "
                                << antenna->noiseTemperatureK() << " K, G/T ";
                        const double g_over_t = antenna->gOverT_dB_per_K();
                        if (std::isfinite(g_over_t))
                            readout << g_over_t << " dB/K";
                        else
                            readout << "unavailable";
                    } else {
                        const double s_wm2 = antenna->boresightDensityAtReference();
                        readout << output_label << ": P_in " << p_in << " dBm, EIRP "
                                << antenna->eirp_dBm() << " dBm";
                        if (std::isfinite(s_wm2))
                            readout << ", S_boresight(" << antenna->referenceDistance_m() << " m) "
                                    << s_wm2 << " W/m²";
                    }
                    probe.antenna_readout = readout.str();
                }
            }
        }
    }
    m_spectrum_widget->setProbes(std::move(probes));

    for (auto *node : view_manager.nodes()) {
        if (node) {
            node->view_enabled = std::find_if(probed_sources.begin(), probed_sources.end(),
                                              [node](const SignalSource &ps) {
                                                  return ps.node == node;
                                              }) != probed_sources.end();
        }
    }

    // Sync PFB pointers to spectrum analyzer and inspector panel
    const auto pfb_ptrs = m_circuit_runtime.components().byType<PFBChannelizerEngine>();
    m_spectrum_widget->setPFBs(pfb_ptrs);
    m_inspector_panel->setPFBs(pfb_ptrs);
    m_inspector_panel->setPFBWindowVisibility(&m_pfb_views.gridVisibility());
}

namespace {
// One source of truth for every global keyboard shortcut. The menu items in
// draw_ui() print `display`, and the keyboard block at the end of draw_ui()
// binds through shortcutPressed() — the two can no longer drift apart (TRS-11
// item 8). New global shortcuts get a row here; window-scoped keys handled
// inside a widget (the canvas Delete) stay with their widget.
struct Shortcut {
    const char *display; // shown on the menu item
    ImGuiKey key;
    bool ctrl;
    bool shift;
};

constexpr Shortcut kShortcutNew{"Ctrl+N", ImGuiKey_N, true, false};
constexpr Shortcut kShortcutOpen{"Ctrl+O", ImGuiKey_O, true, false};
constexpr Shortcut kShortcutSave{"Ctrl+S", ImGuiKey_S, true, false};
constexpr Shortcut kShortcutSaveAs{"Ctrl+Shift+S", ImGuiKey_S, true, true};
constexpr Shortcut kShortcutCloseProject{"Ctrl+W", ImGuiKey_W, true, false};
constexpr Shortcut kShortcutUndo{"Ctrl+Z", ImGuiKey_Z, true, false};
constexpr Shortcut kShortcutRedo{"Ctrl+Shift+Z", ImGuiKey_Z, true, true};
constexpr Shortcut kShortcutRedoAlt{"Ctrl+Y", ImGuiKey_Y, true, false};
constexpr Shortcut kShortcutHelp{"F1", ImGuiKey_F1, false, false};
constexpr Shortcut kShortcutRequirements{"Ctrl+Shift+R", ImGuiKey_R, true, true};
constexpr Shortcut kShortcutDuplicate{"Ctrl+D", ImGuiKey_D, true, false};
constexpr Shortcut kShortcutCopy{"Ctrl+C", ImGuiKey_C, true, false};
constexpr Shortcut kShortcutPaste{"Ctrl+V", ImGuiKey_V, true, false};
constexpr Shortcut kShortcutRotate{"R", ImGuiKey_R, false, false};
constexpr Shortcut kShortcutSelectAll{"Ctrl+A", ImGuiKey_A, true, false};

// True when `shortcut` fires this frame, given the caller's extra gate (a
// widget-focus condition, or IsAnyItemActive() to keep the binding off a
// control that owns the keyboard). Modifiers compare against io exactly, so a
// Shift variant of the same key stays a distinct binding.
bool shortcutPressed(const Shortcut &shortcut, bool gate) {
    const ImGuiIO &io = ImGui::GetIO();
    return gate && io.KeyCtrl == shortcut.ctrl && io.KeyShift == shortcut.shift &&
           ImGui::IsKeyPressed(shortcut.key);
}
} // namespace

namespace {
// The utility family: panels that assist the design rather than edit or
// measure the live circuit. They open docked into the utility group by
// default and can still be docked, floated, or moved between groups freely.
constexpr const char *kUtilityViewTitles[] = {
    "Receiver Requirements",
    "RF Budget",
    "Agent",
    "Filter Calculator",
    "Test Flow",
    "How to Use",
    "Extensions",
    "S-Parameter Viewer",
    "Frequency Planner",
    "Filter Designer",
};
constexpr char kUtilitySpaceTitle[] = "Utility Space";
constexpr char kUtilityDockSpaceId[] = "UtilityDockSpace";
constexpr ImVec2 kUtilitySpaceDefaultSize(760.0f, 800.0f);
} // namespace

void RfSimulatorApp::drawUtilitySpace() {
    // Docking is always enabled in the app (core.cpp and test_engine). Bare
    // ImGui contexts in headless fixtures leave it off; DockSpace() no-ops
    // there, so skip the host window and the seeding entirely.
    if ((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) == 0)
        return;
    if (!m_show_utility_space)
        return;
    // First placement: beside the main window, clamped onto the primary
    // monitor so the window is never fully off screen. ImGuiCond_FirstUseEver
    // applies only while no saved window state exists, so a restored session
    // keeps the user's position and size.
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    ImVec2 pos(viewport->Pos.x + viewport->Size.x + 8.0f, viewport->Pos.y + 60.0f);
    const ImGuiPlatformIO &platform_io = ImGui::GetPlatformIO();
    if (platform_io.Monitors.Size > 0) {
        const ImGuiPlatformMonitor &monitor = platform_io.Monitors[0];
        const float max_x = monitor.WorkPos.x + monitor.WorkSize.x - kUtilitySpaceDefaultSize.x;
        const float max_y = monitor.WorkPos.y + monitor.WorkSize.y - kUtilitySpaceDefaultSize.y;
        pos.x = std::min(pos.x, max_x);
        pos.y = std::clamp(pos.y, monitor.WorkPos.y, std::max(monitor.WorkPos.y, max_y));
    }
    // NoAutoMerge keeps the host in its own platform viewport even when it
    // overlaps the main viewport. NoDocking keeps it out of the main
    // dockspace, so it is always a separate OS window rather than a pane.
    const bool viewports_on = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0;
    ImGuiWindowClass window_class;
    window_class.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
    // Clear NoDecoration so a platform viewport gets the native title bar,
    // resize borders, minimize/maximize boxes and Windows snap. It only
    // affects a viewport that exists, so the fallback path is unchanged.
    window_class.ViewportFlagsOverrideClear = ImGuiViewportFlags_NoDecoration;
    window_class.ParentViewportId = 0; // top-level: do not parent it to the main window
    ImGui::SetNextWindowClass(&window_class);
    ImGui::SetNextWindowPos(pos, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(kUtilitySpaceDefaultSize, ImGuiCond_FirstUseEver);
    // With a native OS title bar present, drop the ImGui one so the host does
    // not show two. Without viewports (for example Wayland) the ImGui title
    // bar is the only title, move handle and close button, so keep it.
    // NoCollapse keeps docked views from vanishing behind a collapsed title
    // bar; the native close button clears m_show_utility_space through the
    // platform close request, mirrored by View > Utility Space.
    ImGuiWindowFlags host_flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;
    if (viewports_on)
        host_flags |= ImGuiWindowFlags_NoTitleBar;
    if (ImGui::Begin(kUtilitySpaceTitle, &m_show_utility_space, host_flags)) {
        const ImGuiID utility_root = ImGui::GetID(kUtilityDockSpaceId);
        ImGui::DockSpace(utility_root);
        // Once per process: dock every never-placed utility view into the
        // group. DockBuilderDockWindow creates the window settings entry in
        // the same call, so the assignment survives to later frames and
        // sessions, and a view the user has already placed (anywhere, or
        // floating) keeps its own settings.
        if (!m_utility_layout_seeded) {
            m_utility_layout_seeded = true;
            for (const char *title : kUtilityViewTitles)
                if (ImGui::FindWindowSettingsByID(ImHashStr(title)) == nullptr)
                    ImGui::DockBuilderDockWindow(title, utility_root);
        }
    }
    ImGui::End();
}

// Rebuilds the main dockspace as the first-run factory layout (core.cpp's
// once-per-process seed), so the main window's dock memberships reset without
// touching the Utility Space window or the rest of the saved settings.
void RfSimulatorApp::resetDockLayout() {
    const ImGuiID dockspace_id = ImGui::GetID("MainDockSpace");
    ImGui::DockBuilderRemoveNode(dockspace_id);
    ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);

    ImGuiID dock_root = dockspace_id;
    ImGuiID dock_bottom =
        ImGui::DockBuilderSplitNode(dock_root, ImGuiDir_Down, 0.20f, nullptr, &dock_root);
    ImGuiID dock_right =
        ImGui::DockBuilderSplitNode(dock_root, ImGuiDir_Right, 0.30f, nullptr, &dock_root);
    ImGuiID dock_properties =
        ImGui::DockBuilderSplitNode(dock_root, ImGuiDir_Down, 0.35f, nullptr, &dock_root);

    ImGui::DockBuilderDockWindow("Node Editor", dock_root);
    ImGui::DockBuilderDockWindow("Properties", dock_properties);
    ImGui::DockBuilderDockWindow("Spectrum Analyzer", dock_right);
    ImGui::DockBuilderDockWindow("Log", dock_bottom);

    ImGui::DockBuilderFinish(dockspace_id);
}

// The one Help-window toggle shared by Help > How to Use and the F1 key
// binding (TRS-11 section 6). When the Utility Space group is closed, the
// click or keypress opens the group with the Help window on: the window is
// invisible inside a hidden group, so a bare toggle there would read as a
// no-op. With the group open it flips the Help window, and turning it off
// leaves the group alone (the reopen guarantee in docs/utility-views.md).
void RfSimulatorApp::toggleHelpWindow() {
    if (!m_show_utility_space) {
        m_show_utility_space = true;
        m_show_help = true;
    } else {
        m_show_help = !m_show_help;
    }
}

void RfSimulatorApp::draw_ui() {
    ImGuiIO &io = ImGui::GetIO();
    (void)io;

    // Reaps a check without waiting on the worker, then keeps the title bar notice in step with it.
    m_update_checker.poll();
    const auto &update_result = m_update_checker.result();
    if (update_result.outcome == simulator::update_check::Outcome::UpdateAvailable) {
        // The notice offers only a link that the click would open.
        if (simulator::update_check::isReleasePageUrl(update_result.release_url))
            m_update_notice = simulator::update_check::ReleaseInfo{update_result.latest_tag,
                                                                   update_result.release_url};
        else
            m_update_notice.reset();
    } else if (update_result.outcome == simulator::update_check::Outcome::UpToDate) {
        m_update_notice.reset();
    }

    // Reset the unsaved dialog flag at the start of each frame.
    // The menu handlers below set it to true only when the project is dirty.
    m_show_unsaved_dialog = false;

    // File menu bar
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("New", kShortcutNew.display)) {
                if (isDirty()) {
                    m_pending_action = PendingAction::New;
                    m_show_unsaved_dialog = true;
                } else
                    newProject();
            }
            if (ImGui::MenuItem("Open...", kShortcutOpen.display)) {
                if (isDirty()) {
                    m_pending_action = PendingAction::Open;
                    m_show_unsaved_dialog = true;
                } else
                    openFileDialog();
            }
            // Open Recent: every path loads through the same dirty guard as
            // Open. The submenu renders empty (not omitted) while the list is
            // empty, so its position never shifts.
            if (ImGui::BeginMenu("Open Recent")) {
                std::size_t recent_index = 0;
                for (const std::string &path : m_recent_projects) {
                    // The visible label is the path; the ImGui ID carries the
                    // index, so entries whose display names repeat (the same
                    // file saved under two paths) keep separate item state.
                    const std::string item_id =
                        path + "###recent_" + std::to_string(recent_index++);
                    if (ImGui::MenuItem(item_id.c_str())) {
                        // noteRecentProject() erases and re-inserts entries in
                        // m_recent_projects, invalidating this loop's `path`
                        // reference before loadProject() finishes reading it;
                        // the copy survives the mutation (an Open Recent load
                        // crashed here when the reallocated buffer reached the
                        // fs::path conversion inside loadProject()).
                        const std::string chosen_path = path;
                        if (isDirty()) {
                            m_pending_recent = chosen_path;
                            m_pending_action = PendingAction::OpenRecent;
                            m_show_unsaved_dialog = true;
                        } else
                            loadRecentProject(chosen_path);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Save", kShortcutSave.display)) {
                if (!m_current_project_path.empty())
                    saveProject(m_current_project_path);
                else
                    saveFileDialog();
            }
            if (ImGui::MenuItem("Save As...", kShortcutSaveAs.display))
                saveFileDialog();
            // Reload Parts from Disk (TRS-99 follow-up 8): adopt edits made
            // to the open project's part files outside the app. The same
            // unsaved-changes guard as New/Open: Discard adopts the file
            // over the open edits, Save writes them first (the overwrite
            // default), Cancel keeps working.
            if (ImGui::MenuItem("Reload Parts from Disk", nullptr, false,
                                !m_current_project_path.empty())) {
                if (isDirty()) {
                    m_pending_action = PendingAction::ReloadParts;
                    m_show_unsaved_dialog = true;
                } else
                    reloadFromDisk();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Export Design Report..."))
                exportDesignReportDialog();
            ImGui::Separator();
            if (ImGui::MenuItem("Close Project", kShortcutCloseProject.display)) {
                if (isDirty()) {
                    m_pending_action = PendingAction::Close;
                    m_show_unsaved_dialog = true;
                } else
                    closeProject();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Exit")) {
                if (isDirty()) {
                    m_pending_action = PendingAction::Exit;
                    m_show_unsaved_dialog = true;
                } else
                    exitApplication();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            const bool can_undo = m_editor_commands.canUndo();
            const bool can_redo = m_editor_commands.canRedo();
            // A stable "###" id keeps each item's identity while its visible label names the
            // record it would act on. With nothing to act on the visible text is Undo / Redo.
            const std::string undo_label =
                can_undo ? "Undo " + m_editor_commands.undoLabel() : std::string("Undo");
            if (ImGui::MenuItem((undo_label + "###edit_undo").c_str(), kShortcutUndo.display, false,
                                can_undo))
                undoEdit();
            const std::string redo_label =
                can_redo ? "Redo " + m_editor_commands.redoLabel() : std::string("Redo");
            if (ImGui::MenuItem((redo_label + "###edit_redo").c_str(), kShortcutRedo.display, false,
                                can_redo))
                redoEdit();
            ImGui::Separator();
            // Canvas edit commands through the widget's shared dispatch (TRS-20), so the menu
            // and the canvas context menu keep the same availability and effects. Duplicate and
            // Delete without a context node act on the live selection, exactly as the canvas's
            // own Ctrl+D / Delete gestures do.
            const auto edit_item = [this](const char *label, const char *shortcut,
                                          NodeGraphWidget::CanvasEditCommand command) {
                if (ImGui::MenuItem(label, shortcut, false,
                                    m_graph_widget->canvasEditCommandAvailable(command)))
                    m_graph_widget->runCanvasEditCommand(command);
            };
            edit_item("Copy", kShortcutCopy.display, NodeGraphWidget::CanvasEditCommand::Copy);
            edit_item("Paste", kShortcutPaste.display, NodeGraphWidget::CanvasEditCommand::Paste);
            edit_item("Duplicate", kShortcutDuplicate.display,
                      NodeGraphWidget::CanvasEditCommand::Duplicate);
            edit_item("Rotate 90°", kShortcutRotate.display,
                      NodeGraphWidget::CanvasEditCommand::Rotate90);
            edit_item("Delete", "Del", NodeGraphWidget::CanvasEditCommand::Remove);
            ImGui::Separator();
            edit_item("Select All", kShortcutSelectAll.display,
                      NodeGraphWidget::CanvasEditCommand::SelectAll);
            ImGui::Separator();
            m_graph_widget->drawAlignSubmenu(false);
            m_graph_widget->drawDistributeSubmenu(false);
            edit_item("Auto Layout", nullptr, NodeGraphWidget::CanvasEditCommand::AutoLayout);
            edit_item("Snap Selection to Grid", nullptr,
                      NodeGraphWidget::CanvasEditCommand::SnapSelectionToGrid);
            ImGui::Separator();
            // Drag snapping mode. Not a panel: moved out of View so Edit owns all node
            // editing state (TRS-21). Availability matches the context-free commands.
            if (ImGui::MenuItem("Snap to Grid", nullptr, m_graph_widget->gridSnapping()))
                m_graph_widget->setGridSnapping(!m_graph_widget->gridSnapping());
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            // Core editing surfaces and instruments first, then the utility
            // family, which opens in the utility docking group.
            ImGui::MenuItem("Log", nullptr, &m_show_log);
            ImGui::MenuItem("Spectrum Analyzer", nullptr, &m_show_spectrum);
            ImGui::MenuItem("Network Analyzer", nullptr, &m_show_na);
            ImGui::MenuItem("Power Meter", nullptr, &m_show_power_meter);
            ImGui::MenuItem("Properties", nullptr, &m_show_properties);
            ImGui::MenuItem("Node Editor", nullptr, &m_show_node_editor);
            ImGui::MenuItem("Component Library", nullptr, &m_show_library);
            ImGui::Separator();
            ImGui::MenuItem("Utility Space", nullptr, &m_show_utility_space);
            ImGui::Separator();
            // A utility view requested while the group is closed opens the
            // group instead of toggling the hidden view off.
            const auto utility_view_item = [this](const char *label, bool &visible,
                                                  const char *shortcut = nullptr) {
                if (!ImGui::MenuItem(label, shortcut, &visible))
                    return;
                if (!m_show_utility_space) {
                    m_show_utility_space = true;
                    visible = true;
                }
            };
            utility_view_item("Receiver Requirements", m_show_receiver_requirements,
                              kShortcutRequirements.display);
            utility_view_item("RF Budget", m_show_rf_budget);
            utility_view_item("Frequency Planner", m_show_frequency_planner);
            utility_view_item("Filter Designer", m_show_filter_designer);
            utility_view_item("Filter Calculator", m_show_calculator);
            utility_view_item("Test Flow", m_show_test_flow);
            utility_view_item("S-Parameter Viewer", m_show_sparam_viewer);
            utility_view_item("Git History", m_show_git_history);
            utility_view_item("Agent", m_show_agent);
            ImGui::Separator();
            // The saved-layout group: Load lists the saved presets, Save As and Manage act
            // on them. A Load submenu with no presets is omitted rather than drawn empty.
            if (ImGui::BeginMenu("Layout")) {
                const auto layout_names = m_layout_manager.listNamedLayouts();
                if (!layout_names.empty() && ImGui::BeginMenu("Load")) {
                    for (const auto &name : layout_names) {
                        if (ImGui::MenuItem(name.c_str()))
                            m_layout_manager.loadNamedLayout(name);
                    }
                    ImGui::EndMenu();
                }
                if (ImGui::MenuItem("Reset Layout"))
                    resetDockLayout();
                if (ImGui::MenuItem("Save As...")) {
                    m_layout_name_buf[0] = '\0';
                    m_show_save_layout_dialog = true;
                }
                if (ImGui::MenuItem("Manage..."))
                    m_show_manage_layouts_dialog = true;
                ImGui::EndMenu(); // Layout
            }
            if (ImGui::BeginMenu("Preferences")) {
                ImGui::MenuItem("UI Font...", nullptr, &m_show_settings);
                // Saved at once; it takes effect at the next start.
                if (ImGui::MenuItem("Check for Updates at Startup", nullptr,
                                    &m_check_updates_on_startup))
                    m_state.saveBool("Updates", "CheckOnStartup", m_check_updates_on_startup);
                ImGui::EndMenu(); // Preferences
            }
            ImGui::EndMenu(); // View
        }
        if (ImGui::BeginMenu("Tools")) {
            // Extensions... is an action item: open the Extensions manager view
            // (and its Utility Space group when closed). It is not a toggle, so
            // a click never closes an already-open manager.
            if (ImGui::MenuItem("Extensions...")) {
                if (!m_show_utility_space)
                    m_show_utility_space = true;
                m_show_extensions = true;
            }
            ImGui::Separator();
            // Extension-declared tool actions nest under one submenu so the
            // top level stays flat as extensions grow (TRS-11 item 7).
            if (ImGui::BeginMenu("External Tools")) {
                const auto entries = toolsMenuEntries();
                if (entries.empty())
                    ImGui::MenuItem("(no external tools)", nullptr, false, false);
                for (const auto *tool : entries) {
                    const auto actions = externalToolActions(*tool);
                    for (std::size_t i = 0; i < actions.size(); ++i) {
                        if (actions[i].location != "tools")
                            continue;
                        // The label doubles as the action's dispatch key, so it is
                        // handed to runExternalTool() untouched; only the ImGui ID
                        // carries the disambiguator. Extension ids are deduplicated
                        // but labels are not, and a shared ID lets a click on one
                        // tool's row launch another's.
                        const std::string item_label =
                            actions[i].label + "##" + tool->id + "-" + std::to_string(i);
                        if (ImGui::MenuItem(item_label.c_str()))
                            runExternalTool(*tool, actions[i].label);
                    }
                }
                ImGui::EndMenu(); // External Tools
            }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Help")) {
            if (ImGui::MenuItem("How to Use", kShortcutHelp.display))
                toggleHelpWindow();
            if (ImGui::MenuItem("Tutorial"))
                requestTutorial();
            ImGui::Separator();
            // Opens the window and starts a check. The startup check (main) also starts one.
            if (ImGui::MenuItem("Check for Updates...")) {
                m_show_update_check = true;
                m_update_checker.start();
            }
            if (ImGui::MenuItem("Report an Issue...")) {
                m_issue_report_open_failed = !m_open_issue_report(kIssueReportUrl);
                // The POSIX opener can report only that xdg-open was spawned. Keep the URL visible
                // even then, since the eventual browser launch happens asynchronously.
                m_show_issue_report_details = true;
            }
            if (ImGui::MenuItem("Preview Environment Summary...")) {
                m_issue_report_open_failed = false;
                m_show_issue_report_details = true;
            }
            if (ImGui::MenuItem("About TRS..."))
                m_show_about = true;
            ImGui::EndMenu();
        }
        std::string agent_indicator;
        if (m_agent_server) {
            const AgentServerStatus status = m_agent_server->status();
            if (status.state == AgentServerState::Waiting) {
                agent_indicator = "Agent: listening";
            } else if (status.state == AgentServerState::Connected ||
                       status.state == AgentServerState::Busy) {
                agent_indicator = status.client_name.empty() ? "Agent: listening"
                                                             : "Agent: " + status.client_name;
            }
        }
        if (!agent_indicator.empty() && ImGui::MenuItem(agent_indicator.c_str())) {
            m_show_agent = true;
            m_show_utility_space = true;
        }
        // Track the repository containing the active circuit, or the launch
        // directory while the project is untitled.
        std::filesystem::path git_working_directory;
        if (!m_current_project_path.empty())
            git_working_directory = std::filesystem::path(m_current_project_path).parent_path();
        if (git_working_directory.empty()) {
            std::error_code error;
            git_working_directory = std::filesystem::current_path(error);
            if (error)
                git_working_directory.clear();
        }
        m_git_status_monitor.update(git_working_directory);

        std::string project_title;
        if (!m_current_project_path.empty()) {
            const auto p = m_current_project_path.find_last_of("\\/");
            const std::string filename = p != std::string::npos
                                             ? m_current_project_path.substr(p + 1)
                                             : m_current_project_path;
            project_title = (isDirty() ? "* " : "") + filename;
        } else if (isDirty()) {
            project_title = "*Untitled";
        }
        char fps_title[32];
        std::snprintf(fps_title, sizeof(fps_title), "%.1f FPS", io.Framerate);

        const auto measure_text = [](std::string_view text) {
            return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
        };
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float available_width = ImGui::GetContentRegionAvail().x;
        const float fps_width = measure_text(fps_title);
        // The build stamp has a fixed width, so it reserves its own space on the
        // right and the project and Git labels shorten to make room for it.
        std::string version_title = APP_VERSION;
        if (const std::string_view git_hash = APP_GIT_HASH; !git_hash.empty())
            version_title += " (" + std::string(git_hash) + ")";
        const float version_width = measure_text(version_title);
        // The build stamp and FPS keep their room. The notice takes the longest form that fits in
        // what is left of the header row beside them, and is dropped when not even "Update" fits.
        const float fixed_right_width = version_width + spacing + fps_width + spacing;
        const std::string update_notice_text =
            m_update_notice
                ? simulator::update_check::updateNoticeLabel(
                      *m_update_notice, available_width - fixed_right_width, spacing, measure_text)
                : std::string();
        const float notice_width =
            update_notice_text.empty() ? 0.0f : measure_text(update_notice_text) + spacing;
        const auto &git_status = m_git_status_monitor.status();
        const GitStatusHeaderLabels header_labels = fitGitHeaderLabels(
            project_title, git_status, available_width,
            fps_width + spacing + version_width + notice_width, spacing, measure_text);
        const std::string &visible_project_title = header_labels.project_title;
        const std::string &git_title = header_labels.git_title;
        m_last_git_title = git_title;
        const bool show_project_title = !visible_project_title.empty();
        const float gap_count = show_project_title ? 2.0f : 1.0f;
        const float right_width = notice_width + version_width + spacing + fps_width +
                                  measure_text(git_title) + spacing * gap_count +
                                  (show_project_title ? measure_text(visible_project_title) : 0.0f);
        // SameLine() adds the menu bar's group offset (its left padding) to the given
        // x, which would push the rightmost label past the bar's clip rect. Place the
        // cluster in screen coordinates instead so it ends exactly at the content edge.
        const ImVec2 line_pos = ImGui::GetCursorScreenPos();
        const float right_edge_x =
            ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - ImGui::GetStyle().WindowPadding.x;
        ImGui::SetCursorScreenPos(
            ImVec2(std::max(line_pos.x, right_edge_x - right_width), line_pos.y));
        if (!update_notice_text.empty()) {
            drawUpdateNotice(update_notice_text, m_update_notice->html_url);
            ImGui::SameLine();
        }
        if (show_project_title) {
            ImGui::Text("%s", visible_project_title.c_str());
            if (visible_project_title != project_title && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", project_title.c_str());
            ImGui::SameLine();
        }
        // Selectable so the label is clickable; the disabled text colour keeps
        // the look of the neighbouring passive labels.
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const bool clicked =
            ImGui::Selectable(git_title.c_str(), false, ImGuiSelectableFlags_None,
                              ImVec2(ImGui::CalcTextSize(git_title.c_str()).x, 0.0f));
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) {
            const std::string tooltip = m_git_status_monitor.details();
            ImGui::SetTooltip("%s", tooltip.c_str());
            // A click opens the Git History tab when a project is open in a
            // repository; it never closes an already-open tab.
            if (clicked && !m_current_project_path.empty() && git_status.has_value()) {
                m_show_git_history = true;
                m_show_utility_space = true;
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", fps_title);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", version_title.c_str());
        ImGui::EndMainMenuBar();
    }
    const bool focus_requirements = !io.WantTextInput && !ImGui::IsAnyItemActive() &&
                                    !ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup) &&
                                    shortcutPressed(kShortcutRequirements, true);
    if (focus_requirements) {
        m_show_utility_space = true;
        m_show_receiver_requirements = true;
    }

    // The utility docking group. Drawn ahead of the views so its dock node
    // exists before they are submitted and can dock into it this frame.
    drawUtilitySpace();

    // A widget gesture that has finished (no control still active) becomes one record before any
    // shortcut can undo it.
    flushWidgetEdit();

    // Keyboard shortcuts (skip while editing text fields). Every binding
    // resolves through kShortcut* above, so the handler and the menu strings
    // share one source of truth (TRS-11 item 8).
    if (!io.WantTextInput) {
        // Undo and redo are global, but never while a control owns the keyboard: a widget that
        // handles the key first must keep it (a text field keeps Ctrl+Z for its own text undo).
        if (shortcutPressed(kShortcutUndo, !ImGui::IsAnyItemActive()))
            undoEdit();
        if (shortcutPressed(kShortcutRedo, !ImGui::IsAnyItemActive()))
            redoEdit();
        if (shortcutPressed(kShortcutRedoAlt, !ImGui::IsAnyItemActive()))
            redoEdit();
        // Canvas edit commands scope to the focused canvas, like the Delete key does: the
        // widget's own focus reading gates them (a menu popup's focus never gates the menu
        // items, only these keyboard bindings).
        if (shortcutPressed(kShortcutDuplicate, !ImGui::IsAnyItemActive() && m_show_node_editor &&
                                                    m_graph_widget->canvasFocused()))
            m_graph_widget->runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Duplicate);
        if (shortcutPressed(kShortcutCopy, !ImGui::IsAnyItemActive() && m_show_node_editor &&
                                               m_graph_widget->canvasFocused()))
            m_graph_widget->runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Copy);
        if (shortcutPressed(kShortcutPaste, !ImGui::IsAnyItemActive() && m_show_node_editor &&
                                                m_graph_widget->canvasFocused()))
            m_graph_widget->runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Paste);
        if (shortcutPressed(kShortcutRotate, !ImGui::IsAnyItemActive() && m_show_node_editor &&
                                                 m_graph_widget->canvasFocused()))
            m_graph_widget->runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::Rotate90);
        if (shortcutPressed(kShortcutSelectAll, !ImGui::IsAnyItemActive() && m_show_node_editor &&
                                                    m_graph_widget->canvasFocused()))
            m_graph_widget->runCanvasEditCommand(NodeGraphWidget::CanvasEditCommand::SelectAll);
        if (shortcutPressed(kShortcutSave, true)) {
            if (!m_current_project_path.empty())
                saveProject(m_current_project_path);
            else
                saveFileDialog();
        }
        if (shortcutPressed(kShortcutSaveAs, true))
            saveFileDialog();
        if (shortcutPressed(kShortcutOpen, true)) {
            if (isDirty()) {
                m_pending_action = PendingAction::Open;
                m_show_unsaved_dialog = true;
            } else
                openFileDialog();
        }
        if (shortcutPressed(kShortcutNew, true)) {
            if (isDirty()) {
                m_pending_action = PendingAction::New;
                m_show_unsaved_dialog = true;
            } else
                newProject();
        }
        if (shortcutPressed(kShortcutCloseProject, true)) {
            if (isDirty()) {
                m_pending_action = PendingAction::Close;
                m_show_unsaved_dialog = true;
            } else
                closeProject();
        }
        if (shortcutPressed(kShortcutHelp, true))
            toggleHelpWindow();
    }

    // First-run tutorial offer. Must stay ahead of the Unsaved Changes block so
    // that "Start Tutorial" can raise that dialog within the same frame.
    if (m_show_tutorial_first_run_prompt) {
        ImGui::OpenPopup("Welcome to Tiny RF Simulator");
    }
    if (ImGui::BeginPopupModal("Welcome to Tiny RF Simulator", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("New here? A short guided tutorial walks you through building");
        ImGui::Text("and probing your first signal chain.");
        ImGui::Spacing();
        ImGui::TextDisabled("Re-run it anytime from Help > Tutorial.");
        ImGui::Separator();
        // Either answer marks the tutorial completed: this prompt is a one-time
        // offer, not a reminder that returns until the walkthrough is finished.
        if (ImGui::Button("Start Tutorial", ImVec2(140, 0))) {
            m_tutorial_state.markCompleted();
            m_show_tutorial_first_run_prompt = false;
            ImGui::CloseCurrentPopup();
            requestTutorial();
        }
        ImGui::SameLine();
        if (ImGui::Button("Not Now", ImVec2(140, 0))) {
            m_tutorial_state.markCompleted();
            m_show_tutorial_first_run_prompt = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Unsaved Changes popup — use a bool flag instead of OpenPopup/BeginPopupModal,
    // which can be unreliable when called from inside a menu bar context.
    if (m_show_unsaved_dialog) {
        ImGui::OpenPopup("Unsaved Changes");
    }
    if (ImGui::BeginPopupModal("Unsaved Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("You have unsaved changes. Save before continuing?");
        if (ImGui::Button("Save", ImVec2(120, 0))) {
            if (!m_current_project_path.empty())
                saveProject(m_current_project_path);
            else {
                // Save As runs through the async dialog service; the pending
                // action completes on the save's completion, not inline. A
                // cancelled dialog keeps the pending action, but the popup is
                // gone by then (the per-frame flag reset it), so a cancel
                // silently leaves the action pending — the user retries the
                // menu item and the popup reopens because the project is
                // still dirty.
                m_file_dialog_service->requestSaveFile(
                    "Save Project As", {"RF Simulator Project (*.rfsim)", "*.rfsim"}, ".",
                    [this](const std::vector<std::string> &path) {
                        if (!path.empty())
                            saveProject(path[0]);
                        finishPendingActionAfterSave();
                    });
                ImGui::CloseCurrentPopup();
                return;
            }
            if (!isDirty()) {
                // Save succeeded — execute the pending action now
                finishPendingActionAfterSave();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) {
            m_pending_action = PendingAction::None;
            m_pending_recent.clear();
            m_show_unsaved_dialog = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
        if (ui::dangerButton("Discard", ImVec2(120, 0))) {
            auto action = m_pending_action;
            m_pending_action = PendingAction::None;
            m_show_unsaved_dialog = false;
            ImGui::CloseCurrentPopup();
            // Execute immediately — user chose to discard
            switch (action) {
            case PendingAction::New:
                newProject();
                break;
            case PendingAction::Open:
                openFileDialog();
                break;
            case PendingAction::OpenRecent:
                loadRecentProject(m_pending_recent);
                break;
            case PendingAction::Close:
                closeProject();
                break;
            case PendingAction::Exit:
                exitApplication();
                break;
            case PendingAction::Tutorial:
                startTutorial();
                break;
            case PendingAction::ReloadParts:
                reloadFromDisk();
                break;
            default:
                break;
            }
        }
        ImGui::EndPopup();
    }

    // Save Layout As popup
    if (m_show_save_layout_dialog) {
        ImGui::OpenPopup("Save Layout As");
    }
    if (ImGui::BeginPopupModal("Save Layout As", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("Name", m_layout_name_buf, sizeof(m_layout_name_buf));
        bool can_save = m_layout_name_buf[0] != '\0';
        if (!can_save)
            ImGui::BeginDisabled();
        if (ImGui::Button("Save", ImVec2(120, 0))) {
            m_layout_manager.saveNamedLayout(m_layout_name_buf);
            m_layout_name_buf[0] = '\0';
            m_show_save_layout_dialog = false;
            ImGui::CloseCurrentPopup();
        }
        if (!can_save)
            ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) {
            m_layout_name_buf[0] = '\0';
            m_show_save_layout_dialog = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Manage Layouts popup
    if (m_show_manage_layouts_dialog) {
        ImGui::OpenPopup("Manage Layouts");
    }
    if (ImGui::BeginPopupModal("Manage Layouts", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        auto names = m_layout_manager.listNamedLayouts();
        if (names.empty())
            ImGui::TextDisabled("No saved layouts.");
        for (const auto &name : names) {
            ImGui::PushID(name.c_str());
            if (m_rename_target == name) {
                ImGui::SetNextItemWidth(160);
                ImGui::InputText("##rename", m_rename_buf, sizeof(m_rename_buf));
                ImGui::SameLine();
                if (ImGui::Button("OK")) {
                    if (m_rename_buf[0] != '\0') {
                        if (m_layout_manager.renameNamedLayout(name, m_rename_buf))
                            m_rename_target.clear();
                        else
                            LOG_ERROR("Failed to rename layout '%s' to '%s'", name.c_str(),
                                      m_rename_buf);
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("X"))
                    m_rename_target.clear();
            } else {
                ImGui::Text("%s", name.c_str());
                ImGui::SameLine();
                if (ImGui::Button("Load"))
                    m_layout_manager.loadNamedLayout(name);
                ImGui::SameLine();
                if (ImGui::Button("Rename")) {
                    m_rename_target = name;
                    std::snprintf(m_rename_buf, sizeof(m_rename_buf), "%s", name.c_str());
                }
                ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
                if (ui::dangerButton("Delete"))
                    m_layout_manager.deleteNamedLayout(name);
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Button("Close", ImVec2(120, 0))) {
            m_rename_target.clear();
            m_show_manage_layouts_dialog = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    drawComponentFormModal();

    if (m_show_node_editor)
        m_graph_widget->draw("Node Editor", &m_show_node_editor);

    if (m_show_spectrum)
        m_spectrum_widget->draw("Spectrum Analyzer", &m_show_spectrum);

    // The utility family lives in the second window. When that window is
    // closed its views are hidden too; their open flags stay for the group to
    // restore. Bare headless fixtures without docking keep drawing the views
    // as ordinary floating windows.
    const bool utility_views_visible =
        m_show_utility_space || (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) == 0;
    const bool receiver_requirements_visible =
        utility_views_visible && m_show_receiver_requirements;
    const bool rf_budget_visible = utility_views_visible && m_show_rf_budget;
    const auto conversionActive = [this] {
        return m_na_engine.measurementMode() ==
               NetworkAnalyzerEngine::MeasurementMode::SingleConversion;
    };

    if (m_show_na || (receiver_requirements_visible && !conversionActive()))
        m_na_engine.update();
    if (m_show_na)
        m_na_widget->draw("Network Analyzer", &m_show_na);
    if (receiver_requirements_visible || rf_budget_visible)
        refreshRfBudgetEvaluation();
    if (rf_budget_visible) {
        m_rf_budget_widget->draw("RF Budget", &m_show_rf_budget, m_rf_budget,
                                 m_receiver_requirements, m_library, m_rf_budget_evaluation);
    }
    if (receiver_requirements_visible) {
        const auto [result, context] = measureReceiverRequirements();
        m_receiver_requirements_widget->draw("Receiver Requirements", &m_show_receiver_requirements,
                                             m_receiver_requirements, result,
                                             m_rf_budget_evaluation, &m_rf_budget, &context,
                                             &m_receiver_performance_engine.measurements());
    }

    if (utility_views_visible && m_show_sparam_viewer) {
        m_sparam_viewer_widget->setSources(sparamViewerSources());
        m_sparam_viewer_widget->draw("S-Parameter Viewer", &m_show_sparam_viewer);
    }

    if (utility_views_visible && m_show_git_history) {
        m_git_history_widget->setProjectDirty(isDirty());
        m_git_history_widget->setProjectTitle(
            m_current_project_path.empty()
                ? std::string()
                : std::filesystem::path(m_current_project_path).stem().string());
        m_git_history_widget->draw("Git History", &m_show_git_history, &m_show_git_overlay,
                                   &m_git_overlay_side_by_side);
        // Rebuild when a new diff arrived, the circuit changed, or the toggle
        // just turned on while no overlay exists yet. The project revision
        // advances on ordinary component/link edits, which do not bump the
        // runtime epoch.
        const int serial = m_git_history_widget->diffSerial();
        const std::uint64_t epoch = m_circuit_runtime.epoch();
        const std::uint64_t revision = projectRevision();
        if (m_show_git_overlay &&
            (m_git_overlay_diff_serial != serial || m_git_overlay_epoch != epoch ||
             m_git_overlay_revision != revision)) {
            m_git_overlay_diff_serial = serial;
            m_git_overlay_epoch = epoch;
            m_git_overlay_revision = revision;
            rebuildGitOverlay();
        }
    }

    if (utility_views_visible && m_show_frequency_planner) {
        m_frequency_plan_widget->draw("Frequency Planner", &m_show_frequency_planner,
                                      [this]() { exportFrequencyPlanDialog(); });
    }

    if (utility_views_visible && m_show_filter_designer) {
        m_filter_synthesis_widget->draw(
            "Filter Designer", &m_show_filter_designer,
            [this](const filter_synthesis::Design &design, const std::string &part_number,
                   const std::string &manufacturer, const std::string &description,
                   std::string &error) {
                return exportFilterDesignerToLibrary(design, part_number, manufacturer, description,
                                                     error);
            });
    }

    if (m_show_power_meter)
        m_power_meter_widget->draw("Power Meter", &m_show_power_meter);

    m_pfb_views.draw();

    for (size_t i = 0; i < m_generator_widgets.size(); ++i) {
        m_generator_widgets[i]->draw("Generators");
    }

    if (m_show_properties && m_inspector_panel)
        m_inspector_panel->draw("Properties", &m_show_properties);

    if (m_show_library && m_library_browser) {
        m_library_browser->draw("Component Library", &m_show_library);
    }
    if (utility_views_visible && m_show_calculator && m_calculator_widget) {
        m_calculator_widget->draw("Filter Calculator", &m_show_calculator);
    }
    if (utility_views_visible && m_show_test_flow) {
        m_test_flow_widget->draw(
            "Test Flow", &m_show_test_flow, [this]() { openTestFlowDialog(); },
            [this]() { exportTestFlowDialog(); }, [this]() { saveTestFlowDialog(); },
            flowPortabilityNote(m_current_project_path, m_test_flow_widget->selectedPath()));
    }

    if (utility_views_visible && m_show_agent) {
        AgentPanelView view;
        view.server_on = m_agent_server_enabled;
        view.status = m_agent_server ? m_agent_server->status() : AgentServerStatus{};
        if (m_agent_server_enabled && !m_agent_startup_error.empty() &&
            (view.status.state == AgentServerState::Off ||
             view.status.state == AgentServerState::Error)) {
            view.status.state = AgentServerState::Error;
            view.status.error = m_agent_startup_error;
        }
        std::filesystem::path bridge_path = std::filesystem::path(appExeDir()) / "rf-sim-mcp";
#ifdef _WIN32
        bridge_path += ".exe";
#endif
        view.bridge_path = bridge_path.string();
        view.activity = &m_agent_host->activity();
        view.checkpoints = &m_agent_host->checkpoints();
        m_agent_panel_widget.draw("Agent", &m_show_agent, view);
    }
    if (utility_views_visible)
        drawExtensionsPanel();

    if (m_show_settings) {
        if (std::exchange(m_focus_settings, false))
            ImGui::SetNextWindowFocus();
        m_settings_panel.draw(&m_show_settings, m_ui_font);
    }

    drawUpdateCheck();
    drawAbout();
    drawIssueReportDetails();

    if (m_show_log)
        m_log_widget.draw("Log", &m_show_log);

    if (utility_views_visible && m_show_help)
        m_help_widget.draw("How to Use", &m_show_help);

    // A sibling tab can take focus when it reappears with the Utility Space.
    // Select Requirements after all utility tabs have been submitted.
    if (focus_requirements) {
        if (ImGuiWindow *requirements = ImGui::FindWindowByName("Receiver Requirements")) {
            ImGui::FocusWindow(requirements);
            if (requirements->DockNode && requirements->DockNode->TabBar)
                requirements->DockNode->TabBar->NextSelectedTabId = requirements->TabId;
            // The selected tab may not have submitted items yet. Let the first
            // Tab initialize navigation rather than move from a stale item ID.
            ImGui::NavInitWindow(requirements, false);
            if (GImGui->NavId == 0)
                ImGui::SetNavCursorVisible(false);
        }
    }

    if (m_show_tutorial) {
        m_tutorial_widget.draw(m_tutorial_state);
        // Finish/Exit deactivate TutorialState from inside the widget; mirror
        // that back onto the app's visibility flag.
        m_show_tutorial = m_tutorial_state.isActive();
    }

    // Last so a Trust request raised from the Extensions panel or a refused
    // run opens within the same frame.
    drawExtensionTrustPrompt();
    drawProjectOperationNotice();
}

RfSimulatorApp::~RfSimulatorApp() {
    if (m_agent_server)
        m_agent_server->stop();
    // From the widget's pan cache, never ImNodes: src/main.cpp destroys the
    // ImNodes context before this destructor runs.
    saveViewportPan();
    m_state.saveBool("WindowState", "Log", m_show_log);
    m_state.saveBool("WindowState", "SpectrumAnalyzer", m_show_spectrum);
    m_state.saveBool("WindowState", "NetworkAnalyzer", m_show_na);
    m_state.saveBool("WindowState", "SParameterViewer", m_show_sparam_viewer);
    m_state.saveBool("WindowState", "GitHistory", m_show_git_history);
    m_state.saveBool("WindowState", "PowerMeter", m_show_power_meter);
    m_state.saveBool("WindowState", "ReceiverRequirements", m_show_receiver_requirements);
    m_state.saveBool("WindowState", "RfBudget", m_show_rf_budget);
    m_state.saveBool("WindowState", "FrequencyPlanner", m_show_frequency_planner);
    m_state.saveBool("WindowState", "FilterDesigner", m_show_filter_designer);
    m_state.saveBool("WindowState", "Properties", m_show_properties);
    m_pfb_views.saveVisibility(m_circuit_runtime.components(), m_state);
    m_state.saveBool("WindowState", "NodeEditor", m_show_node_editor);
    m_state.saveBool("WindowState", "Help", m_show_help);
    m_state.saveBool("WindowState", "UtilitySpace", m_show_utility_space);
    m_state.saveBool("WindowState", "FilterCalculator", m_show_calculator);
    m_state.saveBool("WindowState", "TestFlow", m_show_test_flow);
    m_state.saveBool("WindowState", "Agent", m_show_agent);
    if (m_spectrum_widget) {
        m_state.save("SpectrumAnalyzer", "Markers",
                     m_spectrum_widget->markerSessionState().c_str());
        m_state.saveBool("SpectrumAnalyzer", "PeakTable", m_spectrum_widget->peakTable().visible());
        m_state.saveBool("SpectrumAnalyzer", "Harmonics", m_spectrum_widget->harmonics().visible());
        m_state.saveBool("SpectrumAnalyzer", "Im3", m_spectrum_widget->im3().visible());
        m_state.saveBool("SpectrumAnalyzer", "ChannelPower",
                         m_spectrum_widget->channelPower().visible());
        m_state.saveBool("SpectrumAnalyzer", "OccupiedBandwidth",
                         m_spectrum_widget->occupiedBandwidth().visible());
    }
}

[[noreturn]] void RfSimulatorApp::exitApplication() {
    // std::exit skips this class's destructor, so the viewport is persisted
    // here; the widget-cache read needs no ImNodes context either way.
    saveViewportPan();
    if (m_agent_server)
        m_agent_server->stop();
    std::exit(0);
}
