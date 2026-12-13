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

    // Requests an async open-file dialog. The app owns the dialog request and
    // applies the chosen path to the then-current form model at delivery, so
    // a form closed mid-dialog cannot dangle. `row` is the per-state row the
    // file is for, or -1 for the single S-parameter file.
    using RequestOpenFile =
        std::function<bool(std::string title, std::vector<std::string> filters, int row)>;

    // Renders the fields the model shows for the current parameters (see
    // ComponentFormModel::fieldLabel()); returns true only on the frame Save is
    // clicked (disabled while validate() reports issues). A shown field renders
    // its first issue beneath it; whole-definition issues and those of a hidden
    // field render under Save. A shown field's further issues appear only in the
    // issue count beside Save. `dialogs` runs the Browse buttons' file dialogs
    // asynchronously; empty falls back to no dialog.
    bool draw(const ComponentLibrary &library, const RequestOpenFile &dialogs);

    void setDialogBusy(bool busy) { m_dialog_busy = busy; }

  private:
    void drawSparamStates(const std::vector<ValidationIssue> &issues,
                          const RequestOpenFile &dialogs);

    ComponentFormModel *m_model;
    char m_part_number_buf[128] = {};
    char m_manufacturer_buf[128] = {};
    char m_description_buf[256] = {};
    char m_notes_buf[512] = {};
    bool m_buffers_initialized = false;
    // True while an async file dialog from this form is pending: file pickers and per-state
    // row edits are disabled so a completion cannot land on a row that moved.
    bool m_dialog_busy = false;
    void initBuffersOnce();
};
