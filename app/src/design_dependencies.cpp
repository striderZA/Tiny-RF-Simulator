#include "design_dependencies.h"

#include "component_library.h"
#include "component_params.h"
#include "dsa_project_assets.h"
#include "extension_manifest.h"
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
    Inventory(fs::path root, const std::vector<const ExtensionManifest *> &data_packs)
        : m_root(std::move(root)), m_data_packs(data_packs) {}

    void warn(std::string text) { m_warnings.insert(std::move(text)); }

    void checkDigest(Json &entry, std::string_view expected_hash) {
        if (expected_hash.empty() || !entry.contains("sha256") ||
            entry.at("sha256") == expected_hash)
            return;
        const auto path = entry.at("path").get<std::string>();
        if (entry.at("role") == "component data") {
            entry["loaded_sha256"] = expected_hash;
            warn("Component data changed on disk: " + path +
                 ". Reopen the project and rerun the flow.");
        } else {
            warn("Project part hash differs from the saved project: " + path);
        }
    }

    Json add(std::string_view role, const fs::path &path, const fs::path *read_root = nullptr,
             bool parse = false, std::string_view expected_hash = {},
             const FlowSpec *loaded_flow = nullptr, std::string *verified_bytes = nullptr) {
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
            (!may_read || entry.value("status", "") != "outside_root_not_read")) {
            checkDigest(entry, expected_hash);
            return {};
        }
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
        const auto limit = role == "DSA asset part" ? 512ULL : 256ULL;
        if (ec || !fs::is_regular_file(status) || size > limit * 1024 * 1024) {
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
        checkDigest(entry, expected_hash);
        if (verified_bytes && entry.at("sha256") == expected_hash)
            *verified_bytes = std::move(bytes);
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

    void loadedFiles(const Json &files) {
        for (const auto &[path, digest] : files.items())
            add("component data", path, nullptr, false, digest.get_ref<const std::string &>());
    }

    void dsa(const Json &params, std::string_view scope, std::string_view graph,
             std::size_t component_index) {
        const auto states = params.find("measured_states");
        const auto code = params.find("code");
        if (states == params.end() || !states->is_array() || code == params.end() ||
            !code->is_number_integer())
            return;
        Json entry = {{"scope", scope},
                      {"graph", graph},
                      {"component_index", component_index},
                      {"selected_code", *code},
                      {"selected_asset", nullptr},
                      {"status", "unmapped"},
                      {"states", *states}};
        for (const auto &row : *states) {
            const auto state_code = row.find("code");
            const auto asset = stringField(row, "asset");
            if (state_code != row.end() && *state_code == *code && !asset.empty()) {
                entry["selected_asset"] = asset;
                entry["status"] = "resolved";
                break;
            }
        }
        m_dsa.push_back(std::move(entry));
    }

    void dsaParts(const Json &doc, const fs::path &parts) {
        const auto index = doc.find("dsa_asset_parts");
        if (index == doc.end() || !index->is_object())
            return;
        for (const auto &[id, digest] : index->items()) {
            if (id.size() != 64 || id.find_first_not_of("0123456789abcdef") != id.npos ||
                !digest.is_string()) {
                warn("Invalid measured DSA asset part reference.");
                continue;
            }
            std::string encoded;
            add("DSA asset part", parts / ("dsa-" + id + ".json"), &parts, false,
                digest.get_ref<const std::string &>(), nullptr, &encoded);
            if (encoded.empty())
                continue;
            try {
                if (simulator::sha256::hex(dsa_project::decode(encoded)) == id) {
                    m_verified_dsa_parts.insert(id);
                    continue;
                }
            } catch (const std::runtime_error &) {
                // The encoded part can hash correctly but still fail decoding.
            }
            warn("Invalid measured DSA payload identity: " + id);
        }
    }

    void graph(const Json &graph, std::string_view id = {}) {
        if (const auto components = graph.find("components");
            components != graph.end() && components->is_array()) {
            std::size_t index = 0;
            for (const auto &component : *components) {
                if (const auto params = component.find("params"); params != component.end()) {
                    parameters(*params, &m_root);
                    if (stringField(component, "type") == "DigitalStepAttenuator")
                        dsa(*params, "saved", id, index);
                }
                ++index;
            }
        }
    }

    void document(const Json &doc, const ComponentLibrary &library, bool include_graphs,
                  bool include_budget) {
        graph(doc);
        if (include_graphs) {
            if (const auto graphs = doc.find("graphs"); graphs != doc.end() && graphs->is_array())
                for (const auto &entry : *graphs)
                    if (const auto state = entry.find("state"); state != entry.end())
                        graph(*state, stringField(entry, "id"));
        }
        if (include_budget) {
            if (const auto section = doc.find("rf_budget"); section != doc.end())
                budget(rfBudgetFromJson(*section), library);
        }
    }

    Json part(const Json &reference) {
        const auto file = stringField(reference, "file");
        if (file.empty()) {
            warn("The saved project has an invalid part reference.");
            return {};
        }
        const auto hash = stringField(reference, "sha256");
        if (hash.empty())
            warn("No project part hash is declared for " + file);
        return add("project part", m_root / fs::path(file), &m_root, true, hash);
    }

    void budget(const RfBudget &budget, const ComponentLibrary &library) {
        for (const auto &stage : budget.stages) {
            if (stage.source != RfBudgetStageSource::Library)
                continue;
            const auto matches = library.highestRankedMatches(stage.type, stage.part_number);
            if (matches.empty()) {
                warn("Missing component definition: " + stage.part_number + " (" + stage.type +
                     ")");
                continue;
            }
            if (matches.size() > 1)
                warn("Ambiguous component definition: " + stage.part_number + " (" + stage.type +
                     ")");
            for (const auto *definition : matches) {
                if (!m_seen_definitions.insert(definition).second)
                    continue;
                const fs::path source(definition->source_path);
                if (definition->source == DefinitionSource::Extension) {
                    for (const auto *pack : m_data_packs) {
                        for (const auto &root : pack->library_roots) {
                            if (pathWithinRoot(root, source)) {
                                add("data pack manifest", pack->manifest_path);
                                break;
                            }
                        }
                    }
                }
                const auto disk = add("component definition", source, nullptr, true);
                const auto base = source.parent_path();
                parameters(definition->parameters, &base);
                auto cached_files = Json::array();
                for (const auto &file : definition->data_files) {
                    cached_files.push_back({{"type", file.type}, {"path", file.path}});
                    if (!file.path.empty())
                        persistedPath("component data", base, file.path);
                }
                if (disk.is_null())
                    continue;
                const auto params = disk.find("parameters");
                const auto files = disk.find("data_files");
                if (stringField(disk, "type") != definition->type ||
                    stringField(disk, "part_number") != definition->part_number ||
                    params == disk.end() || *params != definition->parameters ||
                    (files == disk.end() ? !cached_files.empty() : *files != cached_files))
                    warn("Component definition changed on disk: " + source.filename().string() +
                         ". Refresh the Component Library and reevaluate.");
                if (params != disk.end())
                    parameters(*params, &base);
                if (files != disk.end() && files->is_array()) {
                    for (const auto &file : *files) {
                        const auto reference = stringField(file, "path");
                        if (!reference.empty())
                            persistedPath("component data", base, reference);
                    }
                }
            }
        }
    }

    Json finish(std::string_view version, std::string_view revision, std::string_view environment) {
        for (auto &state : m_dsa) {
            if (state.at("scope") == "saved" && state.at("status") == "resolved" &&
                !m_verified_dsa_parts.contains(
                    state.at("selected_asset").get_ref<const std::string &>()))
                state["status"] = "unavailable";
        }
        auto files = Json::array();
        for (auto &[key, entry] : m_files)
            files.push_back(std::move(entry));
        return {{"format", "rf-simulator-design-dependencies"},
                {"version", 1},
                {"app",
                 {{"version", version}, {"git_revision", revision}, {"environment", environment}}},
                {"files", std::move(files)},
                {"measured_dsa", std::move(m_dsa)},
                {"warnings", m_warnings}};
    }

  private:
    fs::path m_root;
    const std::vector<const ExtensionManifest *> &m_data_packs;
    std::map<std::pair<std::string, std::string>, Json> m_files;
    std::set<const ComponentDefinition *> m_seen_definitions;
    Json m_dsa = Json::array();
    std::set<std::string> m_verified_dsa_parts;
    std::set<std::string> m_warnings;
};
} // namespace

nlohmann::json collectDependencies(
    const std::string &project_path, bool dirty, const std::string &selected_flow, bool flow_draft,
    const FlowSpec *loaded_flow, const nlohmann::json &live_components, const RfBudget &live_budget,
    const ComponentLibrary &library, const std::vector<const ExtensionManifest *> &data_packs,
    std::string_view version, std::string_view revision, std::string_view environment) {
    std::error_code ec;
    const auto project = project_path.empty() ? fs::path{} : fs::absolute(project_path, ec);
    auto root = project.empty() ? fs::path{} : fs::weakly_canonical(project.parent_path(), ec);
    Inventory inventory(root, data_packs);
    if (!selected_flow.empty())
        inventory.add("test flow", selected_flow, nullptr, false, {}, loaded_flow);
    if (project.empty()) {
        inventory.warn("No saved project. Save the project before handing off the design.");
    } else {
        const auto saved = inventory.add("project", project, nullptr, true);
        if (stringField(saved, "format") == "rf-simulator-project") {
            const fs::path parts = project.string() + ".parts";
            const auto ownership =
                inventory.add("project part", parts / "ownership.json", &root, true);
            if (!ownership.is_null() &&
                stringField(ownership, "project_id") != stringField(saved, "project_id"))
                inventory.warn("The project and its parts directory declare different owners.");
            if (fs::exists(parts / "journal.json", ec))
                inventory.warn("The project has an interrupted save journal. Reopen and repair it "
                               "before sharing.");
            for (const auto *key :
                 {"document", "receiver_requirements", "rf_budget", "frequency_plan"}) {
                const auto part = saved.find(key);
                if (part == saved.end()) {
                    if (std::string_view(key) == "document")
                        inventory.warn("The saved project has no document part.");
                    continue;
                }
                const auto content = inventory.part(*part);
                if (std::string_view(key) == "document") {
                    inventory.document(content, library, !saved.contains("graphs"),
                                       !saved.contains("rf_budget"));
                    inventory.dsaParts(content, parts);
                } else if (std::string_view(key) == "rf_budget") {
                    if (const auto payload = content.find("payload"); payload != content.end())
                        inventory.budget(rfBudgetFromJson(*payload), library);
                }
            }
            if (const auto graphs = saved.find("graphs"); graphs != saved.end())
                for (const auto &graph : *graphs)
                    inventory.graph(inventory.part(graph), stringField(graph, "id"));
        } else {
            inventory.document(saved, library, true, true);
        }
        fs::path saved_flow;
        if (const auto flows = saved.find("flows"); flows != saved.end()) {
            for (const auto &flow : *flows) {
                const auto file = stringField(flow, "file");
                if (file.empty()) {
                    inventory.warn("The saved project has an invalid flow reference.");
                    continue;
                }
                const fs::path reference(file);
                saved_flow = root / reference;
                if (reference.is_absolute())
                    inventory.warn("Absolute test flow reference will not relocate: " +
                                   reference.generic_string());
                if (!samePath(saved_flow, selected_flow))
                    inventory.add("test flow", saved_flow, &root);
            }
        }
        if (!selected_flow.empty() && !samePath(saved_flow, selected_flow))
            inventory.warn(
                "The selected flow is not the saved project reference. Save the project again.");
    }
    if (dirty && !project.empty())
        inventory.warn("Unsaved project edits are not represented by the saved project hash.");
    if (flow_draft)
        inventory.warn("Unsaved flow edits are not represented by a flow file hash.");
    std::size_t index = 0;
    for (const auto &component : live_components) {
        inventory.parameters(component.at("params"));
        inventory.loadedFiles(component.at("loaded_files"));
        inventory.dsa(component.at("params"), "live", {}, index++);
    }
    inventory.budget(live_budget, library);
    return inventory.finish(version, revision, environment);
}
} // namespace design_report
