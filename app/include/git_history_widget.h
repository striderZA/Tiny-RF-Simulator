#pragma once

#include "git_history_model.h"

#include <filesystem>
#include <string>
#include <vector>

// Floating utility panel rendering the read-only Git history of the open
// project: the capped commit list, a two-revision picker, and the structural
// change-summary table. The panel never writes to git and has no controls that
// could.
class GitHistoryWidget {
  public:
    explicit GitHistoryWidget(simulator::git_history::GitHistoryModel &model);

    // Feeds the current dirty state so the panel can flag a worktree diff
    // against unsaved in-memory edits. Replaced every frame by the app.
    void setProjectDirty(bool dirty) { m_project_dirty = dirty; }
    void setProjectTitle(std::string title);

    // Refreshes the commit list when the panel opens or the project changed.
    void requestRefresh() { m_refresh_pending = true; }

    // Adopts a new project file: forwards to the model, then resets the panel
    // (refresh, summary, picker) so a save-as, load, or close cannot leave the
    // panel reading the previous project. Called by the app at every project
    // change site, visible or not.
    void setProjectPath(const std::filesystem::path &path);

    void draw(const char *title, bool *p_open, bool *overlay_toggle = nullptr,
              bool *overlay_side_by_side = nullptr);

    // Test seam: runs one diff and rebuilds the summary, as the Summarize
    // button does. Public so a test can drive the rebuild without clicking.
    void runDiffIfReady();

    // True while the last Summarize click left a successful diff whose request
    // the graphical overlay can reuse (the model holds the two fetched texts).
    // A project change or a failed diff clears it.
    bool lastDiffReady() const { return m_last_diff_ready; }
    // Increments on every successful Summarize; the app compares it to know
    // when the stored request changed.
    int diffSerial() const { return m_diff_serial; }
    // The request behind lastDiffReady(); valid only while lastDiffReady().
    const simulator::git_history::DiffRequest &lastDiffRequest() const {
        return m_last_diff_request;
    }

    // Test seams: what the last draw() showed. The table rows are flat label
    // pairs the UI test can assert on without driving ImGui.
    struct TableRow {
        std::string graph;
        std::string change; // e.g. "+ Amplifier 3", "- Link: Amp 0.0 -> Mix 1.0"
        std::string detail; // parameter keys or endpoints
    };
    const std::vector<TableRow> &tableRows() const { return m_table_rows; }
    const std::string &statusLine() const { return m_status_line; }
    bool statusIsError() const { return m_status_is_error; }

  private:
    simulator::git_history::GitHistoryModel &m_model;
    bool m_project_dirty = false;
    std::string m_project_title;
    bool m_refresh_pending = true;
    int m_old_commit = -1;
    int m_new_commit = -1;
    bool m_old_worktree = false;
    bool m_new_worktree = false;
    bool m_refreshed_empty_notice = false;
    std::vector<TableRow> m_table_rows;
    std::string m_status_line;
    bool m_status_is_error = false;
    bool m_last_diff_ready = false;
    int m_diff_serial = 0;
    simulator::git_history::DiffRequest m_last_diff_request;
};
