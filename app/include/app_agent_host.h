#pragma once

#include "agent_host.h"
#include "node_graph_widget.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// -----------------------------------------------------------------------
// AgentCheckpoint — a recorded snapshot of project state taken at the
// start of an agent tool call, kept for undo / revert.
// -----------------------------------------------------------------------
struct AgentCheckpoint {
    std::uint64_t id;
    std::chrono::system_clock::time_point time;
    std::string tool, client, summary;
    nlohmann::json snapshot;
};

// -----------------------------------------------------------------------
// AppAgentHost — app-side IAgentHost implementation.
//
// Owns checkpoints (newest 20), activity log (newest 50), node placement
// through the NodeGraphWidget, and modal detection through ImGui.
// -----------------------------------------------------------------------
class AppAgentHost final : public IAgentHost {
  public:
    struct Hooks {
        std::function<nlohmann::json()> capture;
        std::function<std::optional<std::string>()> project_name;
        std::function<std::optional<std::string>()> project_path;
        std::function<std::string()> project_library_root;
        std::function<bool(const std::string &)> save_project;
        // Graph records for the agent surface: names + active index, and the app-level switch.
        std::function<AgentGraphList()> graph_list;
        std::function<bool(int)> switch_graph;
        std::function<AgentProjectLoadResult(const std::string &)> load_project;
        std::function<std::vector<std::string>()> saved_project_data_files;
        std::function<ReceiverRequirementsSet()> receiver_requirements;
        std::function<void(const ReceiverRequirementsSet &)> set_receiver_requirements;
        std::function<RfBudget()> rf_budget;
        std::function<void(const RfBudget &)> set_rf_budget;
        std::function<FrequencyPlanWidget::Inputs()> frequency_plan_inputs;
        std::function<void(const FrequencyPlanWidget::Inputs &)> set_frequency_plan_inputs;
        std::function<void()> refresh_component_library;
        std::function<bool(const std::string &, std::string &)> export_design_report;
        // Undo grouping for one tool call: begin opens the record, end commits it under `label`.
        std::function<void()> begin_edit_group;
        std::function<void(const std::string &label)> end_edit_group;
    };

    AppAgentHost(NodeGraphWidget &graph_widget, Hooks hooks);

    // Native-dialog modal state: appModalOpen() also reports an open async
    // file dialog so the agent pump parks while one is up. The app sets this
    // once after constructing the RfSimulatorApp-owned service.
    void setFileDialogService(const class FileDialogService *service);
    // -- Checkpoint query ------------------------------------------------
    const std::deque<AgentCheckpoint> &checkpoints() const { return m_checkpoints; }
    const std::deque<AgentActivity> &activity() const { return m_activity; }

    const AgentCheckpoint *findCheckpoint(std::uint64_t id) const;
    // Removes checkpoint |id| and all newer ones; returns their summaries.
    std::vector<std::string> removeCheckpointsFrom(std::uint64_t id);
    void clearCheckpoints();

    // -- IAgentHost ------------------------------------------------------
    void beginCheckpoint(const AgentCall &call) override;
    void commitCheckpoint(const std::string &summary) override;
    void discardCheckpoint() override;
    void placeComponents(const std::vector<AgentPlacement> &placements) override;
    std::array<float, 2> nodeEditorSpacePosition(int graph_node_id) const override;
    bool setNodeEditorSpacePosition(int graph_node_id, std::array<float, 2> position) override;
    bool appModalOpen() const override;
    std::optional<AgentGraphList> graphList() const override;
    bool switchToGraph(int index) override;
    std::optional<std::string> projectName() const override;
    std::optional<std::string> projectPath() const override;
    std::optional<std::string> componentLibraryRoot(std::string_view scope) const override;
    bool saveProjectFile(const std::string &path) override;
    std::vector<std::string> savedProjectDataFiles() const override;
    AgentProjectLoadResult loadProjectFile(const std::string &path) override;
    std::optional<ReceiverRequirementsSet> receiverRequirements() const override;
    bool setReceiverRequirements(const ReceiverRequirementsSet &set) override;
    std::optional<RfBudget> rfBudget() const override;
    bool setRfBudget(const RfBudget &budget) override;
    std::optional<FrequencyPlanWidget::Inputs> frequencyPlanInputs() const override;
    bool setFrequencyPlanInputs(const FrequencyPlanWidget::Inputs &inputs) override;
    void refreshComponentLibrary() override;
    bool exportDesignReport(const std::string &path, std::string &error) override;
    void recordActivity(const AgentActivity &activity) override;

  private:
    const class FileDialogService *m_file_dialog_service = nullptr;
    NodeGraphWidget &m_graph_widget;
    Hooks m_hooks;

    std::deque<AgentCheckpoint> m_checkpoints;
    std::deque<AgentActivity> m_activity;

    // In-progress checkpoint (between begin/commit or begin/discard).
    std::string m_pending_tool, m_pending_client;
    nlohmann::json m_pending_snapshot;
    bool m_has_pending = false;

    std::uint64_t m_next_checkpoint_id = 1;
};

// Grid constants used by the auto-layout path of placeComponents.
inline constexpr float kAgentGridColumnWidth = 260.0f;
inline constexpr float kAgentGridRowHeight = 160.0f;