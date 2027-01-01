#include "s_parameter_viewer_widget.h"

#include "imgui.h"
#include "implot.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <numbers>
#include <string>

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

// Marker colors stay distinct from the trace colours so a marker is never mistaken for a trace.
// Same palette as the spectrum analyzer's markers.
const ImVec4 kMarkerColors[SParameterMarkerModel::kMaxMarkers] = {
    ImVec4(1.00f, 0.85f, 0.20f, 1.0f), // M1 yellow (reference)
    ImVec4(0.95f, 0.35f, 0.85f, 1.0f), // M2 magenta
    ImVec4(0.30f, 0.85f, 1.00f, 1.0f), // M3 cyan
    ImVec4(1.00f, 0.35f, 0.35f, 1.0f), // M4 red
};
const char *const kMarkerNames[SParameterMarkerModel::kMaxMarkers] = {"M1", "M2", "M3", "M4"};

// Shortens text with a trailing "..." when it would exceed max_width, keeping the column
// width unchanged on a narrow panel. The full text stays in the hover tooltip.
std::string elidedText(const std::string &text, float max_width) {
    if (max_width <= 0.0f || ImGui::CalcTextSize(text.c_str()).x <= max_width)
        return text;
    const char *const suffix = "...";
    const float suffix_width = ImGui::CalcTextSize(suffix).x;
    if (suffix_width >= max_width)
        return std::string{};
    std::size_t low = 0;
    std::size_t high = text.size();
    while (low < high) {
        const std::size_t middle = (low + high + 1) / 2;
        std::string candidate = text.substr(0, middle) + suffix;
        if (ImGui::CalcTextSize(candidate.c_str()).x <= max_width)
            low = middle;
        else
            high = middle - 1;
    }
    std::size_t end = low;
    while (end > 0 && (static_cast<unsigned char>(text[end - 1]) & 0xC0) == 0x80)
        --end;
    return text.substr(0, end) + suffix;
}

// ImPlotGetter for a reflection trace's complex samples: plots (Re Gamma, Im Gamma) without
// copying the trace into separate real/imaginary arrays.
ImPlotPoint gammaPoint(int idx, void *data) {
    const auto &gamma = *static_cast<const std::vector<std::complex<double>> *>(data);
    const auto point = gamma[static_cast<std::size_t>(idx)];
    return ImPlotPoint(point.real(), point.imag());
}

// Draws the impedance Smith chart grid (unit circle, constant-resistance circles, and
// constant-reactance arcs) inside the current plot, before the reflection traces.
void drawSmithGrid() {
    ImDrawList *draw_list = ImPlot::GetPlotDrawList();
    ImPlot::PushPlotClipRect();

    const ImPlotStyle &style = ImPlot::GetStyle();
    ImVec4 grid = style.Colors[ImPlotCol_AxisGrid];
    grid.w = std::max(grid.w, 0.45f);
    const ImU32 grid_col = ImGui::ColorConvertFloat4ToU32(grid);
    ImVec4 axis = style.Colors[ImPlotCol_AxisText];
    axis.w = std::max(axis.w * 0.55f, 0.35f);
    const ImU32 axis_col = ImGui::ColorConvertFloat4ToU32(axis);

    constexpr int kSegments = 96;
    const auto segment = [&](double x0, double y0, double x1, double y1, ImU32 col) {
        draw_list->AddLine(ImPlot::PlotToPixels(x0, y0), ImPlot::PlotToPixels(x1, y1), col, 1.0f);
    };

    // Constant-resistance circles: center r/(1+r) on the real axis, radius 1/(1+r).
    for (double r : {0.2, 0.5, 1.0, 2.0, 5.0}) {
        const double center = r / (1.0 + r);
        const double radius = 1.0 / (1.0 + r);
        double prev_x = center + radius;
        double prev_y = 0.0;
        for (int i = 1; i <= kSegments; ++i) {
            const double angle = 2.0 * std::numbers::pi * i / kSegments;
            const double x = center + radius * std::cos(angle);
            const double y = radius * std::sin(angle);
            segment(prev_x, prev_y, x, y, grid_col);
            prev_x = x;
            prev_y = y;
        }
    }

    // Constant-reactance arcs: Gamma = (z-1)/(z+1) for z = r + jx, r from 0 to infinity.
    constexpr int kArcSegments = 64;
    for (double reactance_abs : {0.2, 0.5, 1.0, 2.0, 5.0}) {
        for (int sign = -1; sign <= 1; sign += 2) {
            const double reactance = sign * reactance_abs;
            bool have_prev = false;
            double prev_x = 0.0;
            double prev_y = 0.0;
            for (int i = 0; i <= kArcSegments; ++i) {
                const double t = static_cast<double>(i) / kArcSegments;
                const double r = std::tan(t * (std::numbers::pi * 0.5 - 1e-4));
                const std::complex<double> gamma = (std::complex<double>(r, reactance) - 1.0) /
                                                   (std::complex<double>(r, reactance) + 1.0);
                if (have_prev)
                    segment(prev_x, prev_y, gamma.real(), gamma.imag(), grid_col);
                prev_x = gamma.real();
                prev_y = gamma.imag();
                have_prev = true;
            }
        }
    }

    // Unit circle (r = 0), drawn slightly stronger than the inner grid, and the real axis.
    double prev_x = 1.0;
    double prev_y = 0.0;
    for (int i = 1; i <= kSegments; ++i) {
        const double angle = 2.0 * std::numbers::pi * i / kSegments;
        const double x = std::cos(angle);
        const double y = std::sin(angle);
        segment(prev_x, prev_y, x, y, axis_col);
        prev_x = x;
        prev_y = y;
    }
    segment(-1.0, 0.0, 1.0, 0.0, axis_col);

    ImPlot::PopPlotClipRect();
}

} // namespace

SParameterViewerWidget::SParameterViewerWidget(SParameterViewerModel &model) : m_model(model) {}

void SParameterViewerWidget::setPlotMode(PlotMode mode) {
    if (mode == m_plot_mode)
        return;
    const bool was_smith = m_plot_mode == PlotMode::SmithChart;
    const bool is_smith = mode == PlotMode::SmithChart;
    m_plot_mode = mode;
    if (is_smith) {
        m_smith_view_pending = true;
        m_zoom.active = false;
    } else if (was_smith) {
        m_smith_zoom.active = false;
        if (m_zoom_set)
            m_zoom_pending = true;
    }
}

SParameterViewerModel::AddResult SParameterViewerWidget::addSource(const std::string &key,
                                                                   const std::string &label,
                                                                   const std::string &filepath) {
    const SParameterViewerModel::AddResult result = m_model.addComponent(key, label, filepath);
    if (result == SParameterViewerModel::AddResult::LoadFailed)
        m_add_error = "Could not load S-parameters from " + filepath;
    else if (result == SParameterViewerModel::AddResult::AlreadyAdded)
        m_add_error = "Already added: " + label;
    else
        m_add_error.clear();
    return result;
}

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
                       "components, or add any Touchstone file. Clear a box to hide a trace; "
                       "the component and its colours stay in the list.");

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
        if (ImGui::Button("Add", ImVec2(70.0f, 0.0f)))
            addSource(selected.key, selected.label, selected.path);
        ImGui::EndDisabled();
    }
    if (ImGui::Button("Add File...")) {
        if (onAddFile)
            onAddFile();
    }
    m_add_file_button_cx = 0.5f * (ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x);
    m_add_file_button_cy = 0.5f * (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y);
    if (!m_add_error.empty())
        ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.20f, 1.0f), "%s", m_add_error.c_str());

    ImGui::Separator();

    if (m_model.components().empty()) {
        ImGui::TextDisabled("Add a component to compare its S-parameters.");
        ImGui::End();
        return;
    }

    std::string remove_key;
    // Each component is one horizontal column, so several stages fit side by side. A column
    // joins the current row while it fits the panel's width, otherwise it wraps to a fresh
    // row: the panel shows no horizontal scrollbar, so an overflow would be unreachable.
    // Trace toggles stack inside the column.
    const ImGuiStyle &style = ImGui::GetStyle();
    ComponentListLayout &layout = m_last_component_list_layout;
    layout = ComponentListLayout{};
    int row_count = 0;
    float row_used_right = 0.0f;
    float row_content_right = 0.0f;
    for (const auto &component : m_model.components()) {
        const float content_start_x = ImGui::GetCursorScreenPos().x;
        // Band coverage line: band plus the canonical provenance tag, with ports, reference
        // impedance, and header metadata in its hover tooltip.
        const std::string coverage =
            component.file_info.loaded
                ? touchstoneBandText(component.file_info.frequency_min_Hz,
                                     component.file_info.frequency_max_Hz) +
                      " - " + touchstoneOriginName(component.file_info.origin)
                : std::string{};
        // The column's own width: the widest trace label, the indent, and the header row
        // (visible checkbox, label, Remove button) with the spacing between. The coverage line
        // is elided to the header row's width so a long band and provenance tag never widen
        // the column.
        float column_width = 0.0f;
        for (const auto &trace : component.traces)
            column_width = std::max(column_width, ImGui::CalcTextSize(trace.label.c_str()).x);
        column_width += 24.0f + style.ItemSpacing.x + ImGui::GetFrameHeight() +
                        style.ItemInnerSpacing.x + ImGui::CalcTextSize(component.label.c_str()).x +
                        style.ItemSpacing.x + ImGui::CalcTextSize("Remove").x + 4.0f;
        const bool first_on_row = row_used_right <= content_start_x;
        if (!first_on_row) {
            if (row_content_right - row_used_right - style.ItemSpacing.x >= column_width)
                ImGui::SameLine();
            else
                ++row_count;
        }
        const float column_x = ImGui::GetCursorScreenPos().x - content_start_x;
        const float column_y = ImGui::GetCursorScreenPos().y;

        const float group_start_x = ImGui::GetCursorScreenPos().x;
        ImGui::PushID(component.key.c_str());
        ImGui::BeginGroup();
        bool component_visible = component.visible;
        if (ImGui::Checkbox("##component_visible", &component_visible))
            m_model.setComponentVisible(component.key, component_visible);
        ImGui::SameLine();
        ImGui::TextUnformatted(component.label.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove"))
            remove_key = component.key;
        const float header_width = ImGui::GetItemRectMax().x - group_start_x;
        if (!coverage.empty()) {
            ImGui::TextDisabled("%s", elidedText(coverage, header_width).c_str());
            if (ImGui::IsItemHovered()) {
                std::string tooltip =
                    std::string(touchstoneOriginLabel(component.file_info.origin)) + "\n" +
                    touchstoneCoverageText(component.file_info);
                const std::string header = touchstoneHeaderText(component.file_info.header);
                if (!header.empty())
                    tooltip += "\n" + header;
                ImGui::SetTooltip("%s", tooltip.c_str());
            }
        }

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
        ImGui::EndGroup();
        ImGui::PopID();

        layout.columns.push_back({static_cast<int>(layout.columns.size()), column_x, column_y,
                                  ImGui::GetItemRectSize().x});
        row_used_right = ImGui::GetItemRectMax().x;
        if (first_on_row)
            row_content_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    }
    layout.row_count = std::max(1, row_count + 1);
    if (!remove_key.empty())
        m_model.removeComponent(remove_key);

    ImGui::Separator();

    // Marker readout source: cleared each frame, then filled by the first visible trace the
    // plot draws, so hiding or removing it retargets the readout.
    m_readout_freqs.clear();
    m_readout_magnitude.clear();
    m_readout_phase.clear();
    m_last_plotted_values.clear();
    m_readout_label.clear();

    if (m_model.visibleEntries().empty()) {
        ImGui::TextDisabled("No visible traces. Enable a component or an S-parameter above.");
        ImGui::End();
        return;
    }

    int plot_mode = static_cast<int>(m_plot_mode);
    const char *const plot_modes[] = {"Magnitude (dB)",   "Phase (deg)", "Group delay (s)",
                                      "Return loss (dB)", "VSWR",        "Smith chart"};
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::Combo("Plot", &plot_mode, plot_modes, IM_ARRAYSIZE(plot_modes)))
        setPlotMode(static_cast<PlotMode>(plot_mode));
    const bool smith_chart = m_plot_mode == PlotMode::SmithChart;
    const char *y_label = m_plot_mode == PlotMode::Magnitude    ? "Magnitude (dB)"
                          : m_plot_mode == PlotMode::Phase      ? "Phase (deg)"
                          : m_plot_mode == PlotMode::GroupDelay ? "Group delay (s)"
                          : m_plot_mode == PlotMode::ReturnLoss ? "Return loss (dB)"
                                                                : "VSWR";
    m_last_smith_trace_count = 0;

    // Return loss, VSWR, and the Smith chart draw reflection traces only; the Smith chart is
    // limited to 1- and 2-port files, whose reflection modes are a single reflection port or
    // S11/S22. When none are visible, say so after the selector so the user can switch back.
    const auto plottable = [this, smith_chart](const SParameterViewerModel::Component &component,
                                               const SParameterViewerModel::Trace &trace) {
        if (!component.visible || !trace.visible)
            return false;
        if (m_plot_mode == PlotMode::ReturnLoss || m_plot_mode == PlotMode::VSWR)
            return trace.reflection;
        if (smith_chart)
            return component.num_ports >= 1 && component.num_ports <= 2 && trace.reflection;
        return true;
    };
    bool any_plottable = false;
    for (const auto &component : m_model.components()) {
        for (const auto &trace : component.traces) {
            if (plottable(component, trace)) {
                any_plottable = true;
                break;
            }
        }
        if (any_plottable)
            break;
    }
    if (!any_plottable) {
        ImGui::TextDisabled(smith_chart
                                ? "No visible 1- or 2-port reflection traces for the Smith chart."
                                : "No visible reflection traces for this plot mode.");
        ImGui::End();
        return;
    }

    // Pan with the middle mouse button: left drag stays free for the zoom band. The input map
    // is context-global, so the previous Pan button is restored after EndPlot so another plot
    // in the same frame keeps its own.
    ImPlotInputMap &input = ImPlot::GetInputMap();
    const ImGuiMouseButton previous_pan = input.Pan;
    input.Pan = ImGuiMouseButton_Middle;

    ImVec2 plot_size(-1.0f, -1.0f);
    if (smith_chart) {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float side = std::max(120.0f, std::min(avail.x, avail.y));
        plot_size = ImVec2(side, side);
    }

    if (ImPlot::BeginPlot("S-Parameters", plot_size)) {
        if (smith_chart) {
            // ImPlot fits the axes to the data on a left double-click by default; lock both
            // axes on that frame so the square complex-plane view (and the unit circle) holds.
            const bool fit_double_click = ImGui::IsMouseDoubleClicked(input.Fit);
            const ImPlotAxisFlags smith_axis_flags =
                ImPlotAxisFlags_NoDecorations |
                (fit_double_click ? ImPlotAxisFlags_Lock : ImPlotAxisFlags_None);
            ImPlot::SetupAxes(nullptr, nullptr, smith_axis_flags, smith_axis_flags);
            if (m_smith_view_pending) {
                ImPlot::SetupAxisLimits(ImAxis_X1, m_smith_x_min, m_smith_x_max, ImPlotCond_Always);
                ImPlot::SetupAxisLimits(ImAxis_Y1, m_smith_y_min, m_smith_y_max, ImPlotCond_Always);
                m_smith_view_pending = false;
            }
            ImPlot::SetupLegend(ImPlotLocation_NorthEast);
            ImPlot::SetupFinish();
            const ImPlotRect limits = ImPlot::GetPlotLimits();
            m_last_smith_view = {limits.X.Min, limits.X.Max, limits.Y.Min, limits.Y.Max};
            const ImVec2 plot_pos = ImPlot::GetPlotPos();
            const ImVec2 plot_area = ImPlot::GetPlotSize();
            m_smith_plot_center_x = plot_pos.x + 0.5f * plot_area.x;
            m_smith_plot_center_y = plot_pos.y + 0.5f * plot_area.y;
            drawSmithGrid();

            const SParameterViewerModel::Trace *first_trace = nullptr;
            for (const auto &component : m_model.components()) {
                for (const auto &trace : component.traces) {
                    if (!plottable(component, trace) || trace.gamma.empty())
                        continue;
                    const std::string label = component.label + " \xC2\xB7 " + trace.label;
                    ImPlotSpec spec;
                    spec.LineColor = colorForSlot(trace.color_slot);
                    spec.LineWeight = 1.5f;
                    ImPlot::PlotLineG(label.c_str(), gammaPoint,
                                      const_cast<std::vector<std::complex<double>> *>(&trace.gamma),
                                      static_cast<int>(trace.gamma.size()), spec);
                    ++m_last_smith_trace_count;
                    // Marker readout source: the first plotted reflection trace.
                    if (first_trace == nullptr && !trace.frequencies_Hz.empty()) {
                        first_trace = &trace;
                        m_readout_freqs = trace.frequencies_Hz;
                        m_readout_magnitude = trace.magnitude_dB;
                        m_readout_phase = trace.phase_deg;
                        m_readout_label = label;
                    }
                }
            }
            if (first_trace != nullptr && m_markers.anyEnabled())
                drawSmithMarkersOnPlot(*first_trace);

            // Drag-to-zoom on the complex plane: the applied zoom is a square in data units
            // centered on the drag box, using the larger side; the highlight draws that same
            // square. Middle-button pan and wheel zoom remain ImPlot's.
            if (ImPlot::IsPlotHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                const ImPlotPoint p = ImPlot::GetPlotMousePos();
                m_smith_zoom.active = true;
                m_smith_zoom.start_real = m_smith_zoom.end_real = p.x;
                m_smith_zoom.start_imag = m_smith_zoom.end_imag = p.y;
            }
            if (m_smith_zoom.active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const ImPlotPoint p = ImPlot::GetPlotMousePos();
                m_smith_zoom.end_real = p.x;
                m_smith_zoom.end_imag = p.y;
            }
            if (m_smith_zoom.active) {
                const double span =
                    std::max(std::abs(m_smith_zoom.end_real - m_smith_zoom.start_real),
                             std::abs(m_smith_zoom.end_imag - m_smith_zoom.start_imag));
                const double center_real = 0.5 * (m_smith_zoom.start_real + m_smith_zoom.end_real);
                const double center_imag = 0.5 * (m_smith_zoom.start_imag + m_smith_zoom.end_imag);
                const double half = 0.5 * span;
                const ImVec2 p1 = ImPlot::PlotToPixels(center_real - half, center_imag - half);
                const ImVec2 p2 = ImPlot::PlotToPixels(center_real + half, center_imag + half);
                m_smith_zoom.box_px = std::max(std::abs(p2.x - p1.x), std::abs(p2.y - p1.y));
                if (m_smith_zoom.box_px > 5.0) {
                    ImPlot::PushPlotClipRect();
                    ImPlot::GetPlotDrawList()->AddRectFilled(
                        ImVec2(std::min(p1.x, p2.x), std::min(p1.y, p2.y)),
                        ImVec2(std::max(p1.x, p2.x), std::max(p1.y, p2.y)),
                        IM_COL32(100, 150, 255, 40));
                    ImPlot::PopPlotClipRect();
                }
            }
        } else {
            // A zoom range fixes the x axis; without one both axes AutoFit. The range is
            // applied ImPlotCond_Always once, on the frame the zoom lands, then the axis stays
            // unlocked so middle-button panning and scroll zoom work inside it. Reset Zoom
            // clears the range and returns to AutoFit. Y always AutoFit: the zoom is limited
            // to the frequency axis.
            const ImPlotAxisFlags x_flags =
                m_zoom_set ? ImPlotAxisFlags_None : ImPlotAxisFlags_AutoFit;
            ImPlot::SetupAxes("Frequency (Hz)", y_label, x_flags, ImPlotAxisFlags_AutoFit);
            if (m_zoom_set && m_zoom_pending) {
                ImPlot::SetupAxisLimits(ImAxis_X1, m_zoom_range_lo, m_zoom_range_hi,
                                        ImPlotCond_Always);
                m_zoom_pending = false;
            }
            ImPlot::SetupLegend(ImPlotLocation_NorthEast);
            ImPlot::SetupFinish();

            for (const auto &component : m_model.components()) {
                for (const auto &trace : component.traces) {
                    if (!plottable(component, trace))
                        continue;
                    const std::string label = component.label + " \xC2\xB7 " + trace.label;
                    const std::vector<double> &plotted_ref =
                        m_plot_mode == PlotMode::Magnitude    ? trace.magnitude_dB
                        : m_plot_mode == PlotMode::Phase      ? trace.phase_deg
                        : m_plot_mode == PlotMode::GroupDelay ? trace.group_delay_s
                        : m_plot_mode == PlotMode::ReturnLoss ? trace.return_loss_dB
                                                              : trace.vswr;
                    const std::vector<double> *plotted = &plotted_ref;
                    std::vector<double> sanitized;
                    ImPlotSpec spec;
                    spec.LineColor = colorForSlot(trace.color_slot);
                    spec.LineWeight = 1.5f;
                    if (m_plot_mode == PlotMode::VSWR) {
                        // VSWR is undefined (infinite) for |Gamma| >= 1: draw a gap instead
                        // of feeding infinity to the plot scale and polyline renderer.
                        const bool has_non_finite =
                            std::any_of(plotted_ref.begin(), plotted_ref.end(),
                                        [](double value) { return !std::isfinite(value); });
                        if (has_non_finite) {
                            sanitized = plotted_ref;
                            for (double &value : sanitized)
                                if (!std::isfinite(value))
                                    value = std::numeric_limits<double>::quiet_NaN();
                            plotted = &sanitized;
                            spec.Flags = ImPlotLineFlags_SkipNaN;
                        }
                    }
                    ImPlot::PlotLine(label.c_str(), trace.frequencies_Hz.data(), plotted->data(),
                                     static_cast<int>(trace.frequencies_Hz.size()), spec);
                    // Marker readout source: the first plotted trace's axis and values.
                    // Markers read one shared axis, like the analyzer's combined readout axis.
                    if (m_readout_freqs.empty() && !trace.frequencies_Hz.empty()) {
                        m_readout_freqs = trace.frequencies_Hz;
                        m_readout_magnitude = trace.magnitude_dB;
                        m_readout_phase = trace.phase_deg;
                        m_last_plotted_values = *plotted;
                        m_readout_label = label;
                    }
                }
            }

            // Markers overlay the magnitude trace; a grabbed marker line must not also start
            // the drag-to-zoom band. They are hidden on the phase and group-delay plots,
            // whose vertical scale is not dB.
            const bool marker_tool_active =
                m_plot_mode == PlotMode::Magnitude && drawMarkersOnPlot();

            // Drag-to-zoom: a left-drag band limits the frequency axis, the y range stays
            // AutoFit. Same interaction as the spectrum analyzer.
            if (ImPlot::IsPlotHovered() && !marker_tool_active &&
                ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                ImPlotPoint p = ImPlot::GetPlotMousePos();
                m_zoom.active = true;
                m_zoom.start_freq_Hz = p.x;
                m_zoom.end_freq_Hz = p.x;
            }
            if (m_zoom.active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                ImPlotPoint p = ImPlot::GetPlotMousePos();
                m_zoom.end_freq_Hz = p.x;
            }
            if (m_zoom.active) {
                const double x1 = m_zoom.start_freq_Hz;
                const double x2 = m_zoom.end_freq_Hz;
                ImPlotPoint p1p = ImPlot::PlotToPixels(x1, 0.0);
                ImPlotPoint p2p = ImPlot::PlotToPixels(x2, 0.0);
                // The release gate compares pixels while the plot is still current; after
                // EndPlot, PlotToPixels is not valid.
                m_zoom.band_px = std::abs(p2p.x - p1p.x);
                if (m_zoom.band_px > 5.0) {
                    ImPlotRect range = ImPlot::GetPlotLimits();
                    ImPlotPoint p1 = ImPlot::PlotToPixels(x1, range.Y.Min);
                    ImPlotPoint p2 = ImPlot::PlotToPixels(x2, range.Y.Max);
                    ImPlot::GetPlotDrawList()->AddRectFilled(ImVec2(p1.x, p1.y), ImVec2(p2.x, p2.y),
                                                             IM_COL32(100, 150, 255, 40));
                }
            }
        }
        ImPlot::EndPlot();
    }

    // Restore the context-global pan button so another plot in the same frame keeps its own.
    ImPlot::GetInputMap().Pan = previous_pan;

    // Apply the active drag zoom on release.
    if (!smith_chart && m_zoom.active && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_zoom.active = false;
        if (m_zoom.band_px > 5.0) {
            const double lo = std::min(m_zoom.start_freq_Hz, m_zoom.end_freq_Hz);
            const double hi = std::max(m_zoom.start_freq_Hz, m_zoom.end_freq_Hz);
            setZoomRange(lo, hi);
        }
    }
    if (smith_chart && m_smith_zoom.active && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_smith_zoom.active = false;
        if (m_smith_zoom.box_px > 5.0) {
            const double span = std::max(std::abs(m_smith_zoom.end_real - m_smith_zoom.start_real),
                                         std::abs(m_smith_zoom.end_imag - m_smith_zoom.start_imag));
            if (span > 1e-12) {
                const double center_real = 0.5 * (m_smith_zoom.start_real + m_smith_zoom.end_real);
                const double center_imag = 0.5 * (m_smith_zoom.start_imag + m_smith_zoom.end_imag);
                m_smith_x_min = center_real - 0.5 * span;
                m_smith_x_max = center_real + 0.5 * span;
                m_smith_y_min = center_imag - 0.5 * span;
                m_smith_y_max = center_imag + 0.5 * span;
                m_smith_view_pending = true;
                m_smith_zoomed = true;
            }
        }
    }

    // Reset Zoom returns to the AutoFit view: the frequency range clears so the axis fits the
    // traces again, and the Smith chart returns to the full unit circle. Same interaction as
    // the spectrum analyzer's Reset Zoom.
    if (ImGui::Button("Reset Zoom")) {
        m_zoom_set = false;
        m_zoom_pending = false;
        m_smith_zoom.active = false;
        m_smith_x_min = -1.05;
        m_smith_x_max = 1.05;
        m_smith_y_min = -1.05;
        m_smith_y_max = 1.05;
        m_smith_view_pending = true;
        m_smith_zoomed = false;
    }

    // Marker row: M1..M4 checkboxes in their marker colour, like the spectrum analyzer.
    for (int i = 0; i < SParameterMarkerModel::kMaxMarkers; ++i) {
        bool on = m_markers.enabled(i);
        ImGui::PushStyleColor(ImGuiCol_Text, kMarkerColors[i]);
        if (ImGui::Checkbox(kMarkerNames[i], &on)) {
            m_markers.setEnabled(i, on);
            m_markers.select(i);
        }
        ImGui::PopStyleColor();
        if (i + 1 < SParameterMarkerModel::kMaxMarkers)
            ImGui::SameLine();
    }

    // Readout strip: one line per enabled marker, in the marker colour. The markers read the
    // first visible trace's axis; name that trace above the strip.
    if (m_markers.anyEnabled()) {
        if (m_readout_label.empty())
            ImGui::TextDisabled("No visible trace for the marker readout.");
        else
            ImGui::Text("Markers read: %s", m_readout_label.c_str());
    }
    for (int i = 0; i < SParameterMarkerModel::kMaxMarkers; ++i) {
        if (!m_markers.enabled(i))
            continue;
        const SParameterMarkerModel::Readout reading =
            m_markers.readout(i, m_readout_freqs, m_readout_magnitude, m_readout_phase);
        if (reading.valid) {
            ImGui::PushStyleColor(ImGuiCol_Text, kMarkerColors[i]);
            ImGui::Text("M%d: %.6g Hz, %.3f dB, %.2f\xC2\xB0", i + 1, reading.frequency_Hz,
                        reading.magnitude_dB, reading.phase_deg);
            ImGui::PopStyleColor();
        } else {
            ImGui::TextDisabled("M%d: place the marker on the frequency axis", i + 1);
        }
    }

    ImGui::End();
}

bool SParameterViewerWidget::drawMarkersOnPlot() {
    bool marker_tool_active = false;
    for (int i = 0; i < SParameterMarkerModel::kMaxMarkers; ++i) {
        if (!m_markers.enabled(i))
            continue;

        // Instrument-style vertical line: grabbing it anywhere moves the marker along the
        // frequency axis, not just the point symbol. Same tool as the spectrum analyzer.
        double x = m_markers.placed(i) ? m_markers.frequency(i) : plotCentreX();
        bool clicked = false;
        bool hovered = false;
        bool held = false;
        ImPlot::DragLineX(i + 1, &x, kMarkerColors[i], SParameterViewerWidget::kMarkerLineWidthPx,
                          ImPlotDragToolFlags_NoFit, &clicked, &hovered, &held);
        if (clicked || held)
            m_markers.select(i);
        marker_tool_active = marker_tool_active || hovered || held;
        m_markers.place(i, x);

        const SParameterMarkerModel::Readout reading =
            m_markers.readout(i, m_readout_freqs, m_readout_magnitude, m_readout_phase);
        if (!reading.valid)
            continue;

        char point_id[24];
        char name[8];
        std::snprintf(point_id, sizeof point_id, "##markerpoint%d", i + 1);
        std::snprintf(name, sizeof name, "M%d", i + 1);

        ImPlotSpec point_spec;
        point_spec.Marker = ImPlotMarker_Circle;
        point_spec.MarkerSize = 6.0f;
        point_spec.MarkerFillColor = kMarkerColors[i];
        point_spec.MarkerLineColor = kMarkerColors[i];
        point_spec.LineWeight = 1.0f;
        point_spec.Flags = ImPlotItemFlags_NoLegend | ImPlotItemFlags_NoFit;
        ImPlot::PlotScatter(point_id, &reading.frequency_Hz, &reading.magnitude_dB, 1, point_spec);

        ImPlotSpec text_spec;
        text_spec.Flags = ImPlotItemFlags_NoLegend | ImPlotItemFlags_NoFit;
        ImPlot::PushStyleColor(ImPlotCol_InlayText, kMarkerColors[i]);
        ImPlot::PlotText(name, reading.frequency_Hz, reading.magnitude_dB, ImVec2(5.0f, -18.0f),
                         text_spec);
        ImPlot::PopStyleColor();
    }
    return marker_tool_active;
}

// Draws each enabled marker's frequency point on the first plotted reflection trace of the
// Smith chart; the marker row and readout strip below the plot still report frequency,
// magnitude, and phase.
void SParameterViewerWidget::drawSmithMarkersOnPlot(const SParameterViewerModel::Trace &trace) {
    if (trace.gamma.empty())
        return;
    for (int i = 0; i < SParameterMarkerModel::kMaxMarkers; ++i) {
        if (!m_markers.enabled(i))
            continue;
        const int idx = m_markers.resolveIndex(i, trace.frequencies_Hz);
        if (idx < 0 || static_cast<std::size_t>(idx) >= trace.gamma.size())
            continue;
        const double x = trace.gamma[static_cast<std::size_t>(idx)].real();
        const double y = trace.gamma[static_cast<std::size_t>(idx)].imag();

        char point_id[24];
        char name[8];
        std::snprintf(point_id, sizeof point_id, "##smithmarkerpoint%d", i + 1);
        std::snprintf(name, sizeof name, "M%d", i + 1);

        ImPlotSpec point_spec;
        point_spec.Marker = ImPlotMarker_Circle;
        point_spec.MarkerSize = 6.0f;
        point_spec.MarkerFillColor = kMarkerColors[i];
        point_spec.MarkerLineColor = kMarkerColors[i];
        point_spec.LineWeight = 1.0f;
        point_spec.Flags = ImPlotItemFlags_NoLegend | ImPlotItemFlags_NoFit;
        ImPlot::PlotScatter(point_id, &x, &y, 1, point_spec);

        ImPlotSpec text_spec;
        text_spec.Flags = ImPlotItemFlags_NoLegend | ImPlotItemFlags_NoFit;
        ImPlot::PushStyleColor(ImPlotCol_InlayText, kMarkerColors[i]);
        ImPlot::PlotText(name, x, y, ImVec2(5.0f, -18.0f), text_spec);
        ImPlot::PopStyleColor();
    }
}

double SParameterViewerWidget::plotCentreX() const {
    const ImPlotRect range = ImPlot::GetPlotLimits();
    return 0.5 * (range.X.Min + range.X.Max);
}
