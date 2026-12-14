#pragma once

#include "agent_api.h"
#include "component_params.h"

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
AgentToolResult executeBudgetEditTool(const AgentApi &api, const AgentCall &call);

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
struct AgentEndpoint {
    IComponentEngine *component = nullptr;
    int port = -1;
    int pin = -1;
};
AgentEndpoint resolveOutputEndpoint(const AgentApiContext &context,
                                    const nlohmann::ordered_json &value, std::string_view path);
