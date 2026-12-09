#pragma once

#include <functional>
#include <string>

class ComponentLibrary;
struct ComponentDefinition;

class LibraryBrowserWidget {
  public:
    explicit LibraryBrowserWidget(ComponentLibrary &library);
    void draw(const char *title, bool *p_open = nullptr);
    std::function<void(const ComponentDefinition &)> onInsert;
    std::function<void()> onRefresh;
    std::function<void()> onNewComponent;
    std::function<void(const ComponentDefinition &)> onEditComponent;
    // Invoked only after the user confirms the Delete-part popup.
    std::function<void(const ComponentDefinition &)> onDeleteComponent;

  private:
    ComponentLibrary *m_library;
    char m_filter_buffer[256] = {};
    const ComponentDefinition *m_delete_pending = nullptr;
    bool m_delete_open_requested = false;
    bool matchesFilter(const ComponentDefinition &def) const;
};

// The browser row's label: optional single-letter scope marker ([G]/[T]/[P];
// built-in rows carry none), then the part number, then the "###" Selectable-ID
// anchor. State ([!]/[DATA]/[DUP]) lives in the tooltip, never in the label.
// UI-free so the unit tests can pin the label format.
std::string libraryRowLabel(const ComponentDefinition &def);
