#include "filter_synthesis_widget.h"

#include "imgui.h"
#include "implot.h"
#include "utils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr double kMaxCutoff_Hz = 20e9;
constexpr double kPlotFloor_dB = -120.0;
constexpr double kPlotCeiling_dB = 5.0;

const char *kFamilyItems = "Butterworth\0Chebyshev\0Bessel\0Elliptic\0";
const char *kResponseItems = "Lowpass\0Highpass\0Bandpass\0";

ImVec4 okColor() { return ImVec4(0.45f, 0.85f, 0.45f, 1.0f); }
ImVec4 warnColor() { return ImVec4(0.95f, 0.65f, 0.25f, 1.0f); }
ImVec4 labelColor() { return ImVec4(0.75f, 0.82f, 0.90f, 1.0f); }

std::string formatValue(double value, const char *unit) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.3f %s", value, unit);
    return buffer;
}

void drawSweep(const std::vector<filter_synthesis::ResponsePoint> &points) {
    if (points.empty())
        return;
    if (!ImPlot::BeginPlot("Response", ImVec2(-1.0f, 260.0f)))
        return;
    ImPlot::SetupAxes("Frequency (MHz)", "S (dB)");
    ImPlot::SetupAxisLimits(ImAxis_X1, 0.0, points.back().frequency_Hz / 1e6, ImPlotCond_Always);
    ImPlot::SetupAxisLimits(ImAxis_Y1, kPlotFloor_dB, kPlotCeiling_dB, ImPlotCond_Always);

    std::vector<double> x(points.size());
    std::vector<double> s21(points.size());
    std::vector<double> s11(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        x[i] = points[i].frequency_Hz / 1e6;
        s21[i] = std::max(points[i].s21_db, kPlotFloor_dB);
        s11[i] = std::max(points[i].s11_db, kPlotFloor_dB);
    }
    ImPlotSpec s21_spec;
    s21_spec.LineWeight = 2.0f;
    s21_spec.LineColor = ImVec4(0.35f, 0.78f, 1.0f, 1.0f);
    ImPlot::PlotLine("S21 (insertion loss)", x.data(), s21.data(), static_cast<int>(x.size()),
                     s21_spec);
    ImPlotSpec s11_spec;
    s11_spec.LineWeight = 1.5f;
    s11_spec.LineColor = ImVec4(0.95f, 0.65f, 0.25f, 1.0f);
    ImPlot::PlotLine("S11 (return loss)", x.data(), s11.data(), static_cast<int>(x.size()),
                     s11_spec);
    ImPlot::EndPlot();
}

} // namespace

void FilterSynthesisWidget::refresh() {
    filter_synthesis::DesignRequest request;
    request.family = m_inputs.family;
    request.response = m_inputs.response;
    request.order = m_inputs.order;
    request.cutoff_Hz = m_inputs.cutoff_Hz;
    request.low_cutoff_Hz = m_inputs.low_cutoff_Hz;
    request.high_cutoff_Hz = m_inputs.high_cutoff_Hz;
    request.passband_ripple_dB = m_inputs.ripple_dB;
    request.stopband_attenuation_dB = m_inputs.stopband_attenuation_dB;
    m_design = filter_synthesis::synthesize(request);
    // A stopband inside the passband is not a rejection: pass no stopband so the metrics
    // table omits the row; the panel shows the amber reason instead.
    const double stopband_Hz = filter_synthesis::isStopbandFrequency(m_design, m_inputs.stopband_Hz)
                                   ? m_inputs.stopband_Hz
                                   : 0.0;
    m_metrics = filter_synthesis::metrics(m_design, stopband_Hz);

    m_suggested_order = 0;
    if (stopband_Hz > 0.0)
        m_suggested_order =
            filter_synthesis::orderForRejection(request, stopband_Hz, m_inputs.rejection_dB);

    m_response.clear();
    if (m_design.valid) {
        const double stop_Hz = m_design.response == filter_synthesis::FilterResponse::Bandpass
                                   ? 2.0 * m_design.high_cutoff_Hz
                                   : 3.0 * m_design.cutoff_Hz;
        if (stop_Hz > 0.0)
            m_response = filter_synthesis::response(m_design, stop_Hz, 401);
    }
}

bool FilterSynthesisWidget::runExport(const ExportCallback &export_callback) {
    refresh();
    m_export_snapshot = ExportSnapshot{};
    m_export_snapshot.pressed = true;
    m_export_snapshot.design = m_design;
    m_export_snapshot.part_number = m_inputs.part_number;
    m_export_snapshot.manufacturer = m_inputs.manufacturer;
    m_export_snapshot.description = m_inputs.description;

    if (!m_design.valid) {
        m_export_succeeded = false;
        m_export_message = m_design.error;
        return false;
    }
    if (m_inputs.part_number.empty()) {
        m_export_succeeded = false;
        m_export_message = "Enter a part number before exporting.";
        return false;
    }
    std::string error;
    m_export_succeeded = export_callback
                             ? export_callback(m_design, m_inputs.part_number,
                                               m_inputs.manufacturer, m_inputs.description, error)
                             : false;
    if (m_export_succeeded) {
        m_export_message = "Saved " + m_inputs.part_number + " to the project library.";
    } else {
        m_export_message = error.empty() ? "No project library is available." : error;
    }
    return m_export_succeeded;
}

void FilterSynthesisWidget::draw(const char *title, bool *open,
                                 const ExportCallback &export_callback) {
    refresh();
    if (!ImGui::Begin(title, open)) {
        ImGui::End();
        return;
    }

    ImGui::TextWrapped("Synthesize a lowpass, highpass, or bandpass LC ladder from a standard "
                       "prototype. The response, insertion loss, ripple, and return loss are "
                       "computed from the ladder that is exported, so the plot and the S2P "
                       "agree.");
    ImGui::Separator();

    const float field_width = std::max(90.0f, ImGui::GetContentRegionAvail().x * 0.32f);
    ImGui::PushItemWidth(field_width);

    int response = static_cast<int>(m_inputs.response);
    if (ImGui::Combo("Response", &response, kResponseItems))
        m_inputs.response = static_cast<filter_synthesis::FilterResponse>(response);

    int family = static_cast<int>(m_inputs.family);
    if (ImGui::Combo("Family", &family, kFamilyItems))
        m_inputs.family = static_cast<filter_synthesis::FilterFamily>(family);

    double order = static_cast<double>(m_inputs.order);
    if (utils::inputDouble("Order", order, 1.0, 2.0, "%.0f", 1.0,
                           static_cast<double>(filter_synthesis::kMaxOrder)))
        m_inputs.order = static_cast<int>(order + 0.5);

    if (m_inputs.response == filter_synthesis::FilterResponse::Bandpass) {
        utils::inputFrequency("Low cutoff (MHz)", m_inputs.low_cutoff_Hz, 1.0, 10.0, "%.3f", 1e3,
                              kMaxCutoff_Hz);
        utils::inputFrequency("High cutoff (MHz)", m_inputs.high_cutoff_Hz, 1.0, 10.0, "%.3f", 1e3,
                              kMaxCutoff_Hz);
    } else {
        utils::inputFrequency("Cutoff (MHz)", m_inputs.cutoff_Hz, 1.0, 10.0, "%.3f", 1e3,
                              kMaxCutoff_Hz);
    }
    if (m_inputs.family == filter_synthesis::FilterFamily::Chebyshev ||
        m_inputs.family == filter_synthesis::FilterFamily::Elliptic)
        utils::inputDouble("Passband ripple (dB)", m_inputs.ripple_dB, 0.01, 0.1, "%.2f", 0.01,
                           3.0);
    if (m_inputs.family == filter_synthesis::FilterFamily::Elliptic)
        utils::inputDouble("Stopband attenuation (dB)", m_inputs.stopband_attenuation_dB, 1.0, 5.0,
                           "%.1f", 1.0, 80.0);

    ImGui::SeparatorText("Rejection target");
    utils::inputFrequency("Stopband (MHz)", m_inputs.stopband_Hz, 1.0, 10.0, "%.3f", 0.0,
                          kMaxCutoff_Hz);
    utils::inputDouble("Rejection (dB)", m_inputs.rejection_dB, 1.0, 5.0, "%.1f", 1.0, 200.0);
    ImGui::PopItemWidth();

    if (!m_design.valid) {
        ImGui::TextColored(warnColor(), "%s", m_design.error.c_str());
    } else {
        if (!m_design.note.empty())
            ImGui::TextColored(warnColor(), "%s", m_design.note.c_str());
        if (m_suggested_order > 0) {
            ImGui::TextColored(labelColor(), "Minimum %s order for %.1f dB at %.3f MHz: %d",
                               filter_synthesis::familyName(m_inputs.family), m_inputs.rejection_dB,
                               m_inputs.stopband_Hz / 1e6, m_suggested_order);
        } else if (!filter_synthesis::isStopbandFrequency(m_design, m_inputs.stopband_Hz)) {
            if (m_design.response == filter_synthesis::FilterResponse::Lowpass)
                ImGui::TextColored(warnColor(), "The stopband must be above the cutoff.");
            else if (m_design.response == filter_synthesis::FilterResponse::Highpass)
                ImGui::TextColored(warnColor(), "The stopband must be below the cutoff.");
            else
                ImGui::TextColored(warnColor(), "The stopband must be outside the passband.");
        } else {
            ImGui::TextColored(warnColor(), "No supported order reaches %.1f dB at %.3f MHz.",
                               m_inputs.rejection_dB, m_inputs.stopband_Hz / 1e6);
        }

        if (ImGui::BeginTable("filter_synthesis_metrics", 2,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
            const auto row = [](const char *label, const std::string &value) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(label);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(value.c_str());
            };
            row("Realized order", std::to_string(m_design.order));
            row(m_design.response == filter_synthesis::FilterResponse::Bandpass
                    ? "Insertion loss at band edge"
                    : "Insertion loss at cutoff",
                formatValue(m_metrics.insertion_loss_db, "dB"));
            if (m_design.response == filter_synthesis::FilterResponse::Lowpass)
                row("DC loss", formatValue(m_metrics.dc_loss_db, "dB"));
            row("Passband ripple", formatValue(m_metrics.passband_ripple_db, "dB"));
            row("Passband variation", formatValue(m_metrics.passband_variation_db, "dB"));
            row("Worst return loss", formatValue(m_metrics.min_return_loss_db, "dB"));
            if (m_metrics.has_stopband)
                row("Rejection at stopband", formatValue(m_metrics.stopband_rejection_db, "dB"));
            if (m_design.response == filter_synthesis::FilterResponse::Lowpass)
                row("Group delay at DC", formatValue(m_metrics.group_delay_s * 1e9, "ns"));
            else if (m_design.response == filter_synthesis::FilterResponse::Highpass)
                row("Group delay at cutoff", formatValue(m_metrics.group_delay_s * 1e9, "ns"));
            else
                row("Group delay at center", formatValue(m_metrics.group_delay_s * 1e9, "ns"));
            ImGui::EndTable();
        }
        drawSweep(m_response);
    }

    ImGui::SeparatorText("Project library export");
    char part_buffer[128];
    std::snprintf(part_buffer, sizeof(part_buffer), "%s", m_inputs.part_number.c_str());
    if (ImGui::InputText("Part number", part_buffer, sizeof(part_buffer)))
        m_inputs.part_number = part_buffer;
    char manufacturer_buffer[128];
    std::snprintf(manufacturer_buffer, sizeof(manufacturer_buffer), "%s",
                  m_inputs.manufacturer.c_str());
    if (ImGui::InputText("Manufacturer", manufacturer_buffer, sizeof(manufacturer_buffer)))
        m_inputs.manufacturer = manufacturer_buffer;
    char description_buffer[256];
    std::snprintf(description_buffer, sizeof(description_buffer), "%s",
                  m_inputs.description.c_str());
    if (ImGui::InputText("Description", description_buffer, sizeof(description_buffer)))
        m_inputs.description = description_buffer;

    if (export_callback && ImGui::Button("Export to Project Library##filter_synthesis"))
        runExport(export_callback);
    if (!m_export_message.empty())
        ImGui::TextColored(m_export_succeeded ? okColor() : warnColor(), "%s",
                           m_export_message.c_str());

    ImGui::End();
}
