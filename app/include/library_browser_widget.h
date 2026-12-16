#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>

class ComponentLibrary;
struct ComponentDefinition;
struct LibraryPart;
enum class DefinitionSource;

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
    char m_filter_buffer[256] = {};
    std::optional<std::pair<DefinitionSource, std::string>> m_delete_pending;
    bool m_delete_open_requested = false;
    bool matchesFilter(const ComponentDefinition &def) const;
};

// The browser row's label: optional single-letter scope marker ([G]/[T]/[P];
// built-in rows carry none), the part number and a stable logical part ID.
std::string libraryRowLabel(const ComponentDefinition &def);
void showLibraryPartTooltip(const LibraryPart &part);
