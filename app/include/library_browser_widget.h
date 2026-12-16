#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class ComponentLibrary;
struct ComponentDefinition;
struct LibraryPart;
enum class DefinitionSource;

// Shared view state for the browser and Properties. Only logical keys survive a frame;
// the catalog can be refreshed or edited without keeping stale definition pointers.
class LibraryPartPicker {
  public:
    using DefinitionTools = std::function<void(const ComponentDefinition &)>;
    void drawSearch(bool focus = false);
    bool hasQuery() const { return !query().empty(); }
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
    bool m_focus_search = false;
    bool m_reset_scroll = false;
};

class LibraryBrowserWidget {
  public:
    explicit LibraryBrowserWidget(ComponentLibrary &library);
    void draw(const char *title, bool *p_open = nullptr);
    void setFeedback(std::string feedback) { m_feedback = std::move(feedback); }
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
    std::optional<std::pair<DefinitionSource, std::string>> m_delete_pending;
    bool m_delete_open_requested = false;
};

// The browser row's label: optional single-letter scope marker ([G]/[T]/[P];
// built-in rows carry none), the part number and a stable logical part ID.
std::string libraryRowLabel(const ComponentDefinition &def);
