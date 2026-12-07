#include "git_history_widget.h"

#include "imgui.h"

namespace {

// Restores the file's stored orientation for display: the model canonicalizes
// links with the smaller index as `from`, so a link written the other way shows
// its true direction again.
std::string linkDetail(const simulator::git_history::LinkChange &change, bool reversed) {
    const simulator::git_history::LinkEndpoint &start = reversed ? change.to : change.from;
    const simulator::git_history::LinkEndpoint &end = reversed ? change.from : change.to;
    return start.label + "." + std::to_string(start.port) + " -> " + end.label + "." +
           std::to_string(end.port);
}

const char *previewLabel(const std::vector<simulator::git_history::HistoryCommit> &commits,
                         const char *worktree_label, bool use_worktree, int selected) {
    if (use_worktree)
        return worktree_label;
    if (selected < 0 || selected >= static_cast<int>(commits.size()))
        return "(choose)";
    return commits[selected].short_sha.c_str();
}

// One commit row of the picker: short hash, subject, relative order. The pair
// selection drives everything; no commit action exists here.
void commitCombo(const char *label,
                 const std::vector<simulator::git_history::HistoryCommit> &commits,
                 const char *worktree_label, bool use_worktree, int &selected) {
    if (ImGui::BeginCombo(label, previewLabel(commits, worktree_label, use_worktree, selected),
                          ImGuiComboFlags_HeightLargest)) {
        if (ImGui::Selectable(worktree_label, use_worktree)) {
            use_worktree = true;
            selected = -1;
        }
        if (!use_worktree && selected < 0)
            selected = 0;
        for (std::size_t i = 0; i < commits.size(); ++i) {
            const int index = static_cast<int>(i);
            const bool is_selected = !use_worktree && selected == index;
            if (ImGui::Selectable(commits[i].short_sha.c_str(), is_selected)) {
                use_worktree = false;
                selected = index;
            }
            if (is_selected)
                ImGui::SetItemDefaultFocus();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", commits[i].subject.c_str());
        }
        ImGui::EndCombo();
    }
}

} // namespace

GitHistoryWidget::GitHistoryWidget(simulator::git_history::GitHistoryModel &model)
    : m_model(model) {}

// Remembers the last set project title so the intro text does not flicker when
// a frame feeds it nothing; the app sets it every frame with the stem, or an
// empty one when no project is open (the model's own path then clears it, so a
// switch to another project renames the text instead of sticking).
void GitHistoryWidget::setProjectTitle(std::string title) {
    if (!title.empty())
        m_project_title = std::move(title);
    else if (!m_model.projectPath().empty())
        m_project_title = m_model.projectPath().filename().string();
    else
        m_project_title.clear();
}

void GitHistoryWidget::setProjectPath(const std::filesystem::path &path) {
    const bool changed = path != m_model.projectPath();
    m_model.setProjectPath(path);
    if (changed) {
        requestRefresh();
        m_table_rows.clear();
        m_status_line.clear();
        m_status_is_error = false;
        m_refreshed_empty_notice = false;
        m_old_commit = -1;
        m_new_commit = -1;
        m_last_diff_ready = false;
    }
}

void GitHistoryWidget::draw(const char *title, bool *p_open, bool *overlay_toggle,
                            bool *overlay_side_by_side) {
    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }

    ImGui::TextWrapped(
        "Read-only history of %s. This tab never commits, stages, or branches: it only "
        "reads the project file from Git and summarizes what changed between two "
        "revisions.",
        m_project_title.empty() ? "the project" : m_project_title.c_str());

    if (m_refresh_pending) {
        m_refresh_pending = false;
        m_model.refreshCommits();
        if (m_model.commits().empty())
            m_refreshed_empty_notice = true;
        else
            m_refreshed_empty_notice = false;
        if (m_old_commit < 0 && m_new_commit < 0 && m_model.commits().size() >= 2) {
            // Default pair: the two newest commits.
            m_old_commit = 1;
            m_new_commit = 0;
        }
        if (m_old_commit >= static_cast<int>(m_model.commits().size()))
            m_old_commit = static_cast<int>(m_model.commits().size()) - 1;
        if (m_new_commit >= static_cast<int>(m_model.commits().size()))
            m_new_commit = static_cast<int>(m_model.commits().size()) - 1;
    }

    const auto &commits = m_model.commits();
    if (!m_model.repositoryAvailable()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.65f, 0.25f, 1.0f));
        ImGui::TextWrapped("The project folder is not inside a Git repository, or Git is "
                           "unavailable.");
        ImGui::PopStyleColor();
        ImGui::End();
        return;
    }
    if (commits.empty()) {
        if (m_refreshed_empty_notice)
            ImGui::TextWrapped("The repository has no commits yet.");
        ImGui::End();
        return;
    }

    ImGui::Checkbox("Older side is the worktree", &m_old_worktree);
    if (!m_old_worktree) {
        commitCombo("Older revision", commits, "worktree", false, m_old_commit);
        ImGui::SameLine();
    }
    ImGui::Checkbox("Newer side is the worktree", &m_new_worktree);
    if (!m_new_worktree) {
        commitCombo("Newer revision", commits, "worktree", false, m_new_commit);
        ImGui::SameLine();
    }

    const bool pair_ready =
        (m_old_worktree || m_old_commit >= 0) && (m_new_worktree || m_new_commit >= 0);
    if (!pair_ready) {
        ImGui::TextWrapped("Choose a revision on both sides.");
        ImGui::End();
        return;
    }

    if (ImGui::Button("Summarize changes"))
        runDiffIfReady();
    if (overlay_toggle != nullptr && m_last_diff_ready) {
        ImGui::SameLine();
        ImGui::Checkbox("Show overlay diff", overlay_toggle);
        if (*overlay_toggle) {
            ImGui::SameLine();
            ImGui::Checkbox("Side by side", overlay_side_by_side);
        }
    }

    if (!m_status_line.empty()) {
        ImGui::SameLine();
        if (m_status_is_error) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.45f, 0.35f, 1.0f));
            ImGui::TextWrapped("%s", m_status_line.c_str());
            ImGui::PopStyleColor();
        } else {
            ImGui::TextWrapped("%s", m_status_line.c_str());
        }
    }

    ImGui::TextWrapped(
        "Matching is best effort: components pair within a same-type bucket by exact "
        "parameters first, then by nearest array position. Links are listed against component "
        "array positions, so only this summary is trustworthy — never a raw text diff.");

    if (!m_table_rows.empty()) {
        if (ImGui::BeginTable("##git_history", 3,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                                  ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Graph");
            ImGui::TableSetupColumn("Change");
            ImGui::TableSetupColumn("Detail");
            ImGui::TableHeadersRow();
            for (const auto &row : m_table_rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.graph.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.change.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.detail.c_str());
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

// Runs one diff and rebuilds the summary rows and status line from the model.
// The results live in members, so draw() re-renders them every frame without
// rerunning git; only this method (and a project change) touches them.
void GitHistoryWidget::runDiffIfReady() {
    simulator::git_history::DiffRequest request;
    request.old_side = m_old_worktree ? simulator::git_history::DiffSide::Worktree
                                      : simulator::git_history::DiffSide::OldRevision;
    request.old_commit_index = m_old_commit < 0 ? 0 : static_cast<std::size_t>(m_old_commit);
    request.new_side = m_new_worktree ? simulator::git_history::DiffSide::Worktree
                                      : simulator::git_history::DiffSide::NewRevision;
    request.new_commit_index = m_new_commit < 0 ? 0 : static_cast<std::size_t>(m_new_commit);
    if (m_model.runDiff(request)) {
        m_table_rows.clear();
        for (const auto &graph : m_model.diff().graphs) {
            for (const auto &added : graph.added_components)
                m_table_rows.push_back(
                    {graph.name, "+ " + added.type + " " + std::to_string(added.index), ""});
            for (const auto &removed : graph.removed_components)
                m_table_rows.push_back(
                    {graph.name, "- " + removed.type + " " + std::to_string(removed.index), ""});
            for (const auto &moved : graph.moved_components)
                m_table_rows.push_back({graph.name,
                                        "> " + moved.type + " " + std::to_string(moved.old_index) +
                                            " -> " + moved.type + " " +
                                            std::to_string(moved.new_index),
                                        moved.old_pos + " -> " + moved.new_pos});
            for (const auto &changed : graph.changed_components) {
                std::string keys;
                for (std::size_t k = 0; k < changed.changed_params.size(); ++k) {
                    if (k != 0)
                        keys += ", ";
                    keys += changed.changed_params[k].key;
                }
                m_table_rows.push_back(
                    {graph.name, "~ " + changed.old_label, keys.empty() ? std::string() : keys});
            }
            for (const auto &link : graph.added_links)
                m_table_rows.push_back({graph.name, "+ Link", linkDetail(link, link.reversed)});
            for (const auto &link : graph.removed_links)
                m_table_rows.push_back({graph.name, "- Link", linkDetail(link, link.reversed)});
        }
        m_status_line = m_model.diff().old_label + " -> " + m_model.diff().new_label;
        if (m_model.diff().note.empty() && m_project_dirty && (m_old_worktree || m_new_worktree)) {
            m_status_line += " — the in-memory project is dirty; the worktree side is the "
                             "saved file, not your unsaved edits";
        } else if (!m_model.diff().note.empty()) {
            m_status_line += " — " + m_model.diff().note;
        }
        m_status_is_error = false;
        m_last_diff_ready = true;
        m_last_diff_request = request;
        ++m_diff_serial;
    } else {
        m_table_rows.clear();
        m_status_line = m_model.lastError().detail;
        m_status_is_error = true;
        m_last_diff_ready = false;
    }
}
