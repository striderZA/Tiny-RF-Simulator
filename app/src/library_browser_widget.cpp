#include "library_browser_widget.h"
#include "component_library.h"
#include "ui_theme.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <imgui.h>
#include <map>

namespace {

// Single-letter scope marker shown in the row label for a definition's
// source root. Built-in parts carry no marker; they are the default.
const char *sourceBadge(DefinitionSource source) {
    switch (source) {
    case DefinitionSource::BuiltIn:
        return "";
    case DefinitionSource::Global:
        return "[G]";
    case DefinitionSource::Team:
        return "[T]";
    case DefinitionSource::Project:
        return "[P]";
    }
    return "[?]";
}

// Full source word for the tooltip's Source line, where the single-letter
// scope marker alone would be cryptic.
const char *sourceName(DefinitionSource source) {
    switch (source) {
    case DefinitionSource::BuiltIn:
        return "Built-in";
    case DefinitionSource::Global:
        return "Global";
    case DefinitionSource::Team:
        return "Team";
    case DefinitionSource::Project:
        return "Project";
    }
    return "Unknown";
}

} // namespace

std::string libraryRowLabel(const ComponentDefinition &def) {
    std::string label;
    const char *badge = sourceBadge(def.source);
    if (badge[0] != '\0') {
        label += badge;
        label += ' ';
    }
    label += def.part_number;
    // "###" anchors the selectable's ID to the stable source path, so the
    // label's scope marker never changes which item the test engine addresses.
    label += "###" + def.source_path;
    return label;
}

// A part is user-owned when its root is writable: Edit and Delete exist only
// for Project and Global parts; Team and Built-in are read-only.
bool isUserOwned(const ComponentDefinition &def) {
    return def.source == DefinitionSource::Project || def.source == DefinitionSource::Global;
}

LibraryBrowserWidget::LibraryBrowserWidget(ComponentLibrary &library) : m_library(&library) {}

bool LibraryBrowserWidget::matchesFilter(const ComponentDefinition &def) const {
    if (m_filter_buffer[0] == '\0')
        return true;
    std::string filter = m_filter_buffer;
    std::transform(filter.begin(), filter.end(), filter.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto contains = [&](const std::string &s) {
        std::string lower = s;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return lower.find(filter) != std::string::npos;
    };
    return contains(def.part_number) || contains(def.manufacturer) || contains(def.description);
}

void LibraryBrowserWidget::draw(const char *title, bool *p_open) {
    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }
    if (ImGui::Button("New Component...")) {
        if (onNewComponent)
            onNewComponent();
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        if (onRefresh)
            onRefresh();
    }
    ImGui::Separator();

    ImGui::InputTextWithHint("##filter", "Filter by part number, manufacturer, or description",
                             m_filter_buffer, sizeof(m_filter_buffer));
    ImGui::Separator();

    auto all_defs = m_library->all();

    // Group by type, then manufacturer
    std::map<std::string, std::map<std::string, std::vector<const ComponentDefinition *>>> grouped;
    for (auto *def : all_defs) {
        if (!matchesFilter(*def))
            continue;
        grouped[def->type][def->manufacturer].push_back(def);
    }

    if (grouped.empty()) {
        ImGui::TextDisabled("No components found.");
        if (all_defs.empty()) {
            ImGui::TextWrapped(
                "Create a part with New Component... and save it to Project or Global. To add "
                "JSON files instead, use a writable Project or Global library root. Configure "
                "Team library root in View > Preferences > UI Font... for shared parts. Click "
                "Refresh after adding files outside the app. Built-in parts ship with the app; "
                "manage extension parts in Tools > Extensions...");
            ImGui::TextWrapped(
                "Writable roots: Project uses rf-sim-libraries beside the project file (or the "
                "working directory when untitled). Global uses ~/.rf-sim/libraries on Linux "
                "and macOS, or %%USERPROFILE%%\\.rf-sim\\libraries on Windows.");
        }
    } else {
        for (auto &[type, manufacturers] : grouped) {
            if (ImGui::TreeNode(type.c_str())) {
                for (auto &[manufacturer, defs] : manufacturers) {
                    std::string mfg_label = manufacturer.empty() ? "(Unknown)" : manufacturer;
                    mfg_label += " (" + std::to_string(defs.size()) + ")";
                    if (ImGui::TreeNode(mfg_label.c_str())) {
                        for (auto *def : defs) {
                            const std::string item_label = libraryRowLabel(*def);
                            if (ImGui::Selectable(item_label.c_str(), false,
                                                  ImGuiSelectableFlags_AllowOverlap)) {
                                if (onInsert)
                                    onInsert(*def);
                            }
                            if (ImGui::IsItemHovered()) {
                                std::string tooltip = "Part: " + def->part_number + "\n";
                                if (!def->manufacturer.empty())
                                    tooltip += "Manufacturer: " + def->manufacturer + "\n";
                                tooltip += "Type: " + def->type + "\n";
                                if (!def->description.empty())
                                    tooltip += "Description: " + def->description + "\n";
                                if (!def->notes.empty())
                                    tooltip += "Notes: " + def->notes + "\n";
                                // List data files if present
                                if (!def->data_files.empty()) {
                                    tooltip += "Data files:\n";
                                    for (const auto &df : def->data_files) {
                                        tooltip += "  - " + df.path + " (" + df.type + ")\n";
                                    }
                                }
                                if (!def->issues.empty()) {
                                    tooltip += "Issues:\n";
                                    for (const auto &issue : def->issues) {
                                        tooltip += "  - ";
                                        if (!issue.field.empty())
                                            tooltip += issue.field + ": ";
                                        tooltip += issue.message + "\n";
                                    }
                                }
                                tooltip += "Precedence: Project > Team > Global > Built-in\n";
                                if (def->shadowed)
                                    tooltip += "Shadowed by an identical part from a "
                                               "higher-precedence root.\n";
                                tooltip += "Source: ";
                                tooltip += sourceName(def->source);
                                tooltip += " - " + def->source_path + "\n";
                                ImGui::SetTooltip("%s", tooltip.c_str());
                            }
                            if (isUserOwned(*def)) {
                                ImGui::SameLine();
                                std::string edit_label = "Edit##" + def->source_path;
                                if (ImGui::SmallButton(edit_label.c_str())) {
                                    if (onEditComponent)
                                        onEditComponent(*def);
                                }
                                ImGui::SameLine();
                                std::string delete_label = "Delete##" + def->source_path;
                                if (ImGui::SmallButton(delete_label.c_str())) {
                                    m_delete_pending = def;
                                    m_delete_open_requested = true;
                                }
                            }
                        }
                        ImGui::TreePop();
                    }
                }
                ImGui::TreePop();
            }
        }
    }

    // Confirm popup for library-part deletion, shared by every Delete button:
    // it names the part once, remembers which part was armed in
    // m_delete_pending, and removes the part only on the confirmed click. The
    // popup is opened here, at the same ID scope BeginPopupModal runs in — the
    // Delete buttons sit inside open tree nodes, whose ID stack would hash a
    // different popup ID.
    if (m_delete_open_requested) {
        m_delete_open_requested = false;
        ImGui::OpenPopup("Delete part?");
    }
    if (ImGui::BeginPopupModal("Delete part?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (m_delete_pending) {
            ImGui::Text("Delete %s?", m_delete_pending->part_number.c_str());
            ImGui::Spacing();
            ImGui::Text("This removes the part's JSON and unshared data files from disk.");
            ImGui::Text("Per-state Touchstone (.sNp) files are always kept.");
            ImGui::Spacing();
            if (ui::dangerButton("Delete")) {
                if (onDeleteComponent)
                    onDeleteComponent(*m_delete_pending);
                m_delete_pending = nullptr;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                m_delete_pending = nullptr;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}
