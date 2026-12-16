#pragma once

#include "component_library.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct LibraryRootsView {
    std::string project;
    std::string global;
    std::string team;
    std::string built_in;
    LibraryScanStatus team_status = LibraryScanStatus::Disabled;
};

// Shared view state for the browser and Properties. Only logical keys survive a frame;
// the catalog can be refreshed or edited without keeping stale definition pointers.
class LibraryPartPicker {
  public:
    using DefinitionTools = std::function<void(const ComponentDefinition &)>;
    void drawSearch(bool focus = false);
    bool hasQuery() const { return !query().empty(); }
    bool hasReveal() const { return !m_revealed.empty(); }
    void reveal(const ComponentDefinition &def);
    void clearReveal();
    bool drawBrowseRow(const LibraryPart &part);
    const LibraryPart *drawResults(const std::vector<LibraryPart> &parts,
                                   std::string_view preferred_type = {},
                                   bool include_other_types = true);
    static bool drawSelection(const LibraryPart &part, const char *action,
                              const DefinitionTools &tools = {}, bool show_definitions = true);

  private:
    std::string_view query() const;
    bool drawRow(const LibraryPart &part, const std::string &label);
    char m_query[256]{};
    std::string m_selected;
    std::string m_revealed;
    bool m_focus_search = false;
    bool m_reset_scroll = false;
};

class LibraryBrowserWidget {
  public:
    explicit LibraryBrowserWidget(ComponentLibrary &library);
    void draw(const char *title, bool *p_open = nullptr);
    void revealSaved(const ComponentDefinition &def, std::string feedback);
    void setRoots(LibraryRootsView roots) { m_roots = std::move(roots); }
    std::function<void()> onTeamSettings;
    std::function<std::string(const ComponentDefinition &)> onInsert;
    std::function<void()> onRefresh;
    std::function<void()> onNewComponent;
    std::function<void(const ComponentDefinition &)> onEditComponent;
    // Invoked only after the user confirms the Delete-part popup.
    std::function<std::string(const ComponentDefinition &)> onDeleteComponent;

  private:
    ComponentLibrary *m_library;
    std::string m_feedback;
    LibraryPartPicker m_picker;
    LibraryRootsView m_roots;
    std::string m_saved_path;
    DefinitionSource m_saved_source = DefinitionSource::Project;
    std::optional<std::pair<DefinitionSource, std::string>> m_delete_pending;
    bool m_delete_open_requested = false;
};

// The browser row's label: optional single-letter scope marker ([G]/[T]/[P];
// built-in rows carry none), the part number and a stable logical part ID.
std::string libraryRowLabel(const ComponentDefinition &def);
