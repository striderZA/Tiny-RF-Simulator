#include "library_browser_widget.h"
#include "component_library.h"
#include "component_params.h"
#include "component_type_registry.h"
#include "ui_theme.h"
#include <algorithm>
#include <cctype>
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

std::string partName(const ComponentDefinition &def) {
    const std::string_view badge = sourceBadge(def.source);
    return badge.empty() ? def.part_number : std::string(badge) + ' ' + def.part_number;
}

const std::string &typeName(const ComponentDefinition &def) {
    const auto *type = ComponentTypeRegistry::instance().find(def.type);
    return type ? type->display_name : def.type;
}

// Edit and Delete exist only for user-writable definitions.
bool isUserOwned(const ComponentDefinition &def) {
    return def.source == DefinitionSource::Project || def.source == DefinitionSource::Global;
}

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
    for (const auto &file : def.data_files) {
        ImGui::TextWrapped("Data file: %s (%s)", file.path.c_str(), file.type.c_str());
        if (file.type != "s_parameters")
            continue;
        if (file.info.loaded) {
            ImGui::TextWrapped("Coverage: %s", touchstoneCoverageText(file.info).c_str());
            ImGui::TextWrapped("Data origin: %s", touchstoneOriginLabel(file.info.origin));
            const std::string header = touchstoneHeaderText(file.info.header);
            if (!header.empty())
                ImGui::TextWrapped("Header: %s", header.c_str());
        } else {
            ImGui::TextWrapped("Coverage: unavailable (file missing or unreadable).");
        }
    }
    for (const auto &issue : def.issues)
        ImGui::TextWrapped("%s: %s", issue.field.c_str(), issue.message.c_str());
}

void drawDefinitionDetails(const ComponentDefinition &def) {
    drawDefinitionMetadata(def);
    for (const auto &[field, value] : def.parameters.items())
        ImGui::TextWrapped("%s: %s", field.c_str(), value.dump().c_str());
}

void drawDefinitions(const LibraryPart &part, const LibraryPartPicker::DefinitionTools &tools) {
    if (part.definitions.size() < 2)
        return;
    const auto &def = *part.definitions.front();
    const auto *effective = part.effective();
    const auto label = "Definitions (" + std::to_string(part.definitions.size()) +
                       ")###definitions/" + libraryPartKey(def);
    if (!ImGui::TreeNode(label.c_str()))
        return;
    if (!effective)
        ImGui::TextWrapped("%s", part.diagnostic(def.type, def.part_number).c_str());
    for (const auto *variant : part.definitions) {
        ImGui::PushID(static_cast<int>(variant->source));
        ImGui::TextWrapped("%s: %s - %s",
                           variant == effective           ? "Effective"
                           : variant->source < def.source ? "Shadowed"
                                                          : "Conflicting",
                           sourceName(variant->source), variant->source_path.c_str());
        if (variant != effective && tools) {
            ImGui::TextDisabled("%s", variant->part_number.c_str());
            tools(*variant);
        }
        if (ImGui::TreeNode(("Inspect###" + variant->source_path).c_str())) {
            drawDefinitionDetails(*variant);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    ImGui::TreePop();
}

void showLibraryPartTooltip(const LibraryPart &part) {
    const auto &def = *part.definitions.front();
    if (!ImGui::BeginTooltip())
        return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
    ImGui::Text("%s (%s)", def.part_number.c_str(), typeName(def).c_str());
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

} // namespace

std::string libraryRowLabel(const ComponentDefinition &def) {
    return partName(def) + "###" + libraryPartKey(def);
}

std::string_view LibraryPartPicker::query() const {
    std::string_view query = m_query;
    constexpr std::string_view whitespace = " \t\r\n";
    const auto first = query.find_first_not_of(whitespace);
    if (first == std::string_view::npos)
        return {};
    return query.substr(first, query.find_last_not_of(whitespace) - first + 1);
}

void LibraryPartPicker::reveal(const ComponentDefinition &def) {
    m_revealed = libraryPartKey(def);
    m_selected = m_revealed;
    m_reset_scroll = true;
}

void LibraryPartPicker::clearReveal() { m_revealed.clear(); }

void LibraryPartPicker::drawSearch(bool focus) {
    if (focus || std::exchange(m_focus_search, false))
        ImGui::SetKeyboardFocusHere();
    const auto &style = ImGui::GetStyle();
    const float clear_width = ImGui::CalcTextSize("Clear").x + 2.0f * style.FramePadding.x;
    ImGui::SetNextItemWidth(-clear_width - style.ItemSpacing.x);
    if (ImGui::InputTextWithHint("##filter", "Search parts", m_query, sizeof(m_query))) {
        clearReveal();
        m_selected.clear();
        m_reset_scroll = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        clearReveal();
        m_query[0] = '\0';
        m_selected.clear();
        m_reset_scroll = true;
        m_focus_search = true;
    }
    ImGui::TextWrapped("[P] Project  [T] Team  [G] Global  Unmarked: built-in or extension");
}

bool LibraryPartPicker::drawRow(const LibraryPart &part, const std::string &label) {
    const auto key = libraryPartKey(*part.definitions.front());
    if (ImGui::Selectable(label.c_str(), m_selected == key, ImGuiSelectableFlags_AllowOverlap))
        m_selected = key;
    if (ImGui::IsItemHovered())
        showLibraryPartTooltip(part);
    return m_selected == key;
}

bool LibraryPartPicker::drawBrowseRow(const LibraryPart &part) {
    const auto &def = *part.definitions.front();
    return drawRow(part, part.effective()
                             ? libraryRowLabel(def)
                             : partName(def) + " (ambiguous)###" + libraryPartKey(def));
}

const LibraryPart *LibraryPartPicker::drawResults(const std::vector<LibraryPart> &parts,
                                                  std::string_view preferred_type,
                                                  bool include_other_types) {
    const auto text = query();
    const auto contains = [text](std::string_view field) {
        return text.empty() || std::search(field.begin(), field.end(), text.begin(), text.end(),
                                           [](unsigned char a, unsigned char b) {
                                               return std::tolower(a) == std::tolower(b);
                                           }) != field.end();
    };
    struct Result {
        std::size_t index;
        int rank;
    };
    std::vector<Result> results;
    results.reserve(parts.size());
    const LibraryPart *selected = nullptr;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto &part = parts[i];
        const auto &def = *part.definitions.front();
        const bool preferred = def.type == preferred_type;
        if (!include_other_types && !preferred)
            continue;
        const bool revealed = hasReveal() && libraryPartKey(def) == m_revealed;
        const bool exact = partNumberMatches(def.part_number, text);
        if (!revealed && hasReveal() && text.empty())
            continue;
        if (!revealed && !exact && !contains(typeName(def)) &&
            !std::any_of(part.definitions.begin(), part.definitions.end(), [&](const auto *entry) {
                return contains(entry->part_number) || contains(entry->manufacturer) ||
                       contains(entry->description);
            }))
            continue;
        results.push_back({i, revealed ? -1 : (exact ? 0 : 2) + (preferred ? 0 : 1)});
        if (!m_selected.empty() && libraryPartKey(def) == m_selected)
            selected = &part;
    }
    std::sort(results.begin(), results.end(), [](const Result &a, const Result &b) {
        return a.rank < b.rank || (a.rank == b.rank && a.index < b.index);
    });
    ImGui::Text("%zu %s", results.size(), results.size() == 1 ? "result" : "results");
    if (results.empty()) {
        ImGui::TextDisabled("No components found.");
        if (!text.empty())
            ImGui::TextWrapped("Check the spelling, or search by part number, manufacturer, type, "
                               "or description. Clear the search to browse all parts.");
        if (!include_other_types)
            ImGui::TextWrapped("Other part types are hidden: tick Include other types to search "
                               "them.");
        return nullptr;
    }
    if (std::exchange(m_reset_scroll, false))
        ImGui::SetNextWindowScroll(ImVec2(-1.0f, 0.0f));
    const float height = ImGui::GetTextLineHeightWithSpacing() *
                         static_cast<float>(std::min<std::size_t>(results.size(), 7));
    if (ImGui::BeginChild("results", ImVec2(0, height))) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(results.size()));
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const auto &part = parts[results[row].index];
                const auto &def = *part.definitions.front();
                auto label = std::to_string(row + 1) + ". " + partName(def) + " | " +
                             typeName(def) + " | " +
                             (def.manufacturer.empty() ? "Unknown maker" : def.manufacturer);
                if (!part.effective())
                    label += " (ambiguous)";
                if (results[row].rank == -1)
                    label += " (just saved)";
                label += "###" + libraryPartKey(def);
                if (drawRow(part, label))
                    selected = &part;
            }
        }
    }
    ImGui::EndChild();
    return selected;
}

bool LibraryPartPicker::drawSelection(const LibraryPart &part, const char *action,
                                      const DefinitionTools &tools, bool show_definitions) {
    const auto &def = *part.definitions.front();
    const auto *effective = part.effective();
    const auto key = libraryPartKey(def);
    ImGui::Separator();
    ImGui::TextWrapped("%s (%s)", def.part_number.c_str(), typeName(def).c_str());
    ImGui::BeginDisabled(!effective);
    const bool activated = ImGui::Button(action);
    ImGui::EndDisabled();
    if (effective && tools)
        tools(def);
    if (!effective)
        ImGui::TextWrapped("%s", part.diagnostic(def.type, def.part_number).c_str());
    if (effective && ImGui::TreeNode(("Details###details/" + key).c_str())) {
        ImGui::TextWrapped("Source: %s - %s", sourceName(def.source), def.source_path.c_str());
        drawDefinitionDetails(def);
        ImGui::TreePop();
    }
    if (show_definitions)
        drawDefinitions(part, tools);
    return activated;
}

LibraryBrowserWidget::LibraryBrowserWidget(ComponentLibrary &library) : m_library(&library) {}

void LibraryBrowserWidget::revealSaved(const ComponentDefinition &def, std::string feedback) {
    m_picker.reveal(def);
    m_saved_path = def.source_path;
    m_saved_source = def.source;
    m_feedback = std::move(feedback);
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
    if (ImGui::TreeNode("Library roots")) {
        ImGui::TextWrapped("Project: %s", m_roots.project.c_str());
        ImGui::TextWrapped("Global: %s",
                           m_roots.global.empty() ? "Unavailable" : m_roots.global.c_str());
        ImGui::TextWrapped("Built-in (read-only): %s", m_roots.built_in.c_str());
        const char *team_status = "Ready";
        switch (m_roots.team_status) {
        case LibraryScanStatus::Disabled:
            team_status = "Disabled - no folder configured";
            break;
        case LibraryScanStatus::Missing:
            team_status = "Missing - folder not found";
            break;
        case LibraryScanStatus::Empty:
            team_status = "Empty - no part definitions found";
            break;
        case LibraryScanStatus::Invalid:
            team_status = "Invalid - check the folder and Rejected definitions";
            break;
        case LibraryScanStatus::Loaded:
            break;
        }
        ImGui::TextWrapped("Team (read-only): %s", team_status);
        if (!m_roots.team.empty())
            ImGui::TextWrapped("%s", m_roots.team.c_str());
        ImGui::TextWrapped("Publish Team parts through Git, then Refresh the library.");
        if (ImGui::Button("Team settings...") && onTeamSettings)
            onTeamSettings();
        ImGui::TreePop();
    }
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

    m_picker.drawSearch();
    ImGui::Separator();

    const auto parts = m_library->parts();
    const LibraryPartPicker::DefinitionTools drawActions = [this](const ComponentDefinition &def) {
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

    const auto add = [this](const LibraryPart &part) {
        if (onInsert)
            m_feedback = onInsert(*part.effective());
    };
    if (m_picker.hasReveal() && std::none_of(parts.begin(), parts.end(), [this](const auto &part) {
            return std::any_of(
                part.definitions.begin(), part.definitions.end(), [this](const auto *def) {
                    return def->source == m_saved_source && def->source_path == m_saved_path;
                });
        }))
        m_picker.clearReveal();
    if (m_picker.hasQuery() || m_picker.hasReveal()) {
        if (const auto *part = m_picker.drawResults(parts)) {
            if (m_picker.hasReveal()) {
                for (const auto *def : part->definitions) {
                    if (def == part->effective() || def->source != m_saved_source ||
                        def->source_path != m_saved_path)
                        continue;
                    ImGui::Separator();
                    ImGui::TextWrapped("Saved %s copy (not used by Add): %s",
                                       sourceName(def->source), def->source_path.c_str());
                    ImGui::PushID("saved copy");
                    drawActions(*def);
                    drawDefinitionDetails(*def);
                    ImGui::PopID();
                    break;
                }
            }
            if (LibraryPartPicker::drawSelection(*part, "Add", drawActions))
                add(*part);
        }
        if (!m_feedback.empty())
            ImGui::TextWrapped("%s", m_feedback.c_str());
    } else {
        if (!m_feedback.empty())
            ImGui::TextWrapped("%s", m_feedback.c_str());
        if (parts.empty()) {
            ImGui::TextDisabled("No components found.");
            ImGui::TextWrapped(
                "Create a part with New Component... and save it to Project or Global. To add "
                "JSON files instead, use a writable Project or Global library root. Use Library "
                "roots to find the folders or configure a shared Team library. Click "
                "Refresh after adding files outside the app. Built-in parts ship with the app; "
                "manage extension parts in Tools > Extensions...");
        }
        std::map<std::string, std::map<std::string, std::vector<const LibraryPart *>>> grouped;
        for (const auto &part : parts) {
            const auto &def = *part.definitions.front();
            grouped[def.type][part.effective() ? def.manufacturer : ""].push_back(&part);
        }
        for (auto &[type, manufacturers] : grouped) {
            if (ImGui::TreeNode(type.c_str())) {
                for (auto &[manufacturer, defs] : manufacturers) {
                    std::string mfg_label = manufacturer.empty() ? "(Unknown)" : manufacturer;
                    mfg_label += " (" + std::to_string(defs.size()) + ")###" + manufacturer;
                    if (ImGui::TreeNode(mfg_label.c_str())) {
                        for (const auto *part : defs) {
                            const bool selected = m_picker.drawBrowseRow(*part);
                            if (const auto *effective = part->effective())
                                drawActions(*effective);
                            if (selected) {
                                ImGui::PushID(libraryPartKey(*part->definitions.front()).c_str());
                                if (LibraryPartPicker::drawSelection(*part, "Add", {}, false))
                                    add(*part);
                                ImGui::PopID();
                            }
                            drawDefinitions(*part, drawActions);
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
