#pragma once

#include "frequency_plan_widget.h"
#include "receiver_requirements.h"
#include "rf_budget.h"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct AgentCall {
    std::string tool;
    nlohmann::ordered_json arguments;
    std::string client;
};

struct AgentPlacement {
    int graph_node_id = -1;
    std::optional<std::array<float, 2>> position;
    int column = 0;
    int row = 0;
};

// The project's graph records, in record order, plus which one is active.
struct AgentGraphList {
    std::vector<std::string> names;
    int active = 0;
};

struct AgentActivity {
    std::chrono::system_clock::time_point time;
    std::string tool, client, summary;
    bool ok = true;
    std::string error_code;
    double duration_ms = 0.0;
};

enum class AgentReplacementCause { NewProject, OpenedProject, Tutorial, Reverted, SwitchedGraph };

// Outcome of an agent-requested project load. `cleared` means the open project was reset before
// the failure, so the circuit was replaced even though the load did not succeed.
struct AgentProjectLoadResult {
    bool loaded = false;
    bool cleared = false;
};

class IAgentHost {
  public:
    virtual ~IAgentHost() = default;

    virtual void beginCheckpoint(const AgentCall &) = 0;
    virtual void commitCheckpoint(const std::string &summary) = 0;
    virtual void discardCheckpoint() = 0;
    virtual void placeComponents(const std::vector<AgentPlacement> &) = 0;
    virtual std::array<float, 2> nodeEditorSpacePosition(int graph_node_id) const = 0;
    // Returns whether the component's stored editor position changed.
    virtual bool setNodeEditorSpacePosition(int graph_node_id, std::array<float, 2> position) = 0;
    virtual bool appModalOpen() const = 0;
    virtual std::optional<std::string> projectName() const = 0;
    // Project files use the GUI's save and load paths without dialogs. saveProjectFile returns
    // false when the file cannot be written; the previous path and dirty state are kept.
    virtual std::optional<std::string> projectPath() const = 0;
    // Existing user-library roots only; implementations do not accept caller-selected paths.
    virtual std::optional<std::string> componentLibraryRoot(std::string_view) const {
        return std::nullopt;
    }
    // The project's graph records, in record order, plus which one is active. nullopt when the
    // host has no such state; graph tools then report INTERNAL.
    virtual std::optional<AgentGraphList> graphList() const { return std::nullopt; }
    // Switches the live circuit to graph record |index| (same ordering as graphList). The caller
    // checks the epoch; implementations perform the app-level switch.
    virtual bool switchToGraph(int index) { return false; }
    virtual bool saveProjectFile(const std::string &path) = 0;
    // Project-relative external RF data files preserved by the most recent successful save.
    virtual std::vector<std::string> savedProjectDataFiles() const { return {}; }
    virtual AgentProjectLoadResult loadProjectFile(const std::string &path) = 0;
    // The receiver requirement modes shown in the Receiver Requirements panel. nullopt when the
    // host has no such state; the tools then report INTERNAL.
    virtual std::optional<ReceiverRequirementsSet> receiverRequirements() const {
        return std::nullopt;
    }
    // Replaces every mode and the selection. The caller opens the checkpoint and marks the project
    // modified; implementations only assign the stored set and never mark it dirty themselves.
    virtual bool setReceiverRequirements(const ReceiverRequirementsSet &) { return false; }
    // The RF budget shown in the Budget panel. nullopt when the host has no such state; the tools
    // then report INTERNAL.
    virtual std::optional<RfBudget> rfBudget() const { return std::nullopt; }
    // Replaces the stored budget. The caller opens the checkpoint and marks the project modified;
    // implementations only assign the stored value and never mark it dirty themselves.
    virtual bool setRfBudget(const RfBudget &) { return false; }
    // The Frequency Planner inputs saved with the project. nullopt when the host has no planner
    // state; the planner tools then report INTERNAL.
    virtual std::optional<FrequencyPlanWidget::Inputs> frequencyPlanInputs() const {
        return std::nullopt;
    }
    // Replaces every planner input. The caller opens the checkpoint and marks the project
    // modified; implementations only assign the stored inputs and never mark them dirty.
    virtual bool setFrequencyPlanInputs(const FrequencyPlanWidget::Inputs &) { return false; }
    // Rescans the app's component library after an agent write that added library files.
    virtual void refreshComponentLibrary() {}
    // Writes the design review report and its companion files through the app's export path.
    // Sets `error` when the export fails.
    virtual bool exportDesignReport(const std::string &, std::string &error) {
        error = "design report export is unavailable";
        return false;
    }
    virtual void recordActivity(const AgentActivity &) = 0;
};
