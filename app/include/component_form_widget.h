// app/include/component_form_widget.h
#pragma once

#include "component_form_model.h"

#include <functional>
#include <string>
#include <vector>

class ComponentLibrary;

class ComponentFormWidget {
  public:
    explicit ComponentFormWidget(ComponentFormModel &model);
    void invalidateAttachmentCheck() { m_checked_path.reset(); }

    // The app owns the async request and applies a result only to the originating draft.
    using RequestOpenFile =
        std::function<bool(std::string title, std::vector<std::string> filters)>;

    // Renders the fields the model shows for the current parameters (see
    // ComponentFormModel::fieldLabel()); returns true only on the frame Save is
    // clicked (disabled while validate() reports issues). A shown field renders
    // its first issue beneath it; whole-definition issues and those of a hidden
    // field render under Save. A shown field's further issues appear only in the
    // issue count beside Save. `dialogs` runs the Browse buttons' file dialogs
    // asynchronously; empty falls back to no dialog.
    bool draw(const ComponentLibrary &library, const std::filesystem::path &root,
              const RequestOpenFile &dialogs, bool dialog_busy);

  private:
    ComponentFormModel *m_model;
    char m_part_number_buf[128] = {};
    char m_manufacturer_buf[128] = {};
    char m_description_buf[256] = {};
    char m_notes_buf[512] = {};
    std::string m_dsa_states_text;
    bool m_buffers_initialized = false;
    std::optional<std::string> m_checked_path;
    SparamAttachmentCheck m_attachment_check;
    void initBuffersOnce();
};
