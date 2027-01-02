#include "app_agent_host.h"
#include "file_dialog_service.h"
#include "logging_core.h"

#include <cstdlib>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h> // GetTopMostPopupModal
#include <unordered_set>

namespace {
constexpr float kAgentGridHorizontalGap = 32.0f;
}

// ======================================================================
// Construction
// ======================================================================
AppAgentHost::AppAgentHost(NodeGraphWidget &graph_widget, Hooks hooks)
    : m_graph_widget(graph_widget), m_hooks(std::move(hooks)) {}

// ======================================================================
// Checkpoints
// ======================================================================
void AppAgentHost::beginCheckpoint(const AgentCall &call) {
    if (m_has_pending) {
        // A begin with no end. The interrupted snapshot is the only revert point for the
        // edits its call made, so keep it as a checkpoint instead of overwriting it.
        LOG_WARN("AppAgentHost: checkpoint for %s was never closed; committing it as interrupted",
                 m_pending_tool.c_str());
        commitCheckpoint("interrupted: " + m_pending_tool);
    }
    // One undo record per call: an interrupted commit above closed its own group, so the edits
    // that follow belong to this one.
    if (m_hooks.begin_edit_group)
        m_hooks.begin_edit_group();
    m_pending_tool = call.tool;
    m_pending_client = call.client;
    m_pending_snapshot = m_hooks.capture();
    m_has_pending = true;
}

void AppAgentHost::commitCheckpoint(const std::string &summary) {
    if (!m_has_pending) {
        LOG_WARN("AppAgentHost::commitCheckpoint called without a pending checkpoint");
        return;
    }
    const std::string undo_label = "Agent: " + m_pending_tool;
    if (m_hooks.end_edit_group)
        m_hooks.end_edit_group(undo_label);

    AgentCheckpoint cp;
    cp.id = m_next_checkpoint_id++;
    cp.time = std::chrono::system_clock::now();
    cp.tool = std::move(m_pending_tool);
    cp.client = std::move(m_pending_client);
    cp.summary = summary;
    cp.snapshot = std::move(m_pending_snapshot);

    m_checkpoints.push_back(std::move(cp));
    m_has_pending = false;

    // Keep only the newest 20.
    while (m_checkpoints.size() > 20)
        m_checkpoints.pop_front();
}

void AppAgentHost::discardCheckpoint() {
    // A discarded call's group commits nothing when its edits changed nothing.
    if (m_has_pending && m_hooks.end_edit_group)
        m_hooks.end_edit_group("Agent: " + m_pending_tool);
    m_has_pending = false;
    m_pending_tool.clear();
    m_pending_client.clear();
    m_pending_snapshot = nlohmann::json();
}

const AgentCheckpoint *AppAgentHost::findCheckpoint(std::uint64_t id) const {
    for (const auto &cp : m_checkpoints) {
        if (cp.id == id)
            return &cp;
    }
    return nullptr;
}

std::vector<std::string> AppAgentHost::removeCheckpointsFrom(std::uint64_t id) {
    std::vector<std::string> removed;
    while (!m_checkpoints.empty()) {
        if (m_checkpoints.back().id >= id) {
            removed.push_back(m_checkpoints.back().summary);
            m_checkpoints.pop_back();
        } else {
            break;
        }
    }
    // removed was built from newest-first; reverse to chronological order.
    std::reverse(removed.begin(), removed.end());
    return removed;
}

void AppAgentHost::clearCheckpoints() { m_checkpoints.clear(); }

// ======================================================================
// Placement
// ======================================================================
void AppAgentHost::placeComponents(const std::vector<AgentPlacement> &placements) {
    std::unordered_set<int> new_node_ids;
    for (const auto &placement : placements)
        new_node_ids.insert(placement.graph_node_id);

    const auto existing_bounds = m_graph_widget.nodeBoundsExcluding(new_node_ids);
    const ImVec2 origin = existing_bounds ? ImVec2(existing_bounds->max.x + kAgentGridHorizontalGap,
                                                   existing_bounds->min.y)
                                          : ImVec2(0.0f, 0.0f);

    for (const auto &p : placements) {
        ImVec2 pos;
        if (p.position.has_value()) {
            pos = ImVec2((*p.position)[0], (*p.position)[1]);
        } else {
            pos = ImVec2(origin.x + static_cast<float>(p.column) * kAgentGridColumnWidth,
                         origin.y + static_cast<float>(p.row) * kAgentGridRowHeight);
        }
        m_graph_widget.setNodeEditorSpacePosition(p.graph_node_id, pos);
    }
}
std::array<float, 2> AppAgentHost::nodeEditorSpacePosition(int graph_node_id) const {
    const ImVec2 position = m_graph_widget.editorPositionForSave(graph_node_id);
    return {position.x, position.y};
}

bool AppAgentHost::setNodeEditorSpacePosition(int graph_node_id, std::array<float, 2> position) {
    return m_graph_widget.setNodeEditorSpacePosition(graph_node_id,
                                                     ImVec2(position[0], position[1]));
}

// ======================================================================
// Modal detection
// ======================================================================
bool AppAgentHost::appModalOpen() const {
    if (m_file_dialog_service && m_file_dialog_service->busy())
        return true;
    return ImGui::GetCurrentContext() && ImGui::GetTopMostPopupModal();
}

void AppAgentHost::setFileDialogService(const FileDialogService *service) {
    m_file_dialog_service = service;
}

// ======================================================================
// Project name
// ======================================================================
std::optional<AgentGraphList> AppAgentHost::graphList() const {
    if (!m_hooks.graph_list)
        return std::nullopt;
    return m_hooks.graph_list();
}

bool AppAgentHost::switchToGraph(int index) {
    return m_hooks.switch_graph && m_hooks.switch_graph(index);
}

std::optional<std::string> AppAgentHost::projectName() const {
    if (m_hooks.project_name)
        return m_hooks.project_name();
    return std::nullopt;
}

// ======================================================================
// Project files
// ======================================================================
std::optional<std::string> AppAgentHost::projectPath() const {
    if (m_hooks.project_path)
        return m_hooks.project_path();
    return std::nullopt;
}

std::optional<std::string> AppAgentHost::componentLibraryRoot(std::string_view scope) const {
    namespace fs = std::filesystem;
    if (scope == "project") {
        if (m_hooks.project_library_root)
            return m_hooks.project_library_root();
        std::error_code ec;
        // The Project root is beside the project file (the CWD when no
        // project is open) — the same rule refreshExtensions() scans by.
        if (m_hooks.project_path) {
            const auto project_path = m_hooks.project_path();
            if (project_path && !project_path->empty())
                return (fs::path(*project_path).parent_path() / "rf-sim-libraries").string();
        }
        const fs::path root = fs::current_path(ec);
        if (ec)
            return std::nullopt;
        return (root / "rf-sim-libraries").string();
    }
    if (scope != "global")
        return std::nullopt;

#ifdef _WIN32
    const char *home = std::getenv("USERPROFILE");
#else
    const char *home = std::getenv("HOME");
#endif
    if (!home || !*home)
        return std::nullopt;
    return (fs::path(home) / ".rf-sim" / "libraries").string();
}

bool AppAgentHost::saveProjectFile(const std::string &path) {
    return m_hooks.save_project && m_hooks.save_project(path);
}
std::vector<std::string> AppAgentHost::savedProjectDataFiles() const {
    if (m_hooks.saved_project_data_files)
        return m_hooks.saved_project_data_files();
    return {};
}

AgentProjectLoadResult AppAgentHost::loadProjectFile(const std::string &path) {
    if (!m_hooks.load_project)
        return {};
    return m_hooks.load_project(path);
}

std::optional<ReceiverRequirementsSet> AppAgentHost::receiverRequirements() const {
    if (!m_hooks.receiver_requirements)
        return std::nullopt;
    return m_hooks.receiver_requirements();
}

bool AppAgentHost::setReceiverRequirements(const ReceiverRequirementsSet &set) {
    if (!m_hooks.set_receiver_requirements)
        return false;
    m_hooks.set_receiver_requirements(set);
    return true;
}

std::optional<RfBudget> AppAgentHost::rfBudget() const {
    if (!m_hooks.rf_budget)
        return std::nullopt;
    return m_hooks.rf_budget();
}

bool AppAgentHost::setRfBudget(const RfBudget &budget) {
    if (!m_hooks.set_rf_budget)
        return false;
    m_hooks.set_rf_budget(budget);
    return true;
}

std::optional<FrequencyPlanWidget::Inputs> AppAgentHost::frequencyPlanInputs() const {
    if (!m_hooks.frequency_plan_inputs)
        return std::nullopt;
    return m_hooks.frequency_plan_inputs();
}

bool AppAgentHost::setFrequencyPlanInputs(const FrequencyPlanWidget::Inputs &inputs) {
    if (!m_hooks.set_frequency_plan_inputs)
        return false;
    m_hooks.set_frequency_plan_inputs(inputs);
    return true;
}

void AppAgentHost::refreshComponentLibrary() {
    if (m_hooks.refresh_component_library)
        m_hooks.refresh_component_library();
}

bool AppAgentHost::exportDesignReport(const std::string &path, std::string &error) {
    if (!m_hooks.export_design_report) {
        error = "design report export is unavailable";
        return false;
    }
    return m_hooks.export_design_report(path, error);
}

// ======================================================================
// Activity log
// ======================================================================
void AppAgentHost::recordActivity(const AgentActivity &activity) {
    // Trim before pushing: if full, pop the oldest entry first.
    while (m_activity.size() >= 50)
        m_activity.pop_front();

    m_activity.push_back(activity);

    if (activity.ok) {
        LOG_INFO("Agent: %s %s", activity.tool.c_str(), activity.summary.c_str());
    } else {
        LOG_INFO("Agent: %s failed: %s", activity.tool.c_str(), activity.error_code.c_str());
    }
}