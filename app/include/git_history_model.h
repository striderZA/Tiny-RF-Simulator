#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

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

// One matched component pair whose parameters are identical and whose editor
// position changed: the pair reads as "moved", with old -> new shown in the
// table. A pair with any parameter change is a ComponentChange instead, even
// when its position also moved.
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
    // reads plus one `git log` listing at most), never one per commit. Returns
    // false with `lastError()` filled on failure; the previous result is kept.
    bool runDiff(const DiffRequest &request);
    const HistoryDiff &diff() const { return m_diff; }
    const DiffErrorInfo &lastError() const { return m_last_error; }

  private:
    std::filesystem::path m_project_path;
    std::vector<HistoryCommit> m_commits;
    bool m_repository_available = false;
    HistoryDiff m_diff;
    DiffErrorInfo m_last_error;
};

// Structural diff between two parsed project roots. Exposed for tests: the
// panel calls it through runDiff(), never directly with raw text.
std::vector<GraphDiff> diffProjectJson(const std::string &old_json, const std::string &new_json);

} // namespace simulator::git_history
