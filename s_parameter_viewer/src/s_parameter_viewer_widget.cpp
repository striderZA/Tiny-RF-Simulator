#include "s_parameter_viewer_widget.h"

#include "imgui.h"
#include "implot.h"

#include <algorithm>
#include <cmath>

namespace {

// A stable hue per trace colour slot. Toggling never reassigns a slot, so a trace keeps the
// colour it was given when its component was added.
ImVec4 colorForSlot(int slot) {
    const float hue = std::fmod(0.05f + static_cast<float>(slot) * 0.61803398875f, 1.0f);
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    ImGui::ColorConvertHSVtoRGB(hue, 0.65f, 0.95f, r, g, b);
    return ImVec4(r, g, b, 1.0f);
}

} // namespace

SParameterViewerWidget::SParameterViewerWidget(SParameterViewerModel &model) : m_model(model) {}

void SParameterViewerWidget::setSources(std::vector<Source> sources) {
    m_sources = std::move(sources);
    if (m_sources.empty())
        m_selected_source = 0;
    else
        m_selected_source =
            std::clamp(m_selected_source, 0, static_cast<int>(m_sources.size()) - 1);
}

void SParameterViewerWidget::draw(const char *title, bool *p_open) {
    m_legend_entries = m_model.legendEntries();

    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }

    ImGui::TextWrapped("Overlay the S-parameter files linked to library parts and placed "
                       "components. Clear a box to hide a trace; the component and its "
                       "colours stay in the list.");

    if (m_sources.empty()) {
        ImGui::TextDisabled("No components with a linked S-parameter file.");
    } else {
        ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - 76.0f));
        const Source &selected = m_sources[static_cast<std::size_t>(m_selected_source)];
        if (ImGui::BeginCombo("##sparam_source", selected.label.c_str())) {
            for (int i = 0; i < static_cast<int>(m_sources.size()); ++i) {
                const Source &source = m_sources[static_cast<std::size_t>(i)];
                const bool already_added = m_model.contains(source.key);
                if (ImGui::Selectable(source.label.c_str(), i == m_selected_source))
                    m_selected_source = i;
                if (already_added) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(added)");
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        const bool already_added = m_model.contains(selected.key);
        ImGui::BeginDisabled(already_added);
        if (ImGui::Button("Add", ImVec2(70.0f, 0.0f))) {
            const auto result = m_model.addComponent(selected.key, selected.label, selected.path);
            if (result == SParameterViewerModel::AddResult::LoadFailed) {
                m_add_error = "Could not load S-parameters from " + selected.path;
            } else if (result == SParameterViewerModel::AddResult::Added) {
                m_add_error.clear();
            }
        }
        ImGui::EndDisabled();
        if (!m_add_error.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.20f, 1.0f), "%s", m_add_error.c_str());
    }

    ImGui::Separator();

    if (m_model.components().empty()) {
        ImGui::TextDisabled("Add a component to compare its S-parameters.");
        ImGui::End();
        return;
    }

    std::string remove_key;
    for (const auto &component : m_model.components()) {
        ImGui::PushID(component.key.c_str());
        bool component_visible = component.visible;
        if (ImGui::Checkbox("##component_visible", &component_visible))
            m_model.setComponentVisible(component.key, component_visible);
        ImGui::SameLine();
        ImGui::TextUnformatted(component.label.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove"))
            remove_key = component.key;

        ImGui::Indent(24.0f);
        for (const auto &trace : component.traces) {
            ImGui::PushID(trace.index);
            ImGui::ColorButton("##trace_color", colorForSlot(trace.color_slot),
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoAlpha,
                               ImVec2(12.0f, 12.0f));
            ImGui::SameLine();
            bool trace_visible = trace.visible;
            if (ImGui::Checkbox(trace.label.c_str(), &trace_visible))
                m_model.setParameterVisible(component.key, trace.index, trace_visible);
            ImGui::PopID();
        }
        ImGui::Unindent(24.0f);
        ImGui::PopID();
    }
    if (!remove_key.empty())
        m_model.removeComponent(remove_key);

    ImGui::Separator();

    if (m_model.visibleEntries().empty()) {
        ImGui::TextDisabled("No visible traces. Enable a component or an S-parameter above.");
        ImGui::End();
        return;
    }

    if (ImPlot::BeginPlot("S-Parameters", ImVec2(-1.0f, -1.0f))) {
        ImPlot::SetupAxes("Frequency (Hz)", "Magnitude (dB)", ImPlotAxisFlags_AutoFit,
                          ImPlotAxisFlags_AutoFit);
        ImPlot::SetupLegend(ImPlotLocation_NorthEast);
        for (const auto &component : m_model.components()) {
            if (!component.visible)
                continue;
            for (const auto &trace : component.traces) {
                if (!trace.visible)
                    continue;
                const std::string label = component.label + " \xC2\xB7 " + trace.label;
                ImPlot::PlotLine(label.c_str(), trace.frequencies_Hz.data(),
                                 trace.magnitude_dB.data(),
                                 static_cast<int>(trace.frequencies_Hz.size()),
                                 {ImPlotProp_LineColor, colorForSlot(trace.color_slot),
                                  ImPlotProp_LineWeight, 1.5f});
            }
        }
        ImPlot::EndPlot();
    }

    ImGui::End();
}
