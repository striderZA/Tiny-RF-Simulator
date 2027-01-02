#include "agent_args.h"
#include "agent_tools.h"
#include "agent_value_reader.h"

#include <filesystem>
#include <string>
#include <system_error>

namespace {

using OrderedJson = nlohmann::ordered_json;
namespace fs = std::filesystem;

AgentToolResult internalError(const AgentApi &api, std::string message) {
    return agentErrorResult(AgentError{AgentErrorCode::Internal, std::move(message)}, api.epoch());
}

} // namespace

AgentToolResult executeDesignReportExportTool(const AgentApi &api, const AgentCall &call) {
    AgentArgs args{call.arguments, {"path", "overwrite"}};
    const bool overwrite = args.optionalBool("overwrite", false);
    const auto path_value = call.arguments.find("path");
    if (path_value == call.arguments.end())
        invalidAgentArgument("/path", "required field is missing");
    const fs::path target =
        agentOutputPath(agent_values::string(*path_value, "/path"), ".html",
                        "give the full path, such as C:/Reports/design-report.html");

    fs::path csv_path = target;
    csv_path.replace_extension(".csv");
    fs::path dependencies_path = target;
    dependencies_path.replace_extension(".dependencies.json");
    requireWritableAgentOutput(target, overwrite);
    requireWritableAgentOutput(csv_path, overwrite);
    requireWritableAgentOutput(dependencies_path, overwrite);

    std::string error;
    if (!api.m_context.host.exportDesignReport(target.string(), error)) {
        return internalError(api, error.empty() ? "could not write the design report" : error);
    }
    AgentToolResult result;
    result.structured = {{"epoch", api.epoch()},
                         {"path", target.string()},
                         {"csv_path", csv_path.string()},
                         {"dependencies_path", dependencies_path.string()}};
    return result;
}
