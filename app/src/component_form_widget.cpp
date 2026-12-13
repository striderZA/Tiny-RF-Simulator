// app/src/component_form_widget.cpp
#include "component_form_widget.h"
#include "component_library.h"
#include "file_dialog_service.h"
#include <algorithm>
#include <cstring>
#include <imgui.h>
#include <optional>

namespace {
const std::vector<std::string> kSparamFilters = {"S-parameter Files",
                                                 "*.s2p *.s3p *.s4p *.s5p *.s6p *.s7p *.s8p *.s9p"};
} // namespace

ComponentFormWidget::ComponentFormWidget(ComponentFormModel &model) : m_model(&model) {}

void ComponentFormWidget::initBuffersOnce() {
    if (m_buffers_initialized)
        return;
    std::strncpy(m_part_number_buf, m_model->partNumber().c_str(), sizeof(m_part_number_buf) - 1);
    std::strncpy(m_manufacturer_buf, m_model->manufacturer().c_str(),
                 sizeof(m_manufacturer_buf) - 1);
    std::strncpy(m_description_buf, m_model->description().c_str(), sizeof(m_description_buf) - 1);
    std::strncpy(m_notes_buf, m_model->notes().c_str(), sizeof(m_notes_buf) - 1);
    m_buffers_initialized = true;
}

void ComponentFormWidget::drawSparamStates(const std::vector<ValidationIssue> &issues,
                                           const RequestOpenFile &dialogs) {
    ImGui::TextUnformatted("Per-state S-parameter files");
    ImGui::TextDisabled("Each code uses its own file. A code with no file has no response.");
    // Row edits are applied after the loop, so a removed row never shifts the rows drawn after it.
    std::optional<std::size_t> remove_row;
    const auto &rows = m_model->sparamStates();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        int code = rows[i].code;
        ImGui::SetNextItemWidth(90.0f);
        if (ImGui::InputInt("Code", &code, 1, 8))
            m_model->setSparamStateCode(i, code);
        ImGui::SameLine();
        if (ImGui::Button("Browse...") && dialogs)
            dialogs("Select S-parameter file", kSparamFilters, static_cast<int>(i));
        ImGui::SameLine();
        if (ImGui::Button("Remove"))
            remove_row = i;
        const std::string shown = !rows[i].source_path.empty() ? rows[i].source_path
                                  : rows[i].file_name.empty()  ? std::string("(none)")
                                                               : rows[i].file_name;
        ImGui::TextWrapped("%s", shown.c_str());
        ImGui::PopID();
    }
    if (remove_row)
        m_model->removeSparamState(*remove_row);
    if (ImGui::Button("Add state"))
        m_model->addSparamState();
    if (const auto issue =
            std::find_if(issues.begin(), issues.end(),
                         [](const ValidationIssue &i) { return i.field == "sparam_states"; });
        issue != issues.end())
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", issue->message.c_str());
}

bool ComponentFormWidget::draw(const ComponentLibrary &library, const RequestOpenFile &dialogs) {
    initBuffersOnce();
    auto issues = m_model->validate(library);
    auto issue_for = [&](const std::string &key) -> const ValidationIssue * {
        for (auto &i : issues)
            if (i.field == key)
                return &i;
        return nullptr;
    };

    if (ImGui::InputText("Part Number", m_part_number_buf, sizeof(m_part_number_buf)))
        m_model->setPartNumber(m_part_number_buf);
    if (const auto *issue = issue_for("part_number"))
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", issue->message.c_str());
    if (ImGui::InputText("Manufacturer", m_manufacturer_buf, sizeof(m_manufacturer_buf)))
        m_model->setManufacturer(m_manufacturer_buf);
    if (ImGui::InputText("Description", m_description_buf, sizeof(m_description_buf)))
        m_model->setDescription(m_description_buf);
    if (ImGui::InputTextMultiline("Notes", m_notes_buf, sizeof(m_notes_buf)))
        m_model->setNotes(m_notes_buf);

    ImGui::BeginDisabled(m_dialog_busy);
    if (m_model->descriptor().supports_sparam_file) {
        ImGui::TextUnformatted("S-parameter File");
        ImGui::SameLine();
        ImGui::TextDisabled("%s", m_model->sparamSourcePath().empty()
                                      ? "(none)"
                                      : m_model->sparamSourcePath().c_str());
        ImGui::SameLine();
        if (ImGui::Button("Browse...")) {
            if (dialogs)
                dialogs("Select S-parameter file", kSparamFilters, -1);
        }
    }
    if (m_model->descriptor().supports_sparam_states)
        drawSparamStates(issues, dialogs);
    ImGui::EndDisabled();

    ImGui::Separator();

    for (const auto &field : m_model->descriptor().fields) {
        const auto field_label = m_model->fieldLabel(field);
        if (!field_label)
            continue;
        ImGui::PushID(field.key.c_str());
        std::string label = *field_label;
        if (!field.unit.empty())
            label += " (" + field.unit + ")";

        switch (field.kind) {
        case FieldKind::Number: {
            double v = m_model->parameter(field.key).is_number()
                           ? m_model->parameter(field.key).get<double>()
                           : 0.0;
            if (ImGui::InputDouble(label.c_str(), &v))
                m_model->setParameter(field.key, v);
            break;
        }
        case FieldKind::Bool: {
            bool v = m_model->parameter(field.key).is_boolean()
                         ? m_model->parameter(field.key).get<bool>()
                         : false;
            if (ImGui::Checkbox(label.c_str(), &v))
                m_model->setParameter(field.key, v);
            break;
        }
        case FieldKind::String: {
            char buf[256] = {};
            auto current = m_model->parameter(field.key);
            if (current.is_string())
                std::strncpy(buf, current.get<std::string>().c_str(), sizeof(buf) - 1);
            if (ImGui::InputText(label.c_str(), buf, sizeof(buf)))
                m_model->setParameter(field.key, std::string(buf));
            break;
        }
        case FieldKind::Enum: {
            auto current = m_model->parameter(field.key);
            std::string current_s = current.is_string() ? current.get<std::string>() : "";
            if (ImGui::BeginCombo(label.c_str(), current_s.c_str())) {
                for (const auto &opt : field.enum_values) {
                    bool selected = (opt == current_s);
                    if (ImGui::Selectable(opt.c_str(), selected))
                        m_model->setParameter(field.key, opt);
                }
                ImGui::EndCombo();
            }
            break;
        }
        case FieldKind::FilePath: {
            ImGui::TextUnformatted(label.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("%s", m_model->sparamSourcePath().empty()
                                          ? "(none)"
                                          : m_model->sparamSourcePath().c_str());
            ImGui::SameLine();
            if (ImGui::Button("Browse...")) {
                if (dialogs)
                    dialogs("Select S-parameter file", kSparamFilters, -1);
            }
            break;
        }
        }

        if (!field.help.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", field.help.c_str());

        if (const auto *issue = issue_for(field.key)) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", issue->message.c_str());
        }
        ImGui::PopID();
    }

    ImGui::Separator();

    bool valid = issues.empty();
    ImGui::BeginDisabled(!valid);
    bool save_clicked = ImGui::Button("Save");
    ImGui::EndDisabled();
    if (!valid) {
        ImGui::SameLine();
        ImGui::TextDisabled("(%zu issue%s)", issues.size(), issues.size() == 1 ? "" : "s");
    }
    // Whole-definition issues (no specific field), and issues of a field the
    // current parameters hide, surface under the Save button: an inline message
    // under a hidden field would never be seen. The per-state block shows its own issue inline.
    const auto shown_inline = [&](const std::string &key) {
        if (key == "part_number" || key == "sparam_states")
            return true;
        for (const auto &field : m_model->descriptor().fields)
            if (field.key == key)
                return m_model->fieldLabel(field).has_value();
        return false;
    };
    for (const auto &issue : issues) {
        if (!shown_inline(issue.field))
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", issue.message.c_str());
    }
    return save_clicked;
}
