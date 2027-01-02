#pragma once

#include "agent_api.h"
#include "component_params.h"

#include <cctype>
#include <filesystem>
#include <string>

// Windows drive and UNC paths are absolute on the normal Windows build. FTLC's
// Windows target has a POSIX-shaped std::filesystem::path and reports
// is_absolute() false for them, so recognize the native spellings explicitly.
inline bool isAbsoluteAgentPath(const std::filesystem::path &path) {
#if defined(__ftl_windows__)
    const std::string text = path.string();
    if (text.size() >= 3 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':' &&
        (text[2] == '/' || text[2] == '\\'))
        return true;
    if (text.size() >= 2 && (text[0] == '/' || text[0] == '\\') &&
        (text[1] == '/' || text[1] == '\\'))
        return true;
#endif
    return path.is_absolute();
}

// Validates an agent-written output path: absolute, no control byte below 0x20, expected
// extension (case-insensitive), and on Windows no ':' after the root name. Reports
// INVALID_ARGUMENT at /path.
std::filesystem::path agentOutputPath(const std::string &text, const std::string &extension,
                                      const std::string &hint);

// Checks an agent output destination before writing: the parent folder exists, the target is
// not a folder, and replacing an existing file needs `overwrite`. Reports INVALID_ARGUMENT at
// /path or /overwrite.
void requireWritableAgentOutput(const std::filesystem::path &target, bool overwrite);

// Callers own checkpoint policy and the host owns snapshots.
class AgentCheckpointFinalizer {
  public:
    explicit AgentCheckpointFinalizer(IAgentHost &host) : m_host(host) {}
    void commit(const std::string &summary) { m_host.commitCheckpoint(summary); }
    void discard() { m_host.discardCheckpoint(); }
    void interrupt(const std::string &summary) {
        commit(summary.empty() ? "interrupted" : "interrupted: " + summary);
    }

  private:
    IAgentHost &m_host;
};

std::unique_ptr<IAgentCallTask> completedAgentCallTask(AgentToolResult result);

AgentToolResult executeCircuitReadTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeComponentReadTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeCircuitSwitchGraphTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeComponentTypesTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeLibrarySearchTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeLibraryCreateTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeCircuitEditTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeMeasurePortTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeNetworkAnalyzerSweepTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeDataFileReadTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeTestFlowRunTool(AgentApi &api, const AgentCall &call);
std::unique_ptr<IAgentCallTask> startTestFlowRunTask(AgentApi &api, const AgentCall &call);
AgentToolResult executeReceiverMeasureTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeProjectSaveTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeProjectLoadTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeRequirementsGetTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeRequirementsEditTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeBudgetGetTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeBudgetCascadeTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeBudgetMismatchTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeBudgetEditTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeFrequencyPlanTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeFrequencyPlanEditTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeFrequencyPlanExportTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeFilterSynthesisTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeFilterSynthesisExportTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executePfbFilterDesignTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executePfbExportCoefficientsTool(const AgentApi &api, const AgentCall &call);
AgentToolResult executeDesignReportExportTool(const AgentApi &api, const AgentCall &call);

AgentError agentParamError(const ParamWriteResult &result, int op_index);

IComponentEngine *findById(const CircuitRuntime &runtime, int component_id);
AgentToolResult staleCircuitEpochError(std::uint64_t epoch, const std::string &cause,
                                       const std::vector<std::string> &undone,
                                       std::uint64_t sent_epoch);
AgentToolResult staleMeasurementEpochError(std::uint64_t epoch, const std::string &cause,
                                           const std::vector<std::string> &undone);
// The epoch every edit or measurement call carries. Judged before any other argument, so a stale
// call reports STALE_EPOCH even when its other arguments are also invalid.
std::uint64_t requiredEpoch(const nlohmann::ordered_json &arguments);

// A measured output endpoint: a live component, its output port index, and its graph pin.
// Named AgentOutputEndpoint to avoid clashing with the protocol's AgentEndpoint record.
struct AgentOutputEndpoint {
    IComponentEngine *component = nullptr;
    int port = -1;
    int pin = -1;
};
AgentOutputEndpoint resolveOutputEndpoint(const AgentApiContext &context,
                                          const nlohmann::ordered_json &value,
                                          std::string_view path);
