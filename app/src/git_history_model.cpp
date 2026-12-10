#include "git_history_model.h"

#include <cstdio>

#include "component_guid.h"
#include "git_status.h"
#include "project_format.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace simulator::git_history {

using nlohmann::json;

namespace {

// The largest index gap positional matching may bridge, so a component whose
// bucket neighbours are all gone does not pair across the whole array.
constexpr int kPositionalDistanceLimit = 2;

struct ParsedComponent {
    std::string type;      // project type string
    nlohmann::json params; // serialized params object, already validated as an object
    // The stable component identity the file carried (TRS-69), or empty.
    std::string guid;
    // Grid position ("pos": {x, y}); has_pos is false when either coordinate
    // is absent or not a number, so a pos-less component never pairs as moved.
    bool has_pos = false;
    float pos_x = 0.0f;
    float pos_y = 0.0f;
};

struct ParsedLink {
    // Canonicalized: the smaller component index holds `from`, so a link drawn
    // either way compares equal. `reversed` records the stored orientation.
    int from = -1;
    int from_port = -1;
    int to = -1;
    int to_port = -1;
    bool reversed = false;
};

struct ParsedGraph {
    std::string name;
    std::vector<ParsedComponent> components;
    std::vector<ParsedLink> links;
};

json parseJson(const std::string &text, bool &ok) {
    ok = false;
    try {
        const json root = json::parse(text);
        if (!root.is_object())
            return json::object();
        ok = true;
        return root;
    } catch (const json::exception &) {
        return json::object();
    }
}

// Reads one graph payload. Accepts both shapes: v1 (components/links at the
// root) and v2 (a records entry whose `state` carries them). A graph payload
// with non-array components is skipped, not fatal.
ParsedGraph parseGraph(const std::string &name, const json &payload) {
    ParsedGraph graph;
    graph.name = name;
    if (!payload.is_object())
        return graph;
    const json *components = nullptr;
    const json *links = nullptr;
    if (payload.contains("state") && payload["state"].is_object()) {
        const json &state = payload["state"];
        if (state.contains("components") && state["components"].is_array())
            components = &state["components"];
        if (state.contains("links") && state["links"].is_array())
            links = &state["links"];
    } else {
        if (payload.contains("components") && payload["components"].is_array())
            components = &payload["components"];
        if (payload.contains("links") && payload["links"].is_array())
            links = &payload["links"];
    }
    if (components != nullptr) {
        for (const json &entry : *components) {
            if (!entry.is_object() || !entry.contains("type") || !entry["type"].is_string())
                continue;
            ParsedComponent component;
            component.type = entry["type"].get<std::string>();
            // The stable identity only when the file carried a usable string
            // (TRS-69); anything else reads as GUID-less and the heuristic
            // decides.
            if (entry.contains("guid") && entry["guid"].is_string()) {
                const std::string file_guid = entry["guid"].get<std::string>();
                if (simulator::component_guid::isStable(file_guid))
                    component.guid = file_guid;
            }
            if (entry.contains("params") && entry["params"].is_object())
                component.params = entry["params"];
            // The grid position is optional metadata: the serializer restores
            // it best effort, so the diff treats a missing or non-numeric
            // coordinate as "no position" rather than a move.
            if (entry.contains("pos") && entry["pos"].is_object()) {
                const json &pos = entry["pos"];
                if (pos.contains("x") && pos["x"].is_number() && pos.contains("y") &&
                    pos["y"].is_number()) {
                    component.has_pos = true;
                    component.pos_x = pos["x"].get<float>();
                    component.pos_y = pos["y"].get<float>();
                }
            }
            graph.components.push_back(std::move(component));
        }
    }
    if (links != nullptr) {
        for (const json &entry : *links) {
            if (!entry.is_object())
                continue;
            ParsedLink link;
            link.from = entry.value("from", -1);
            link.from_port = entry.value("from_port", -1);
            link.to = entry.value("to", -1);
            link.to_port = entry.value("to_port", -1);
            if (link.to < link.from || (link.to == link.from && link.to_port < link.from_port)) {
                std::swap(link.from, link.to);
                std::swap(link.from_port, link.to_port);
                link.reversed = true;
            }
            graph.links.push_back(link);
        }
    }
    return graph;
}

// Walks a parsed project root into graph payloads, in file order. v1 yields one
// implicit "Main"; v2 yields every record's `state`.
std::vector<ParsedGraph> parseGraphs(const json &root) {
    std::vector<ParsedGraph> graphs;
    if (root.contains("graphs") && root["graphs"].is_array()) {
        for (const json &entry : root["graphs"]) {
            if (!entry.is_object() || !entry.contains("name") || !entry["name"].is_string())
                continue;
            graphs.push_back(parseGraph(entry["name"].get<std::string>(), entry));
        }
    } else {
        graphs.push_back(parseGraph("Main", root));
    }
    return graphs;
}

std::string componentLabel(const std::string &type, int index) {
    std::ostringstream label;
    label << type << ' ' << index;
    return label.str();
}

std::string paramScalar(const json &value) {
    if (value.is_string())
        return value.get<std::string>();
    if (value.is_boolean())
        return value.get<bool>() ? "true" : "false";
    if (value.is_number_integer() || value.is_number_unsigned())
        return value.dump();
    if (value.is_number_float())
        return value.dump();
    if (value.is_null())
        return "null";
    return value.is_array() ? "[array]" : "[object]";
}

// Heuristic matching, in the order the UI documents: exact serialized
// parameters first, then positional nearest-neighbour inside a same-type
// bucket.
struct MatchResult {
    std::map<int, int> pairs; // old index -> new index
    std::vector<bool> old_matched;
    std::vector<bool> new_matched;
};

MatchResult matchComponents(const std::vector<ParsedComponent> &old_components,
                            const std::vector<ParsedComponent> &new_components) {
    MatchResult result;
    result.old_matched.assign(old_components.size(), false);
    result.new_matched.assign(new_components.size(), false);

    // Tier 0: the stable file identity pairs exactly, before any heuristic
    // (TRS-69). A GUID present on one side only never matches this tier, and
    // a duplicated GUID pairs once — the leftover copy falls to the heuristic.
    std::map<std::string, int> new_by_guid;
    for (std::size_t j = 0; j < new_components.size(); ++j)
        if (!new_components[j].guid.empty())
            new_by_guid.emplace(new_components[j].guid, static_cast<int>(j));
    for (std::size_t i = 0; i < old_components.size(); ++i) {
        if (old_components[i].guid.empty())
            continue;
        const auto found = new_by_guid.find(old_components[i].guid);
        if (found == new_by_guid.end() || result.new_matched[found->second])
            continue;
        result.pairs[static_cast<int>(i)] = found->second;
        result.old_matched[i] = true;
        result.new_matched[found->second] = true;
    }

    // Same-type buckets keep the heuristic inside one kind of part.
    std::map<std::string, std::vector<int>> old_buckets;
    std::map<std::string, std::vector<int>> new_buckets;
    for (std::size_t i = 0; i < old_components.size(); ++i)
        old_buckets[old_components[i].type].push_back(static_cast<int>(i));
    for (std::size_t j = 0; j < new_components.size(); ++j)
        new_buckets[new_components[j].type].push_back(static_cast<int>(j));

    for (const auto &[type, old_indices] : old_buckets) {
        const auto new_bucket = new_buckets.find(type);
        if (new_bucket == new_buckets.end())
            continue;

        // Two records that both carry GUIDs and carry different ones are
        // different components by identity (TRS-69): the parameter and
        // position tiers must not pair them, so a removed-and-re-added twin
        // reads as a real removal and addition.
        const auto identity_conflict = [&](const ParsedComponent &o, const ParsedComponent &n) {
            return !o.guid.empty() && !n.guid.empty() && o.guid != n.guid;
        };

        // Tier 1: exact serialized-parameter matches pair first (each side at
        // most once, taken in file order).
        for (const int i : old_indices) {
            if (result.old_matched[i])
                continue;
            for (const int j : new_bucket->second) {
                if (result.new_matched[j])
                    continue;
                if (!identity_conflict(old_components[i], new_components[j]) &&
                    old_components[i].params == new_components[j].params) {
                    result.pairs[i] = j;
                    result.old_matched[i] = true;
                    result.new_matched[j] = true;
                    break;
                }
            }
        }

        // Tier 3: remaining pairs fall back to positional nearest-neighbour
        // matching inside the same-type bucket, so a component with all-new
        // parameters still pairs with its slot neighbour instead of reading as
        // removed-and-added. Pairs beyond the index gap report as real
        // additions and removals.
        while (true) {
            int best_old = -1;
            int best_new = -1;
            int best_distance = 0;
            for (const int i : old_indices) {
                if (result.old_matched[i])
                    continue;
                for (const int j : new_bucket->second) {
                    if (result.new_matched[j])
                        continue;
                    if (identity_conflict(old_components[i], new_components[j]))
                        continue;
                    const int distance = std::abs(i - j);
                    if (best_old < 0 || distance < best_distance) {
                        best_distance = distance;
                        best_old = i;
                        best_new = j;
                    }
                }
            }
            if (best_old < 0 || best_distance > kPositionalDistanceLimit)
                break;
            result.pairs[best_old] = best_new;
            result.old_matched[best_old] = true;
            result.new_matched[best_new] = true;
        }
    }
    return result;
}

} // namespace

// Overlay-seam adapters (TRS-68): thin conversions between the internal parsed
// shapes and the public Parsed*Data structures. They add no logic.
namespace {

ParsedComponentData toPublic(const ParsedComponent &c) {
    ParsedComponentData out;
    out.type = c.type;
    out.params = c.params;
    out.guid = c.guid;
    out.has_pos = c.has_pos;
    out.pos_x = c.pos_x;
    out.pos_y = c.pos_y;
    return out;
}

ParsedLinkData toPublic(const ParsedLink &l) {
    ParsedLinkData out;
    out.from = l.from;
    out.from_port = l.from_port;
    out.to = l.to;
    out.to_port = l.to_port;
    out.reversed = l.reversed;
    return out;
}

ParsedGraphData toPublic(const ParsedGraph &g) {
    ParsedGraphData out;
    out.name = g.name;
    out.components.reserve(g.components.size());
    for (const ParsedComponent &c : g.components)
        out.components.push_back(toPublic(c));
    out.links.reserve(g.links.size());
    for (const ParsedLink &l : g.links)
        out.links.push_back(toPublic(l));
    return out;
}

} // namespace

// Key sets that changed in either direction, ordered.
std::vector<std::string> changedParamKeys(const json &old_params, const json &new_params) {
    std::set<std::string> keys;
    for (auto it = old_params.begin(); it != old_params.end(); ++it)
        keys.insert(it.key());
    for (auto it = new_params.begin(); it != new_params.end(); ++it)
        keys.insert(it.key());
    std::vector<std::string> changed;
    for (const std::string &key : keys) {
        const json old_value = old_params.contains(key) ? old_params[key] : json();
        const json new_value = new_params.contains(key) ? new_params[key] : json();
        if (old_value != new_value)
            changed.push_back(key);
    }
    return changed;
}

std::vector<ParsedGraphData> parseGraphsJson(const std::string &project_json) {
    bool ok = false;
    const json root = parseJson(project_json, ok);
    if (!ok)
        return {};
    std::vector<ParsedGraphData> out;
    for (const ParsedGraph &graph : parseGraphs(root))
        out.push_back(toPublic(graph));
    return out;
}

namespace {

// True when a manifest-declared part path would leave the project folder:
// absolute or rooted paths and any ".." component are refused before a
// fetch, so the worktree side can never read outside the container's
// directory (the store's containsParentTraversal discipline).
bool escapesProjectFolder(const std::string &relative) {
    if (relative.empty())
        return true;
    const std::filesystem::path path(relative);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory())
        return true;
    for (const auto &part : path)
        if (part == "..")
            return true;
    return false;
}

// Fetches one manifest-declared part after the containment check. On failure
// |failure| carries the refusal naming the part, and an escaping path never
// reaches |fetch|.
std::optional<std::string> fetchDeclaredPart(const std::string &file, const PartFetcher &fetch,
                                             ExpansionResult &failure) {
    if (escapesProjectFolder(file)) {
        failure = {false,
                   {},
                   DiffError::InvalidProjectJson,
                   "The part path '" + file + "' lies outside the project folder."};
        return std::nullopt;
    }
    std::optional<std::string> bytes = fetch(file);
    if (!bytes.has_value()) {
        failure = {false, {}, DiffError::BlobMissing, "The part '" + file + "' could not be read."};
        return std::nullopt;
    }
    return bytes;
}

} // namespace

ExpansionResult expandProjectText(const std::string &project_text, const PartFetcher &fetch) {
    bool ok = false;
    const json root = parseJson(project_text, ok);
    if (!ok)
        return {false, {}, DiffError::InvalidProjectJson, "The revision is not a project file."};
    // Legacy v1/v2 single file: no `format` key, nothing to fetch.
    if (!root.contains("format"))
        return {true, project_text, DiffError::None, {}};
    if (!root["format"].is_string() || root["format"] != kContainerFormat) {
        const std::string shown =
            root["format"].is_string() ? root["format"].get<std::string>() : "a non-string";
        return {false,
                {},
                DiffError::InvalidProjectJson,
                "The revision declares unknown project format '" + shown + "'."};
    }
    if (!root.contains("version") || !root["version"].is_number_integer())
        return {false,
                {},
                DiffError::InvalidProjectJson,
                "The revision declares no integer container version."};
    const int version = root["version"].get<int>();
    if (version < kContainerOldestReadableVersion || version > kContainerVersion)
        return {false,
                {},
                DiffError::InvalidProjectJson,
                "The revision's container version " + std::to_string(version) +
                    " is outside the readable range " +
                    std::to_string(kContainerOldestReadableVersion) + " through " +
                    std::to_string(kContainerVersion) + "."};

    // No graph index: a pre-split container (or an empty collection's save)
    // whose document part carries the whole payload, read as-is.
    if (!root.contains("graphs")) {
        if (!root.contains("document") || !root["document"].is_object() ||
            !root["document"].contains("file") || !root["document"]["file"].is_string())
            return {false,
                    {},
                    DiffError::InvalidProjectJson,
                    "The revision declares no graph index and no document part."};
        const std::string file = root["document"]["file"].get<std::string>();
        ExpansionResult failure;
        const std::optional<std::string> bytes = fetchDeclaredPart(file, fetch, failure);
        if (!bytes.has_value())
            return failure;
        bool document_ok = false;
        const json document = parseJson(*bytes, document_ok);
        if (!document_ok)
            return {false,
                    {},
                    DiffError::InvalidProjectJson,
                    "The part '" + file + "' is not a JSON object."};
        return {true, *bytes, DiffError::None, {}};
    }

    const json &graphs = root["graphs"];
    if (!graphs.is_array() || graphs.empty())
        return {false,
                {},
                DiffError::InvalidProjectJson,
                "The revision's graph index must be a non-empty array."};
    json assembled_graphs = json::array();
    std::set<std::string> seen_ids;
    for (std::size_t i = 0; i < graphs.size(); ++i) {
        const json &entry = graphs[i];
        if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
            !entry.contains("name") || !entry["name"].is_string() || !entry.contains("file") ||
            !entry["file"].is_string())
            return {false,
                    {},
                    DiffError::InvalidProjectJson,
                    "The revision's graph index entry " + std::to_string(i) +
                        " needs string 'id', 'name', and 'file' fields."};
        const std::string id = entry["id"].get<std::string>();
        if (!seen_ids.insert(id).second)
            return {false,
                    {},
                    DiffError::InvalidProjectJson,
                    "The revision's graph index declares duplicate graph id '" + id + "'."};
        const std::string file = entry["file"].get<std::string>();
        ExpansionResult failure;
        const std::optional<std::string> bytes = fetchDeclaredPart(file, fetch, failure);
        if (!bytes.has_value())
            return failure;
        bool part_ok = false;
        const json part = parseJson(*bytes, part_ok);
        if (!part_ok)
            return {false,
                    {},
                    DiffError::InvalidProjectJson,
                    "The part '" + file + "' is not a JSON object."};
        // The store's exact-match part header gate: a reader refuses a part
        // version it does not know instead of guessing at the payload.
        if (!part.contains("format") || !part["format"].is_string() ||
            part["format"] != kGraphPartFormat || !part.contains("version") ||
            !part["version"].is_number_integer() ||
            part["version"].get<int>() != kGraphPartVersion || !part.contains("id") ||
            !part["id"].is_string() || part["id"].get<std::string>() != id)
            return {false,
                    {},
                    DiffError::InvalidProjectJson,
                    "The part '" + file + "' does not declare the expected graph header."};
        json state = part;
        state.erase("format");
        state.erase("version");
        state.erase("id");
        assembled_graphs.push_back(
            {{"id", id}, {"name", entry["name"].get<std::string>()}, {"state", std::move(state)}});
    }
    // Only the graphs travel: nothing in this viewer reads the document or
    // section parts, so they are never fetched.
    json assembled = json::object();
    assembled["graphs"] = std::move(assembled_graphs);
    return {true, assembled.dump(2), DiffError::None, {}};
}

MatchResultData matchParsedComponents(const std::vector<ParsedComponentData> &old_components,
                                      const std::vector<ParsedComponentData> &new_components) {
    // Same layout: pairs map, two bool vectors. The internal matcher consumes
    // the public data directly (it reads only type/params), so there is exactly
    // one matching implementation.
    std::vector<ParsedComponent> old_in;
    old_in.reserve(old_components.size());
    for (const ParsedComponentData &c : old_components) {
        ParsedComponent p;
        p.type = c.type;
        p.params = c.params;
        p.guid = c.guid;
        p.has_pos = c.has_pos;
        p.pos_x = c.pos_x;
        p.pos_y = c.pos_y;
        old_in.push_back(std::move(p));
    }
    std::vector<ParsedComponent> new_in;
    new_in.reserve(new_components.size());
    for (const ParsedComponentData &c : new_components) {
        ParsedComponent p;
        p.type = c.type;
        p.params = c.params;
        p.guid = c.guid;
        p.has_pos = c.has_pos;
        p.pos_x = c.pos_x;
        p.pos_y = c.pos_y;
        new_in.push_back(std::move(p));
    }
    const MatchResult internal = matchComponents(old_in, new_in);
    MatchResultData out;
    out.pairs = internal.pairs;
    out.old_matched = internal.old_matched;
    out.new_matched = internal.new_matched;
    return out;
}

void GitHistoryModel::setProjectPath(const std::filesystem::path &project_path) {
    if (m_project_path == project_path)
        return;
    m_project_path = project_path;
    m_commits.clear();
    m_diff = HistoryDiff{};
    m_last_error = DiffErrorInfo{};
    // A moved project must re-prove its repository: a stale true would let
    // runDiff() skip the NotARepository guard, a stale false would pin the
    // not-a-repository warning after moving back into a real repository.
    m_repository_available = false;
    m_last_old_text.clear();
    m_last_new_text.clear();
}

bool GitHistoryModel::refreshCommits() {
    m_last_error = DiffErrorInfo{};
    const std::filesystem::path directory = m_project_path.parent_path();
    if (m_project_path.empty() || directory.empty()) {
        m_repository_available = false;
        m_last_error = {DiffError::NoProjectFile, "No project file is open."};
        return false;
    }
    // -n caps the list; --date=short keeps the commit line stable. The format
    // is tab-separated so a subject containing spaces still parses: one commit
    // per line, fields split on the first two tabs. The pathspec limits the
    // list to commits that touched the project file.
    const std::optional<std::string> output =
        runGit(directory,
               {"-c", "core.fsmonitor=false", "--no-optional-locks", "log", "--date=short",
                std::string("--pretty=format:%H") + "\x1F" + "%h" + "\x1F" + "%s", "-n",
                std::to_string(kMaxCommits), "--", "./" + m_project_path.filename().string()},
               kGitTimeout, kMaxGitOutputBytes);
    if (!output.has_value()) {
        // An unborn branch (a repository with no commits yet) fails `git log`
        // the same way as an unusable repository. Probe the work tree and HEAD
        // separately so the panel can distinguish "empty history" from "not a
        // repository".
        const auto inside = runGit(directory,
                                   {"-c", "core.fsmonitor=false", "--no-optional-locks",
                                    "rev-parse", "--is-inside-work-tree"},
                                   kGitTimeout, kMaxGitOutputBytes);
        if (!inside.has_value()) {
            m_repository_available = false;
            m_last_error = {DiffError::NotARepository,
                            "The project folder is not inside a Git repository."};
            return false;
        }
        const auto head = runGit(directory,
                                 {"-c", "core.fsmonitor=false", "--no-optional-locks", "rev-parse",
                                  "--verify", "-q", "HEAD"},
                                 kGitTimeout, kMaxGitOutputBytes);
        if (!head.has_value()) {
            // Unborn branch: available, zero commits.
            m_commits.clear();
            m_repository_available = true;
            return true;
        }
        m_repository_available = false;
        m_last_error = {DiffError::GitUnavailable, "Git could not list the history."};
        return false;
    }
    m_commits.clear();
    std::istringstream stream(*output);
    std::string line;
    while (std::getline(stream, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
        if (line.empty())
            continue;
        const std::size_t first = line.find('\x1F');
        const std::size_t second =
            first == std::string::npos ? std::string::npos : line.find('\x1F', first + 1);
        if (first == std::string::npos || second == std::string::npos)
            continue;
        HistoryCommit commit;
        commit.sha = line.substr(0, first);
        commit.short_sha = line.substr(first + 1, second - first - 1);
        commit.subject = line.substr(second + 1);
        m_commits.push_back(std::move(commit));
    }
    m_repository_available = true;
    return true;
}

bool GitHistoryModel::runDiff(const DiffRequest &request) {
    m_last_error = DiffErrorInfo{};
    const std::filesystem::path directory = m_project_path.parent_path();
    if (m_project_path.empty() || directory.empty()) {
        m_last_error = {DiffError::NoProjectFile, "No project file is open."};
        return false;
    }
    if (!m_repository_available) {
        m_last_error = {DiffError::NotARepository,
                        "The project folder is not inside a Git repository."};
        return false;
    }
    if (m_commits.empty()) {
        m_last_error = {DiffError::EmptyRevision, "The repository has no commits yet."};
        return false;
    }
    // Identical sides compare nothing, and a pair of worktree sides reads the
    // same file twice: both are refused instead of returning an empty diff.
    if (request.old_side == request.new_side &&
        (request.old_side == DiffSide::Worktree ||
         request.old_commit_index == request.new_commit_index)) {
        m_last_error = {DiffError::EmptyRevision, "Choose two different revisions to compare."};
        return false;
    }
    const std::string filename = m_project_path.filename().string();
    enum class Resolve { Ok, Missing, GitFailed };
    auto resolve = [&](DiffSide side, std::size_t index, std::string &label,
                       std::string &text) -> Resolve {
        if (side == DiffSide::Worktree) {
            label = "worktree";
            std::error_code ec;
            const std::filesystem::path file = m_project_path;
            if (!std::filesystem::is_regular_file(file, ec))
                return Resolve::Missing;
            std::ifstream input(file, std::ios::binary);
            if (!input.is_open())
                return Resolve::Missing;
            std::ostringstream buffer;
            buffer << input.rdbuf();
            text = buffer.str();
            return Resolve::Ok;
        }
        if (index >= m_commits.size())
            return Resolve::Missing;
        label = m_commits[index].short_sha;
        const auto shown = runGit(directory,
                                  {"-c", "core.fsmonitor=false", "--no-optional-locks", "show",
                                   m_commits[index].sha + ":./" + filename},
                                  kGitTimeout, kMaxGitOutputBytes);
        if (shown.has_value()) {
            text = *shown;
            return Resolve::Ok;
        }
        // A failed `git show` merges every failure mode. A revision that
        // answers `git log -1` but not `show sha:path` is a missing path; a
        // revision that answers neither means git or the repository is
        // unusable. One extra probe per failed side, never per commit.
        const auto probe = runGit(directory,
                                  {"-c", "core.fsmonitor=false", "--no-optional-locks", "log", "-1",
                                   m_commits[index].sha},
                                  kGitTimeout, kMaxGitOutputBytes);
        return probe.has_value() ? Resolve::Missing : Resolve::GitFailed;
    };
    std::string old_label;
    std::string new_label;
    std::string old_text;
    std::string new_text;
    const Resolve old_resolved =
        resolve(request.old_side, request.old_commit_index, old_label, old_text);
    const Resolve new_resolved =
        resolve(request.new_side, request.new_commit_index, new_label, new_text);
    auto report = [&](Resolve resolved, const std::string &label, bool is_old_side) {
        const std::string which = is_old_side ? "older side " + label : "newer side " + label;
        if (resolved == Resolve::GitFailed) {
            m_last_error = {DiffError::GitUnavailable,
                            "Git could not read revision " + label + "."};
        } else {
            m_last_error = {DiffError::BlobMissing, "The project file is not in " + which + "."};
        }
    };
    if (old_resolved != Resolve::Ok) {
        report(old_resolved, old_label, true);
        return false;
    }
    if (new_resolved != Resolve::Ok) {
        report(new_resolved, new_label, false);
        return false;
    }
    bool old_ok = false;
    bool new_ok = false;
    // Expand each side first: a container manifest is reassembled through
    // its declared graph parts — a commit side with one `git show` per part
    // (git already proved itself fetching the manifest, so a failed part
    // fetch is a missing part, not an unusable repository), the worktree
    // side with a read under the project folder. Legacy text passes through
    // byte-identical; expansion failures name the part and the side.
    const auto fetcher_for = [&](DiffSide side, std::size_t index) -> PartFetcher {
        if (side == DiffSide::Worktree) {
            const std::filesystem::path root = m_project_path.parent_path();
            return [root](const std::string &relative) -> std::optional<std::string> {
                std::ifstream input(root / relative, std::ios::binary);
                if (!input.is_open())
                    return std::nullopt;
                std::ostringstream buffer;
                buffer << input.rdbuf();
                return buffer.str();
            };
        }
        const std::string revision = m_commits[index].sha;
        return [directory, revision](const std::string &relative) -> std::optional<std::string> {
            return runGit(directory,
                          {"-c", "core.fsmonitor=false", "--no-optional-locks", "show",
                           revision + ":./" + relative},
                          kGitTimeout, kMaxGitOutputBytes);
        };
    };
    auto expand_side = [&](const std::string &text, DiffSide side, std::size_t index,
                           const std::string &label, bool is_old_side,
                           std::string &document) -> bool {
        const ExpansionResult result = expandProjectText(text, fetcher_for(side, index));
        if (result.ok) {
            document = std::move(result.document);
            return true;
        }
        const std::string which = is_old_side ? "older side " + label : "newer side " + label;
        m_last_error = {result.code, result.detail + " (" + which + ")"};
        return false;
    };
    std::string old_document;
    std::string new_document;
    if (!expand_side(old_text, request.old_side, request.old_commit_index, old_label, true,
                     old_document))
        return false;
    if (!expand_side(new_text, request.new_side, request.new_commit_index, new_label, false,
                     new_document))
        return false;
    const json old_root = parseJson(old_document, old_ok);
    const json new_root = parseJson(new_document, new_ok);
    if (!old_ok || !new_ok) {
        m_last_error = {DiffError::InvalidProjectJson, "A revision is not a project file."};
        return false;
    }
    HistoryDiff diff;
    diff.old_label = old_label;
    diff.new_label = new_label;
    if (request.old_side == DiffSide::Worktree || request.new_side == DiffSide::Worktree) {
        diff.note = "The worktree side reads the on-disk file; committed revisions are unchanged.";
    }
    diff.graphs = diffProjectJson(old_document, new_document);
    // The overlay reuses these expanded document texts; no second git fetch.
    m_last_old_text = std::move(old_document);
    m_last_new_text = std::move(new_document);
    m_diff = std::move(diff);
    return true;
}

std::vector<GraphDiff> diffProjectJson(const std::string &old_json, const std::string &new_json) {
    bool old_ok = false;
    bool new_ok = false;
    const json old_root = parseJson(old_json, old_ok);
    const json new_root = parseJson(new_json, new_ok);
    std::vector<GraphDiff> diffs;
    if (!old_ok || !new_ok)
        return diffs;
    const std::vector<ParsedGraph> old_graphs = parseGraphs(old_root);
    const std::vector<ParsedGraph> new_graphs = parseGraphs(new_root);

    // Graphs pair by name; a graph on one side only reports wholesale.
    std::map<std::string, std::size_t> new_by_name;
    for (std::size_t j = 0; j < new_graphs.size(); ++j)
        new_by_name[new_graphs[j].name] = j;
    std::set<std::string> seen;
    for (const ParsedGraph &old_graph : old_graphs) {
        seen.insert(old_graph.name);
        auto it = new_by_name.find(old_graph.name);
        if (it == new_by_name.end()) {
            GraphDiff removed;
            removed.name = old_graph.name;
            for (std::size_t i = 0; i < old_graph.components.size(); ++i)
                removed.removed_components.push_back(
                    {old_graph.components[i].type, static_cast<int>(i), {}});
            for (const ParsedLink &link : old_graph.links) {
                LinkChange change;
                change.from = {"", link.from, link.from_port};
                change.to = {"", link.to, link.to_port};
                change.reversed = link.reversed;
                removed.removed_links.push_back(change);
            }
            diffs.push_back(std::move(removed));
            continue;
        }
        const ParsedGraph &new_graph = new_graphs[it->second];
        const MatchResult match = matchComponents(old_graph.components, new_graph.components);
        GraphDiff diff;
        diff.name = old_graph.name;
        for (std::size_t j = 0; j < new_graph.components.size(); ++j) {
            if (match.new_matched[j])
                continue;
            ComponentAddRemove added;
            added.type = new_graph.components[j].type;
            added.index = static_cast<int>(j);
            for (auto key = new_graph.components[j].params.begin();
                 key != new_graph.components[j].params.end(); ++key)
                added.param_keys.push_back(key.key());
            diff.added_components.push_back(std::move(added));
        }
        for (std::size_t i = 0; i < old_graph.components.size(); ++i) {
            if (match.old_matched[i])
                continue;
            ComponentAddRemove removed;
            removed.type = old_graph.components[i].type;
            removed.index = static_cast<int>(i);
            for (auto key = old_graph.components[i].params.begin();
                 key != old_graph.components[i].params.end(); ++key)
                removed.param_keys.push_back(key.key());
            diff.removed_components.push_back(std::move(removed));
        }
        for (const auto &[old_index, new_index] : match.pairs) {
            const json &old_params = old_graph.components[old_index].params;
            const json &new_params = new_graph.components[new_index].params;
            std::vector<std::string> keys = changedParamKeys(old_params, new_params);
            if (keys.empty() && old_graph.components[old_index].has_pos &&
                new_graph.components[new_index].has_pos &&
                (old_graph.components[old_index].pos_x != new_graph.components[new_index].pos_x ||
                 old_graph.components[old_index].pos_y != new_graph.components[new_index].pos_y)) {
                // Identical parameters at a different grid position: one
                // "moved" row, not a parameter change. Both sides read grid
                // space, so a canvas pan never fires this comparison.
                ComponentMove moved;
                moved.type = old_graph.components[old_index].type;
                moved.old_index = static_cast<int>(old_index);
                moved.new_index = static_cast<int>(new_index);
                std::ostringstream old_pos;
                old_pos << paramScalar(old_graph.components[old_index].pos_x) << ", "
                        << paramScalar(old_graph.components[old_index].pos_y);
                std::ostringstream new_pos;
                new_pos << paramScalar(new_graph.components[new_index].pos_x) << ", "
                        << paramScalar(new_graph.components[new_index].pos_y);
                moved.old_pos = old_pos.str();
                moved.new_pos = new_pos.str();
                diff.moved_components.push_back(std::move(moved));
                continue;
            }
            ComponentChange change;
            change.type = old_graph.components[old_index].type;
            change.old_label = componentLabel(change.type, static_cast<int>(old_index));
            change.new_label = componentLabel(change.type, static_cast<int>(new_index));
            for (const std::string &key : keys) {
                ParamChange param_change;
                param_change.key = key;
                param_change.old_value =
                    old_params.contains(key) ? paramScalar(old_params[key]) : std::string("(none)");
                param_change.new_value =
                    new_params.contains(key) ? paramScalar(new_params[key]) : std::string("(none)");
                change.changed_params.push_back(std::move(param_change));
            }
            if (!change.changed_params.empty())
                diff.changed_components.push_back(std::move(change));
        }

        // Links compare as endpoint sets after component matching folds the
        // old indices onto their new partners, so a moved component does not
        // read as removed-and-added wiring. The old side maps each endpoint
        // through `pairs` (a matched old index becomes its new partner; an
        // unmatched one carries a unique negative marker that cannot collide
        // with any real new index); the new side keeps its raw indices. The
        // pair is re-canonicalized so a link whose remapped endpoints swapped
        // order still matches.
        constexpr int kUnmatchedMarkerBase = -1000000000;
        using Endpoint = std::tuple<int, int, int, int>;
        auto remap_old = [&](int index) {
            const auto it = match.pairs.find(index);
            return it == match.pairs.end() ? kUnmatchedMarkerBase - index : it->second;
        };
        auto endpoint_key = [&](const ParsedLink &link, bool old_side) {
            const int from = old_side ? remap_old(link.from) : link.from;
            const int to = old_side ? remap_old(link.to) : link.to;
            if (to < from || (to == from && link.to_port < link.from_port))
                return Endpoint{to, link.to_port, from, link.from_port};
            return Endpoint{from, link.from_port, to, link.to_port};
        };
        std::map<Endpoint, const ParsedLink *> old_links;
        for (const ParsedLink &link : old_graph.links)
            old_links[endpoint_key(link, true)] = &link;
        std::map<Endpoint, const ParsedLink *> new_links;
        for (const ParsedLink &link : new_graph.links)
            new_links[endpoint_key(link, false)] = &link;
        for (const auto &[key, link] : new_links) {
            if (old_links.count(key) == 0) {
                LinkChange change;
                change.from.label = componentLabel(new_graph.components[link->from].type,
                                                   static_cast<int>(link->from));
                change.from.index = link->from;
                change.from.port = link->from_port;
                change.to.label =
                    componentLabel(new_graph.components[link->to].type, static_cast<int>(link->to));
                change.to.index = link->to;
                change.to.port = link->to_port;
                change.reversed = link->reversed;
                diff.added_links.push_back(std::move(change));
            }
        }
        for (const auto &[key, link] : old_links) {
            if (new_links.count(key) == 0) {
                LinkChange change;
                change.from.label = componentLabel(old_graph.components[link->from].type,
                                                   static_cast<int>(link->from));
                change.from.index = link->from;
                change.from.port = link->from_port;
                change.to.label =
                    componentLabel(old_graph.components[link->to].type, static_cast<int>(link->to));
                change.to.index = link->to;
                change.to.port = link->to_port;
                change.reversed = link->reversed;
                diff.removed_links.push_back(std::move(change));
            }
        }
        diffs.push_back(std::move(diff));
    }
    for (std::size_t j = 0; j < new_graphs.size(); ++j) {
        if (seen.count(new_graphs[j].name) != 0)
            continue;
        GraphDiff added;
        added.name = new_graphs[j].name;
        for (std::size_t i = 0; i < new_graphs[j].components.size(); ++i)
            added.added_components.push_back(
                {new_graphs[j].components[i].type, static_cast<int>(i), {}});
        for (const ParsedLink &link : new_graphs[j].links) {
            LinkChange change;
            change.from = {"", link.from, link.from_port};
            change.to = {"", link.to, link.to_port};
            change.reversed = link.reversed;
            added.added_links.push_back(change);
        }
        diffs.push_back(std::move(added));
    }
    return diffs;
}

} // namespace simulator::git_history
