#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// Read-only Git history for the open .rfsim project: a capped commit list and a
// structural change summary between any two revisions of the project file. There
// is no write interface here, and none may be added: the panel is a viewer only.

namespace simulator::git_history {

struct HistoryCommit {
    std::string sha;       // full 40-char hash
    std::string short_sha; // 7-char abbreviation
    std::string subject;   // first line of the commit message
};

// One component's changed parameter keys inside a matched pair.
struct ParamChange {
    std::string key;
    std::string old_value;
    std::string new_value;
};

// One matched component pair whose parameters are identical and whose grid
// position changed: the pair reads as "moved", with old -> new shown in the
// table. Both sides carry grid-space positions — the file stores grid, and a
// container's graph part carries the same grid values — so a canvas pan never
// creates a moved pair. A pair with any parameter change is a ComponentChange
// instead, even when its position also moved.
struct ComponentMove {
    std::string type; // project type string, e.g. "Amplifier"
    int old_index = -1;
    int new_index = -1;
    // Formatted "x, y" strings for the table's detail column; absent positions
    // are not moves, so these are always filled.
    std::string old_pos;
    std::string new_pos;
};

// One matched component pair with the parameter keys that differ.
struct ComponentChange {
    std::string type;      // project type string, e.g. "Amplifier"
    std::string old_label; // "<type> <old index>" in the old revision
    std::string new_label; // "<type> <new index>" in the new revision
    std::vector<ParamChange> changed_params;
};

// An unmatched component (added on the new side or removed from the old side).
struct ComponentAddRemove {
    std::string type;
    int index = -1;
    // Parameter keys of the added/removed component, so the reader can see what
    // was placed without opening the file.
    std::vector<std::string> param_keys;
};

struct LinkEndpoint {
    std::string label; // "<type> <index>" of the component at that side
    int index = -1;
    int port = -1;
};

struct LinkChange {
    LinkEndpoint from;
    LinkEndpoint to;
    // True when the file stored this link with the larger index as `from`; the
    // model canonicalizes to the smaller index, and the panel restores the
    // stored direction for display.
    bool reversed = false;
};

struct GraphDiff {
    std::string name;
    std::vector<ComponentAddRemove> added_components;
    std::vector<ComponentAddRemove> removed_components;
    std::vector<ComponentChange> changed_components;
    std::vector<ComponentMove> moved_components;
    std::vector<LinkChange> added_links;
    std::vector<LinkChange> removed_links;
};

enum class DiffSide { OldRevision, NewRevision, Worktree };

// The complete result of one diff run. `note` carries the contextual caveats
// (worktree vs committed data, dirty in-memory project) for the panel to show.
struct HistoryDiff {
    std::string old_label;
    std::string new_label;
    std::string note;
    std::vector<GraphDiff> graphs;
};

struct DiffRequest {
    DiffSide old_side = DiffSide::OldRevision;
    std::size_t old_commit_index = 0; // into commits(); valid when old_side != Worktree
    DiffSide new_side = DiffSide::OldRevision;
    std::size_t new_commit_index = 0;
};

// Failure reasons the panel can name. Git itself never fails silently: the model
// reports the first problem it hit instead of a partial diff.
enum class DiffError {
    None,
    NoProjectFile,      // no open project path
    NotARepository,     // the project directory is not inside a git work tree
    GitUnavailable,     // git missing, failed to start, timed out, or exited non-zero
    EmptyRevision,      // the repository has no commits yet
    BlobMissing,        // the project file does not exist at one of the revisions
    InvalidProjectJson, // a side is not parseable project JSON
};

struct DiffErrorInfo {
    DiffError code = DiffError::None;
    std::string detail; // human-readable sentence, empty when code == None
};

class GitHistoryModel {
  public:
    // Process deadline and output cap for one git invocation. The log list and
    // the two blob fetches are separate calls, so nothing here scales with
    // repository size beyond the cap.
    static constexpr std::chrono::milliseconds kGitTimeout{5000};
    // Matches ProjectSerializer::load()'s 64 MiB file cap: a project file of
    // that size must still come through `git show` whole.
    static constexpr std::size_t kMaxGitOutputBytes = 64 * 1024 * 1024;
    static constexpr std::size_t kMaxCommits = 200;

    // The directory git runs in: the project file's folder. Empty until set.
    void setProjectPath(const std::filesystem::path &project_path);
    const std::filesystem::path &projectPath() const { return m_project_path; }

    // Refreshes the commit list from `git log`. Returns false (and leaves the
    // previous list) when git is unavailable or the directory is not a
    // repository; an empty list then means "no commits yet" only when
    // repositoryAvailable() answered true first.
    bool refreshCommits();
    const std::vector<HistoryCommit> &commits() const { return m_commits; }

    // Whether the last refresh found a usable repository. Sticky between
    // refreshes: a failed refresh keeps the previous value's list but reports
    // its own false.
    bool repositoryAvailable() const { return m_repository_available; }

    // Runs one diff. One git process per selected pair (two `git show` blob
    // reads plus one `git log` listing at most), plus one `git show` per
    // declared graph part on a container side; never one per commit. Returns
    // false with `lastError()` filled on failure; the previous result is kept.
    bool runDiff(const DiffRequest &request);
    const HistoryDiff &diff() const { return m_diff; }
    const DiffErrorInfo &lastError() const { return m_last_error; }

    // The two expanded document texts the last successful runDiff() resolved
    // (the commit blob or the worktree file on each side, reassembled from
    // their parts when either is a container), for the graphical overlay,
    // which needs the old revision without a second git fetch. Empty on
    // failure and on a model that has not run a diff.
    const std::string &lastOldText() const { return m_last_old_text; }
    const std::string &lastNewText() const { return m_last_new_text; }

  private:
    std::filesystem::path m_project_path;
    std::vector<HistoryCommit> m_commits;
    bool m_repository_available = false;
    HistoryDiff m_diff;
    DiffErrorInfo m_last_error;
    std::string m_last_old_text;
    std::string m_last_new_text;
};

// ---- Container expansion (TRS-109) ----

// Reads the bytes of a manifest-declared part: a "/"-separated path relative
// to the project folder, or nullopt when it cannot be read. The commit side
// binds it to `git show`, the worktree side to a file read.
using PartFetcher = std::function<std::optional<std::string>(const std::string &relative_path)>;

// The outcome of expanding one fetched project text into the document-root
// shape every parser here understands. On refusal |detail| is a side-free
// sentence naming what was wrong; runDiff() appends the side label.
struct ExpansionResult {
    bool ok = false;
    std::string document; // the document-root text (v1/v2 shape) when ok
    DiffError code = DiffError::None;
    std::string detail;
};

// Expands |project_text| — a commit blob or the worktree file — into the
// document-root text. A legacy v1/v2 single file (no `format` key) passes
// through byte-identical and never calls |fetch|. A container manifest is
// reassembled from its declared graph parts (or, without a graph index,
// from its document part), fetched through |fetch| after a containment
// check; the format/version ladder is the store's (project_format.h), so
// this refuses exactly the files ContainerProjectStore refuses. Digests are
// never verified: git hashes committed bytes, and the load path owns the
// torn-save gate.
ExpansionResult expandProjectText(const std::string &project_text, const PartFetcher &fetch);

// Structural diff between two parsed project roots. Exposed for tests: the
// panel calls it through runDiff(), never directly with raw text.
std::vector<GraphDiff> diffProjectJson(const std::string &old_json, const std::string &new_json);

// ---- Parsed-revision seam (TRS-68 graphical overlay) ----

// One parsed component of a revision's graph payload: the serialized type, its
// params object, and the optional grid position ("pos") exactly as the file
// carries it — grid space in every current save, including a container's
// graph part. A missing or non-numeric coordinate reads as no position.
struct ParsedComponentData {
    std::string type;
    nlohmann::json params = nlohmann::json::object();
    // The stable component identity the file carried (TRS-69), or empty when
    // the record had none, a non-string, or a malformed one.
    std::string guid;
    bool has_pos = false;
    float pos_x = 0.0f;
    float pos_y = 0.0f;
};

// One canonicalized parsed link: the smaller component index holds `from`, so
// a link written the other way compares equal; `reversed` records the stored
// orientation.
struct ParsedLinkData {
    int from = -1;
    int from_port = -1;
    int to = -1;
    int to_port = -1;
    bool reversed = false;
};

// One parsed graph payload (a v2 record's `state`, or a v1 root). Components
// and links keep file order and file indices.
struct ParsedGraphData {
    std::string name;
    std::vector<ParsedComponentData> components;
    std::vector<ParsedLinkData> links;
};

// Parses a project document text into graph payloads. Handles both file
// shapes: v2 (a `graphs` array of `{name, state}` records) and v1 (the
// payload at the root, one implicit "Main"). A container manifest is not a
// document: expandProjectText() reassembles it first — runDiff() does that
// for both sides, and lastOldText() carries the expanded old side for the
// overlay. Malformed or non-project JSON yields an empty result; a valid
// root with no components array yields one empty "Main".
std::vector<ParsedGraphData> parseGraphsJson(const std::string &project_json);

// The matching result over two parsed component lists: `pairs` maps old index
// to new index for every matched pair. Same heuristic as the structural diff
// (exact serialized parameters first, then positional nearest-neighbour inside
// a same-type bucket); one matcher, never a second.
struct MatchResultData {
    std::map<int, int> pairs;
    std::vector<bool> old_matched;
    std::vector<bool> new_matched;
};

MatchResultData matchParsedComponents(const std::vector<ParsedComponentData> &old_components,
                                      const std::vector<ParsedComponentData> &new_components);

// The parameter keys that differ between the two serialized params objects,
// ordered by key, with values from either side that the other lacks counting as
// changed. Shared with the overlay's changed badges: one key-diff
// implementation.
std::vector<std::string> changedParamKeys(const nlohmann::json &old_params,
                                          const nlohmann::json &new_params);

} // namespace simulator::git_history
