#include "library_browser_widget.h"
#include "component_library.h"
#include "component_params.h"
#include "ui_theme.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <imgui.h>
#include <iterator>
#include <map>

namespace {

// Single-letter scope marker shown in the row label for a definition's
// source root. Built-in parts carry no marker; they are the default.
const char *sourceBadge(DefinitionSource source) {
    switch (source) {
    case DefinitionSource::Extension:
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

} // namespace

std::string libraryRowLabel(const ComponentDefinition &def) {
    std::string label;
    const char *badge = sourceBadge(def.source);
    if (badge[0] != '\0') {
        label += badge;
        label += ' ';
    }
    label += def.part_number;
    label += "###" + libraryPartKey(def);
    return label;
}

// A part is user-owned when its root is writable: Edit and Delete exist only
// for Project and Global parts; Team and Built-in are read-only.
bool isUserOwned(const ComponentDefinition &def) {
    return def.source == DefinitionSource::Project || def.source == DefinitionSource::Global;
}

namespace {
void drawDefinitionMetadata(const ComponentDefinition &def) {
    if (!def.manufacturer.empty())
        ImGui::TextWrapped("Manufacturer: %s", def.manufacturer.c_str());
    if (!def.description.empty())
        ImGui::TextWrapped("%s", def.description.c_str());
    if (!def.notes.empty())
        ImGui::TextWrapped("%s", def.notes.c_str());
    const auto has_path = [&](const char *key) {
        const auto path = def.parameters.find(key);
        return path != def.parameters.end() && path->is_string() &&
               !path->get_ref<const std::string &>().empty();
    };
    if (!def.data_files.empty() || def.parameters.contains("sparam_states") ||
        std::any_of(std::begin(kPathParameterKeys), std::end(kPathParameterKeys), has_path))
        ImGui::TextWrapped("Data validation: Unvalidated (checked when used).");
    for (const auto &file : def.data_files)
        ImGui::TextWrapped("Data file: %s (%s)", file.path.c_str(), file.type.c_str());
    for (const auto &issue : def.issues)
        ImGui::TextWrapped("%s: %s", issue.field.c_str(), issue.message.c_str());
}
} // namespace

void showLibraryPartTooltip(const LibraryPart &part) {
    const auto &def = *part.definitions.front();
    if (!ImGui::BeginTooltip())
        return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
    ImGui::Text("%s (%s)", def.part_number.c_str(), def.type.c_str());
    if (part.effective()) {
        drawDefinitionMetadata(def);
        ImGui::Text("Source: %s - %s", sourceName(def.source), def.source_path.c_str());
    } else {
        const auto error = part.diagnostic(def.type, def.part_number);
        ImGui::TextUnformatted(error.c_str());
    }
    for (const auto *other : part.definitions) {
        if (other->source < def.source)
            ImGui::Text("Shadowed: %s - %s", sourceName(other->source), other->source_path.c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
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
    if (ImGui::Button("Refresh") && onRefresh) {
        onRefresh();
        m_feedback = "Refresh: " + std::to_string(m_library->definitionCount()) +
                     " definitions loaded, " +
                     std::to_string(m_library->rejectedDefinitions().size()) + " rejected.";
    }
    if (!m_feedback.empty())
        ImGui::TextWrapped("%s", m_feedback.c_str());
    const auto &rejected = m_library->rejectedDefinitions();
    if (!rejected.empty() &&
        ImGui::TreeNode(("Rejected definitions (" + std::to_string(rejected.size()) +
                         ")###rejected-definitions")
                            .c_str())) {
        for (const auto &entry : rejected)
            ImGui::TextWrapped("%s - %s\n%s", sourceName(entry.source), entry.path.c_str(),
                               entry.reason.c_str());
        ImGui::TreePop();
    }
    ImGui::Separator();

    ImGui::InputTextWithHint("##filter", "Filter by part number, manufacturer, or description",
                             m_filter_buffer, sizeof(m_filter_buffer));
    ImGui::Separator();

    const auto parts = m_library->parts();
    std::map<std::string, std::map<std::string, std::vector<const LibraryPart *>>> grouped;
    for (const auto &part : parts) {
        if (!std::any_of(part.definitions.begin(), part.definitions.end(),
                         [this](const auto *def) { return matchesFilter(*def); }))
            continue;
        const auto &def = *part.definitions.front();
        grouped[def.type][part.effective() ? def.manufacturer : ""].push_back(&part);
    }

    const auto drawActions = [this](const ComponentDefinition &def) {
        if (!isUserOwned(def))
            return;
        ImGui::SameLine();
        if (ImGui::SmallButton(("Edit##" + def.source_path).c_str()) && onEditComponent)
            onEditComponent(def);
        ImGui::SameLine();
        ImGui::PushID(def.source_path.c_str());
        if (ImGui::SmallButton("..."))
            ImGui::OpenPopup("Part actions");
        if (ImGui::BeginPopup("Part actions")) {
            if (ImGui::MenuItem("Delete...")) {
                m_delete_pending.emplace(def.source, def.source_path);
                m_delete_open_requested = true;
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    };

    if (grouped.empty()) {
        ImGui::TextDisabled("No components found.");
        if (parts.empty()) {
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
                    mfg_label += " (" + std::to_string(defs.size()) + ")###" + manufacturer;
                    if (ImGui::TreeNode(mfg_label.c_str())) {
                        for (const auto *part : defs) {
                            const auto &def = *part->definitions.front();
                            const auto *effective = part->effective();
                            const std::string item_label =
                                effective
                                    ? libraryRowLabel(def)
                                    : def.part_number + " (ambiguous)###" + libraryPartKey(def);
                            const bool clicked = ImGui::Selectable(
                                item_label.c_str(), false, ImGuiSelectableFlags_AllowOverlap);
                            if (clicked && onInsert)
                                m_feedback = onInsert(def);
                            if (ImGui::IsItemHovered())
                                showLibraryPartTooltip(*part);
                            if (effective)
                                drawActions(def);
                            if (part->definitions.size() > 1) {
                                if (clicked && !effective)
                                    ImGui::SetNextItemOpen(true);
                                const auto details = "Definitions (" +
                                                     std::to_string(part->definitions.size()) +
                                                     ")###definitions/" + libraryPartKey(def);
                                if (ImGui::TreeNode(details.c_str())) {
                                    if (!effective) {
                                        const auto error =
                                            part->diagnostic(def.type, def.part_number);
                                        ImGui::TextWrapped("%s", error.c_str());
                                    }
                                    for (const auto *variant : part->definitions) {
                                        ImGui::PushID(static_cast<int>(variant->source));
                                        ImGui::TextWrapped("%s: %s - %s",
                                                           variant == effective ? "Effective"
                                                           : variant->source < def.source
                                                               ? "Shadowed"
                                                               : "Conflicting",
                                                           sourceName(variant->source),
                                                           variant->source_path.c_str());
                                        if (variant != effective) {
                                            ImGui::TextDisabled("%s", variant->part_number.c_str());
                                            drawActions(*variant);
                                        }
                                        if (ImGui::TreeNode(
                                                ("Inspect###" + variant->source_path).c_str())) {
                                            drawDefinitionMetadata(*variant);
                                            for (const auto &[key, value] :
                                                 variant->parameters.items())
                                                ImGui::TextWrapped("%s: %s", key.c_str(),
                                                                   value.dump().c_str());
                                            ImGui::TreePop();
                                        }
                                        ImGui::PopID();
                                    }
                                    ImGui::TreePop();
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

    // Open the shared confirmation outside the row's ID stack.
    if (m_delete_open_requested) {
        m_delete_open_requested = false;
        ImGui::OpenPopup("Delete part?");
    }
    if (ImGui::BeginPopupModal("Delete part?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const ComponentDefinition *pending = nullptr;
        if (m_delete_pending) {
            for (const auto *def : m_library->all()) {
                if (def->source == m_delete_pending->first &&
                    def->source_path == m_delete_pending->second) {
                    pending = def;
                    break;
                }
            }
        }
        if (pending) {
            ImGui::Text("Delete %s?", pending->part_number.c_str());
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
            ImGui::TextWrapped("Definition: %s - %s", sourceName(pending->source),
                               pending->source_path.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            ImGui::Text("This removes the part's JSON and its data files from disk.");
            ImGui::Spacing();
            if (ui::dangerButton("Delete")) {
                if (onDeleteComponent)
                    m_feedback = onDeleteComponent(*pending);
                m_delete_pending.reset();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                m_delete_pending.reset();
                ImGui::CloseCurrentPopup();
            }
        } else {
            if (m_delete_pending)
                m_feedback =
                    std::string(
                        "Delete refused: definition is no longer in the library.\nDefinition: ") +
                    sourceName(m_delete_pending->first) + " - " + m_delete_pending->second;
            m_delete_pending.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}
