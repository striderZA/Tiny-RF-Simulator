#include "design_dependencies.h"

#include "component_library.h"
#include "component_params.h"
#include "flow_author.h"
#include "flow_runner.h"
#include "rf_budget.h"
#include "sha256.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string_view>
#include <utility>

namespace design_report {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;

std::string stringField(const Json &object, std::string_view key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

bool samePath(const fs::path &a, const fs::path &b) {
    if (a.empty() || b.empty())
        return a.empty() && b.empty();
    std::error_code ec;
    const auto absolute_a = fs::absolute(a, ec).lexically_normal();
    if (ec)
        return false;
    const auto absolute_b = fs::absolute(b, ec).lexically_normal();
    return !ec && absolute_a == absolute_b;
}

class Inventory {
  public:
    explicit Inventory(fs::path root) : m_root(std::move(root)) {}

    void warn(std::string text) { m_warnings.insert(std::move(text)); }

    Json add(std::string_view role, const fs::path &path, const fs::path *read_root = nullptr,
             bool parse = false, std::string_view expected_hash = {},
             const FlowSpec *loaded_flow = nullptr) {
        std::error_code ec;
        const auto absolute = fs::absolute(path, ec);
        const auto canonical = ec ? path : fs::weakly_canonical(absolute, ec);
        const bool inside = !m_root.empty() && !ec && pathWithinRoot(m_root, canonical);
        const auto relative = absolute.lexically_normal().lexically_relative(m_root);
        const bool has_relative_name = !relative.empty() && *relative.begin() != "..";
        const auto location =
            inside ? (has_relative_name ? relative : canonical.lexically_relative(m_root))
                         .generic_string()
                   : (absolute.empty() ? path : absolute).generic_string();
        auto [it, inserted] = m_files.try_emplace({std::string(role), location});
        auto &entry = it->second;
        const bool may_read =
            !read_root || (!read_root->empty() && !ec && pathWithinRoot(*read_root, canonical));
        if (!inserted && !parse &&
            (!may_read || entry.value("status", "") != "outside_root_not_read"))
            return {};
        entry = {{"role", role}, {"path", location}, {"out_of_root", !inside}};
        if (!inside)
            warn("Out of project root: " + location);
        if (!may_read) {
            entry["status"] = "outside_root_not_read";
            warn("Dependency path is outside its allowed directory: " + location);
            return {};
        }
        ec.clear();
        const auto status = fs::status(path, ec);
        if (!fs::exists(status)) {
            entry["status"] = "missing";
            warn("Missing " + std::string(role) + ": " + location);
            return {};
        }
        const auto size = fs::is_regular_file(status) ? fs::file_size(path, ec) : 0;
        if (ec || !fs::is_regular_file(status) || size > 256ULL * 1024 * 1024) {
            entry["status"] = "unreadable";
            warn("Cannot hash " + std::string(role) + ": " + location);
            return {};
        }
        std::ifstream stream(path, std::ios::binary);
        if (!stream) {
            entry["status"] = "unreadable";
            warn("Cannot read " + std::string(role) + ": " + location);
            return {};
        }
        std::string bytes(static_cast<std::size_t>(size), '\0');
        if (!stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
            stream.peek() != std::char_traits<char>::eof() || stream.bad()) {
            entry["status"] = "unreadable";
            warn("Cannot hash " + std::string(role) + ": " + location);
            return {};
        }
        entry["status"] = "hashed";
        entry["sha256"] = simulator::sha256::hex(bytes);
        if (!expected_hash.empty() && entry.at("sha256") != expected_hash)
            warn("Project part hash differs from the saved project: " + location);
        if (role == "test flow") {
            const auto loaded = LoadFlowFile(path.string());
            if (!loaded.ok)
                warn("Cannot load test flow " + location + ": " + loaded.error.message);
            else if (loaded_flow &&
                     buildFlowDocument(*loaded_flow) != buildFlowDocument(loaded.spec))
                warn("Test flow changed on disk: " + location + ". Reopen and rerun it.");
        }
        if (!parse)
            return {};
        auto json = Json::parse(bytes, nullptr, false);
        if (!json.is_object()) {
            warn("Cannot read JSON structure of " + location);
            return {};
        }
        return json;
    }

    void persistedPath(std::string_view role, const fs::path &base, const fs::path &reference) {
        if (reference.is_absolute())
            warn("Absolute " + std::string(role) +
                 " reference will not relocate: " + reference.generic_string());
        add(role, base / reference, &base);
    }

    void parameters(const Json &params, const fs::path *read_root = nullptr) {
        for (const auto *key : kPathParameterKeys) {
            const auto value = stringField(params, key);
            if (value.empty())
                continue;
            if (read_root)
                persistedPath("component data", *read_root, value);
            else
                add("component data", fs::path(value));
        }
    }

    Json finish(std::string_view version, std::string_view revision, std::string_view environment) {
        auto files = Json::array();
        for (auto &[key, entry] : m_files)
            files.push_back(std::move(entry));
        return {{"format", "rf-simulator-design-dependencies"},
                {"version", 1},
                {"app",
                 {{"version", version}, {"git_revision", revision}, {"environment", environment}}},
                {"files", std::move(files)},
                {"warnings", m_warnings}};
    }

  private:
    fs::path m_root;
    std::map<std::pair<std::string, std::string>, Json> m_files;
    std::set<const ComponentDefinition *> m_seen_definitions;
    std::set<std::string> m_warnings;
};
} // namespace
} // namespace design_report
