#include "agent_tools.h"

#include "agent_args.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>

namespace {

namespace fs = std::filesystem;

[[noreturn]] void invalidOutput(std::string path, std::string message, std::string hint) {
    AgentError error{AgentErrorCode::InvalidArgument, std::move(message), std::move(hint)};
    error.details = {{"path", std::move(path)}};
    throw AgentArgumentError(std::move(error));
}

} // namespace

std::filesystem::path agentOutputPath(const std::string &text, const std::string &extension,
                                      const std::string &hint) {
    if (std::any_of(text.begin(), text.end(),
                    [](char c) { return static_cast<unsigned char>(c) < 0x20; }))
        invalidOutput("/path", "the path contains a byte below 0x20", hint);
    const fs::path path(text);
    if (text.empty() || !isAbsoluteAgentPath(path))
        invalidOutput("/path", "expected an absolute path to a " + extension + " file", hint);
#ifdef _WIN32
    if (path.relative_path().string().find(':') != std::string::npos)
        invalidOutput("/path", "the path must not contain ':' after its root name", hint);
#elif defined(__ftl_windows__)
    if (path.string().find(':', 2) != std::string::npos)
        invalidOutput("/path", "the path must not contain ':' after its root name", hint);
#endif
    std::string found = path.extension().string();
    std::transform(found.begin(), found.end(), found.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (found != extension)
        invalidOutput("/path", "expected a " + extension + " file", hint);
    return path.lexically_normal();
}

void requireWritableAgentOutput(const std::filesystem::path &target, bool overwrite) {
    std::error_code ec;
    if (!fs::is_directory(target.parent_path(), ec))
        invalidOutput("/path", "the folder does not exist",
                      "create the folder or choose another path");
    if (fs::is_directory(target, ec))
        invalidOutput("/path", "the path is a folder",
                      "give a file name ending in " + target.extension().string());
    const bool exists = fs::exists(target, ec);
    if (exists && !overwrite)
        invalidOutput("/overwrite", "a file already exists at this path",
                      "pass overwrite true to replace it, or choose another path");
}
