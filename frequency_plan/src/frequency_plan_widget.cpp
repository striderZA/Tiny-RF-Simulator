#include "frequency_plan_widget.h"

#include "imgui.h"
#include "implot.h"
#include "utils.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr double kMaxFrequency_Hz = 20e9;

std::string formatMHz(double hz) {
    char buffer[40];
    std::snprintf(buffer, sizeof(buffer), "%.3f", hz / 1e6);
    return buffer;
}

std::string formatNumber(double value) {
    char buffer[40];
    std::snprintf(buffer, sizeof(buffer), "%.3f", value);
    return buffer;
}

ImVec4 kindColor(frequency_plan::ResponseKind kind) {
    switch (kind) {
    case frequency_plan::ResponseKind::Wanted:
        return ImVec4(0.45f, 0.85f, 0.45f, 1.0f);
    case frequency_plan::ResponseKind::Image:
        return ImVec4(0.95f, 0.65f, 0.25f, 1.0f);
    case frequency_plan::ResponseKind::HalfIf:
        return ImVec4(0.35f, 0.75f, 1.00f, 1.0f);
    case frequency_plan::ResponseKind::Spur:
        return ImVec4(0.95f, 0.40f, 0.40f, 1.0f);
    }
    return ImVec4(0.95f, 0.40f, 0.40f, 1.0f);
}

const frequency_plan::ResponseKind kKinds[] = {
    frequency_plan::ResponseKind::Wanted, frequency_plan::ResponseKind::Image,
    frequency_plan::ResponseKind::HalfIf, frequency_plan::ResponseKind::Spur};

void drawResponsePlot(const char *title, const std::vector<frequency_plan::SpurResponse> &rows) {
    if (!ImPlot::BeginPlot(title, ImVec2(-1.0f, 190.0f)))
        return;
    ImPlot::SetupAxes("RF (MHz)", "Order", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
    for (const auto kind : kKinds) {
        std::vector<double> xs;
        std::vector<double> ys;
        for (const auto &row : rows) {
            if (row.kind != kind)
                continue;
            xs.push_back(row.rf_Hz / 1e6);
            ys.push_back(static_cast<double>(row.order()));
        }
        if (xs.empty())
            continue;
        ImPlotSpec spec;
        spec.Marker = ImPlotMarker_Circle;
        spec.MarkerSize = 5.0f;
        spec.MarkerFillColor = kindColor(kind);
        spec.MarkerLineColor = kindColor(kind);
        spec.LineWeight = 2.0f;
        ImPlot::PlotScatter(frequency_plan::responseKindName(kind), xs.data(), ys.data(),
                            static_cast<int>(xs.size()), spec);
    }
    ImPlot::EndPlot();
}

void drawProductPlot(const std::vector<frequency_plan::SpurResponse> &products) {
    if (!ImPlot::BeginPlot("Products at the wanted RF", ImVec2(-1.0f, 190.0f)))
        return;
    ImPlot::SetupAxes("IF (MHz)", "Order", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
    for (int pass = 0; pass < 2; ++pass) {
        const bool in_band = pass == 0;
        std::vector<double> xs;
        std::vector<double> ys;
        for (const auto &product : products) {
            if (product.in_band != in_band)
                continue;
            xs.push_back(product.if_Hz / 1e6);
            ys.push_back(static_cast<double>(product.order()));
        }
        if (xs.empty())
            continue;
        ImPlotSpec spec;
        spec.Marker = ImPlotMarker_Circle;
        spec.MarkerSize = 4.0f;
        spec.MarkerFillColor =
            in_band ? ImVec4(0.45f, 0.85f, 0.45f, 1.0f) : ImVec4(0.60f, 0.62f, 0.66f, 1.0f);
        spec.MarkerLineColor = spec.MarkerFillColor;
        spec.LineWeight = 1.5f;
        ImPlot::PlotScatter(in_band ? "In IF band" : "Out of band", xs.data(), ys.data(),
                            static_cast<int>(xs.size()), spec);
    }
    ImPlot::EndPlot();
}

void drawChainPlot(const std::vector<frequency_plan::ChainResponse> &responses) {
    if (!ImPlot::BeginPlot("Chain responses", ImVec2(-1.0f, 190.0f)))
        return;
    ImPlot::SetupAxes("RF (MHz)", "Total order", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
    for (int pass = 0; pass < 2; ++pass) {
        const bool spurious = pass == 1;
        std::vector<double> xs;
        std::vector<double> ys;
        for (const auto &response : responses) {
            if (response.spurious != spurious)
                continue;
            xs.push_back(response.rf_Hz / 1e6);
            ys.push_back(static_cast<double>(response.total_order));
        }
        if (xs.empty())
            continue;
        ImPlotSpec spec;
        spec.Marker = ImPlotMarker_Circle;
        spec.MarkerSize = 5.0f;
        spec.MarkerFillColor =
            spurious ? ImVec4(0.95f, 0.40f, 0.40f, 1.0f) : ImVec4(0.45f, 0.85f, 0.45f, 1.0f);
        spec.MarkerLineColor = spec.MarkerFillColor;
        spec.LineWeight = 2.0f;
        ImPlot::PlotScatter(spurious ? "Spurious" : "Wanted", xs.data(), ys.data(),
                            static_cast<int>(xs.size()), spec);
    }
    ImPlot::EndPlot();
}

} // namespace

frequency_plan::ConversionPlan FrequencyPlanWidget::firstConversion() const {
    frequency_plan::ConversionPlan plan;
    plan.name = "Conversion 1";
    plan.rf_band = {m_inputs.rf_start_Hz, m_inputs.rf_stop_Hz};
    plan.lo_Hz = m_inputs.lo_Hz;
    plan.side = m_inputs.side;
    const double half_band = 0.5 * m_inputs.if_bandwidth_Hz;
    plan.if_band = {m_inputs.if_center_Hz - half_band, m_inputs.if_center_Hz + half_band};
    return plan;
}

frequency_plan::ConversionPlan FrequencyPlanWidget::secondConversion() const {
    frequency_plan::ConversionPlan plan;
    plan.name = "Conversion 2";
    // The first IF is the second conversion's RF input.
    plan.rf_band = {m_inputs.if_center_Hz - 0.5 * m_inputs.if_bandwidth_Hz,
                    m_inputs.if_center_Hz + 0.5 * m_inputs.if_bandwidth_Hz};
    plan.lo_Hz = m_inputs.lo2_Hz;
    plan.side = m_inputs.side2;
    const double half_band = 0.5 * m_inputs.if2_bandwidth_Hz;
    plan.if_band = {m_inputs.if2_center_Hz - half_band, m_inputs.if2_center_Hz + half_band};
    return plan;
}

void FrequencyPlanWidget::recompute() {
    const auto first = firstConversion();
    m_analysis = frequency_plan::analyzeConversion(first, m_inputs.max_order);
    m_chain_analysis =
        frequency_plan::analyzeChain({first, secondConversion()}, m_inputs.max_order);
}

void FrequencyPlanWidget::draw(const char *title, bool *p_open,
                               const std::function<void()> &export_dialog) {
    recompute();
    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }

    ImGui::TextWrapped("Check a conversion plan before drawing the chain: the wanted IF, the "
                       "image, the half-IF, and every m*LO +/- n*RF product up to the order "
                       "limit. The plan is view state and does not change the circuit.");

    if (export_dialog && ImGui::Button("Export CSV..."))
        export_dialog();
    ImGui::Separator();

    const float field_width = std::max(90.0f, ImGui::GetContentRegionAvail().x * 0.32f);
    ImGui::PushItemWidth(field_width);

    utils::inputFrequency("RF start (MHz)", m_inputs.rf_start_Hz, 1.0, 10.0, "%.3f", 0.0,
                          kMaxFrequency_Hz);
    ImGui::SameLine();
    utils::inputFrequency("RF stop (MHz)", m_inputs.rf_stop_Hz, 1.0, 10.0, "%.3f", 0.0,
                          kMaxFrequency_Hz);
    utils::inputFrequency("LO (MHz)", m_inputs.lo_Hz, 1.0, 10.0, "%.3f", 0.0, kMaxFrequency_Hz);

    int side = m_inputs.side == frequency_plan::ConversionSide::LowSide ? 0 : 1;
    if (ImGui::Combo("Side", &side, "Low-side\0High-side\0")) {
        m_inputs.side = side == 0 ? frequency_plan::ConversionSide::LowSide
                                  : frequency_plan::ConversionSide::HighSide;
    }
    utils::inputFrequency("IF centre (MHz)", m_inputs.if_center_Hz, 1.0, 10.0, "%.3f", 0.001,
                          kMaxFrequency_Hz);
    utils::inputFrequency("IF bandwidth (MHz)", m_inputs.if_bandwidth_Hz, 0.1, 1.0, "%.3f", 0.0,
                          kMaxFrequency_Hz);
    double order = static_cast<double>(m_inputs.max_order);
    if (utils::inputDouble("Order limit", order, 1.0, 2.0, "%.0f", 1.0, 15.0))
        m_inputs.max_order = static_cast<int>(order + 0.5);

    ImGui::Checkbox("Two conversions", &m_inputs.two_conversions);
    if (m_inputs.two_conversions) {
        ImGui::SeparatorText("Second conversion");
        utils::inputFrequency("LO 2 (MHz)", m_inputs.lo2_Hz, 1.0, 10.0, "%.3f", 0.0,
                              kMaxFrequency_Hz);
        int side2 = m_inputs.side2 == frequency_plan::ConversionSide::LowSide ? 0 : 1;
        if (ImGui::Combo("Side 2", &side2, "Low-side\0High-side\0")) {
            m_inputs.side2 = side2 == 0 ? frequency_plan::ConversionSide::LowSide
                                        : frequency_plan::ConversionSide::HighSide;
        }
        utils::inputFrequency("IF 2 centre (MHz)", m_inputs.if2_center_Hz, 1.0, 10.0, "%.3f", 0.001,
                              kMaxFrequency_Hz);
        utils::inputFrequency("IF 2 bandwidth (MHz)", m_inputs.if2_bandwidth_Hz, 0.1, 1.0, "%.3f",
                              0.0, kMaxFrequency_Hz);
    }
    ImGui::PopItemWidth();
    ImGui::Separator();

    if (!m_analysis.valid) {
        ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.25f, 1.0f), "%s", m_analysis.error.c_str());
        ImGui::End();
        return;
    }
    ImGui::TextColored(
        ImVec4(0.75f, 0.82f, 0.90f, 1.0f), "Wanted RF %.3f MHz, image %.3f MHz, IF %.3f MHz",
        m_analysis.wanted_rf_Hz / 1e6, m_analysis.image_rf_Hz / 1e6, m_analysis.if_center_Hz / 1e6);

    if (m_inputs.two_conversions) {
        if (!m_chain_analysis.valid) {
            ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.25f, 1.0f), "%s",
                               m_chain_analysis.error.c_str());
        } else {
            ImGui::TextColored(m_chain_analysis.has_spurious ? ImVec4(0.95f, 0.65f, 0.25f, 1.0f)
                                                             : ImVec4(0.45f, 0.85f, 0.45f, 1.0f),
                               "%s", m_chain_analysis.summary.c_str());
            if (ImGui::BeginTable("frequency_plan_chain_table", 5,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollY,
                                  ImVec2(0.0f, 260.0f))) {
                ImGui::TableSetupColumn("Kind");
                ImGui::TableSetupColumn("Total order");
                ImGui::TableSetupColumn("RF (MHz)");
                ImGui::TableSetupColumn("Final IF (MHz)");
                ImGui::TableSetupColumn("Stages");
                ImGui::TableHeadersRow();
                for (const auto &response : m_chain_analysis.responses) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(kindColor(response.kind), "%s",
                                       frequency_plan::responseKindName(response.kind));
                    ImGui::TableSetColumnIndex(1);
                    ImGui::Text("%d", response.total_order);
                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextUnformatted(formatMHz(response.rf_Hz).c_str());
                    ImGui::TableSetColumnIndex(3);
                    ImGui::TextUnformatted(formatMHz(response.final_if_Hz).c_str());
                    ImGui::TableSetColumnIndex(4);
                    std::string stages;
                    for (std::size_t i = 0; i < response.stages.size(); ++i) {
                        if (i > 0)
                            stages += " -> ";
                        stages += std::to_string(response.stages[i].lo_multiple) + "x" +
                                  std::to_string(response.stages[i].rf_multiple);
                    }
                    ImGui::TextUnformatted(stages.c_str());
                }
                ImGui::EndTable();
            }
            drawChainPlot(m_chain_analysis.responses);
        }
        ImGui::End();
        return;
    }

    ImGui::TextColored(m_analysis.has_spurious ? ImVec4(0.95f, 0.65f, 0.25f, 1.0f)
                                               : ImVec4(0.45f, 0.85f, 0.45f, 1.0f),
                       "%s", m_analysis.summary.c_str());

    if (ImGui::BeginTable("frequency_plan_table", 8,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                          ImVec2(0.0f, 260.0f))) {
        ImGui::TableSetupColumn("Kind");
        ImGui::TableSetupColumn("Order");
        ImGui::TableSetupColumn("LO x");
        ImGui::TableSetupColumn("RF x");
        ImGui::TableSetupColumn("RF (MHz)");
        ImGui::TableSetupColumn("IF (MHz)");
        ImGui::TableSetupColumn("Offset (MHz)");
        ImGui::TableSetupColumn("RF in band");
        ImGui::TableHeadersRow();
        for (const auto &response : m_analysis.responses) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextColored(kindColor(response.kind), "%s",
                               frequency_plan::responseKindName(response.kind));
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%d", response.order());
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%d", response.lo_multiple);
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%d", response.rf_multiple);
            ImGui::TableSetColumnIndex(4);
            ImGui::TextUnformatted(formatMHz(response.rf_Hz).c_str());
            ImGui::TableSetColumnIndex(5);
            ImGui::TextUnformatted(formatMHz(response.if_Hz).c_str());
            ImGui::TableSetColumnIndex(6);
            ImGui::TextUnformatted(formatNumber(response.if_offset_Hz / 1e6).c_str());
            ImGui::TableSetColumnIndex(7);
            ImGui::TextUnformatted(response.rf_in_band ? "yes" : "no");
        }
        ImGui::EndTable();
    }

    drawResponsePlot("Spurious responses", m_analysis.responses);
    drawProductPlot(m_analysis.products);

    ImGui::End();
}

bool FrequencyPlanWidget::exportCsv(const std::string &path) {
    recompute();
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out << (m_inputs.two_conversions ? frequency_plan::chainCsv(m_chain_analysis)
                                     : frequency_plan::conversionCsv(m_analysis));
    return out.good();
}
