#include "frequency_plan_widget.h"

#include "common.h"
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

std::string formatJitter(double seconds) {
    char buffer[40];
    if (std::abs(seconds) < 1e-12)
        std::snprintf(buffer, sizeof(buffer), "%.3f fs", seconds * 1e15);
    else if (std::abs(seconds) < 1e-9)
        std::snprintf(buffer, sizeof(buffer), "%.3f ps", seconds * 1e12);
    else
        std::snprintf(buffer, sizeof(buffer), "%.3f ns", seconds * 1e9);
    return buffer;
}

std::string formatOffset(double hz) {
    char buffer[40];
    if (hz >= 1e6)
        std::snprintf(buffer, sizeof(buffer), "%.3f MHz", hz / 1e6);
    else if (hz >= 1e3)
        std::snprintf(buffer, sizeof(buffer), "%.3f kHz", hz / 1e3);
    else
        std::snprintf(buffer, sizeof(buffer), "%.3f Hz", hz);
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

bool sameSearchOptions(const frequency_plan::SearchOptions &a,
                       const frequency_plan::SearchOptions &b) {
    return a.rf_band.start_Hz == b.rf_band.start_Hz && a.rf_band.stop_Hz == b.rf_band.stop_Hz &&
           a.lo_start_Hz == b.lo_start_Hz && a.lo_stop_Hz == b.lo_stop_Hz &&
           a.lo_step_Hz == b.lo_step_Hz && a.if_center_start_Hz == b.if_center_start_Hz &&
           a.if_center_stop_Hz == b.if_center_stop_Hz &&
           a.if_center_step_Hz == b.if_center_step_Hz && a.if_bandwidth_Hz == b.if_bandwidth_Hz &&
           a.side == b.side && a.max_order == b.max_order && a.max_evaluations == b.max_evaluations;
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
    auto plan = frequency_plan::makeConversionPlan({m_inputs.rf_start_Hz, m_inputs.rf_stop_Hz},
                                                   m_inputs.lo_Hz, m_inputs.side,
                                                   m_inputs.if_center_Hz, m_inputs.if_bandwidth_Hz);
    plan.name = "Conversion 1";
    return plan;
}

frequency_plan::ConversionPlan FrequencyPlanWidget::secondConversion() const {
    // The first IF is the second conversion's RF input.
    const double half_band = 0.5 * m_inputs.if_bandwidth_Hz;
    const frequency_plan::FrequencyBand first_if{m_inputs.if_center_Hz - half_band,
                                                 m_inputs.if_center_Hz + half_band};
    auto plan =
        frequency_plan::makeConversionPlan(first_if, m_inputs.lo2_Hz, m_inputs.side2,
                                           m_inputs.if2_center_Hz, m_inputs.if2_bandwidth_Hz);
    plan.name = "Conversion 2";
    return plan;
}

frequency_plan::SearchOptions FrequencyPlanWidget::searchOptions() const {
    frequency_plan::SearchOptions options;
    options.rf_band = {m_inputs.rf_start_Hz, m_inputs.rf_stop_Hz};
    options.lo_start_Hz = m_inputs.search_lo_start_Hz;
    options.lo_stop_Hz = m_inputs.search_lo_stop_Hz;
    options.lo_step_Hz = m_inputs.search_lo_step_Hz;
    options.if_center_start_Hz = m_inputs.search_if_center_start_Hz;
    options.if_center_stop_Hz = m_inputs.search_if_center_stop_Hz;
    options.if_center_step_Hz = m_inputs.search_if_center_step_Hz;
    options.if_bandwidth_Hz = m_inputs.if_bandwidth_Hz;
    options.side = m_inputs.side;
    options.max_order = m_inputs.max_order;
    options.max_evaluations = m_inputs.search_max_evaluations > 0
                                  ? static_cast<std::size_t>(m_inputs.search_max_evaluations)
                                  : 0;
    return options;
}

bool FrequencyPlanWidget::runSearch() {
    m_search_attempted = true;
    m_searched_options = searchOptions();
    m_search_result = frequency_plan::searchCandidates(m_searched_options);
    return m_search_result.valid;
}

bool FrequencyPlanWidget::applySearchCandidate(std::size_t index) {
    if (!m_search_result.valid || index >= m_search_result.candidates.size())
        return false;
    const auto &candidate = m_search_result.candidates[index];
    m_inputs.lo_Hz = candidate.plan.lo_Hz;
    m_inputs.side = candidate.plan.side;
    m_inputs.if_center_Hz = candidate.plan.if_band.center_Hz();
    recompute();
    notifyChanged();
    return true;
}

void FrequencyPlanWidget::notifyChanged() {
    if (onChange)
        onChange();
}

void FrequencyPlanWidget::recompute() {
    const auto first = firstConversion();
    m_analysis = frequency_plan::analyzeConversion(first, m_inputs.max_order);
    m_chain_analysis =
        frequency_plan::analyzeChain({first, secondConversion()}, m_inputs.max_order);

    auto phase_inputs = m_inputs.phase_noise;
    phase_inputs.carrier_Hz = m_inputs.lo_Hz;
    phase_inputs.channel_bandwidth_Hz = m_inputs.if_bandwidth_Hz;
    m_phase_noise_result = phase_noise::evaluate(phase_inputs);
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

    if (utils::inputFrequency("RF start (MHz)", m_inputs.rf_start_Hz, 1.0, 10.0, "%.3f", 0.0,
                              kMaxFrequency_Hz))
        notifyChanged();
    ImGui::SameLine();
    if (utils::inputFrequency("RF stop (MHz)", m_inputs.rf_stop_Hz, 1.0, 10.0, "%.3f", 0.0,
                              kMaxFrequency_Hz))
        notifyChanged();
    if (utils::inputFrequency("LO (MHz)", m_inputs.lo_Hz, 1.0, 10.0, "%.3f", 0.0, kMaxFrequency_Hz))
        notifyChanged();

    int side = m_inputs.side == frequency_plan::ConversionSide::LowSide ? 0 : 1;
    if (ImGui::Combo("Side", &side, "Low-side\0High-side\0")) {
        m_inputs.side = side == 0 ? frequency_plan::ConversionSide::LowSide
                                  : frequency_plan::ConversionSide::HighSide;
        notifyChanged();
    }
    if (utils::inputFrequency("IF centre (MHz)", m_inputs.if_center_Hz, 1.0, 10.0, "%.3f", 0.001,
                              kMaxFrequency_Hz))
        notifyChanged();
    if (utils::inputFrequency("IF bandwidth (MHz)", m_inputs.if_bandwidth_Hz, 0.1, 1.0, "%.3f", 0.0,
                              kMaxFrequency_Hz))
        notifyChanged();
    double order = static_cast<double>(m_inputs.max_order);
    if (utils::inputDouble("Order limit", order, 1.0, 2.0, "%.0f", 1.0, 15.0)) {
        m_inputs.max_order = static_cast<int>(order + 0.5);
        notifyChanged();
    }

    if (ImGui::Checkbox("Two conversions", &m_inputs.two_conversions))
        notifyChanged();
    if (m_inputs.two_conversions) {
        ImGui::SeparatorText("Second conversion");
        if (utils::inputFrequency("LO 2 (MHz)", m_inputs.lo2_Hz, 1.0, 10.0, "%.3f", 0.0,
                                  kMaxFrequency_Hz))
            notifyChanged();
        int side2 = m_inputs.side2 == frequency_plan::ConversionSide::LowSide ? 0 : 1;
        if (ImGui::Combo("Side 2", &side2, "Low-side\0High-side\0")) {
            m_inputs.side2 = side2 == 0 ? frequency_plan::ConversionSide::LowSide
                                        : frequency_plan::ConversionSide::HighSide;
            notifyChanged();
        }
        if (utils::inputFrequency("IF 2 centre (MHz)", m_inputs.if2_center_Hz, 1.0, 10.0, "%.3f",
                                  0.001, kMaxFrequency_Hz))
            notifyChanged();
        if (utils::inputFrequency("IF 2 bandwidth (MHz)", m_inputs.if2_bandwidth_Hz, 0.1, 1.0,
                                  "%.3f", 0.0, kMaxFrequency_Hz))
            notifyChanged();
    }
    ImGui::PopItemWidth();
    ImGui::Separator();
    drawSearchSection();
    ImGui::Separator();

    if (!m_analysis.valid) {
        ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.25f, 1.0f), "%s", m_analysis.error.c_str());
        drawPhaseNoiseSection();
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
        drawPhaseNoiseSection();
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

    drawPhaseNoiseSection();
    ImGui::End();
}

void FrequencyPlanWidget::drawSearchSection() {
    ImGui::SeparatorText("Candidate search");
    ImGui::TextWrapped(
        "Sweep the LO and IF centre over the current RF band, side, IF bandwidth, and order "
        "limit. Candidates rank fewer in-band spurs first, then higher-order spurs, then "
        "larger image clearance.");
    ImGui::PushItemWidth(std::max(90.0f, ImGui::GetContentRegionAvail().x * 0.32f));
    if (utils::inputFrequency("Sweep LO start (MHz)", m_inputs.search_lo_start_Hz, 1.0, 10.0,
                              "%.3f", 1.0e3, kMaxFrequency_Hz))
        notifyChanged();
    if (utils::inputFrequency("Sweep LO stop (MHz)", m_inputs.search_lo_stop_Hz, 1.0, 10.0, "%.3f",
                              1.0e3, kMaxFrequency_Hz))
        notifyChanged();
    if (utils::inputFrequency("Sweep LO step (MHz)", m_inputs.search_lo_step_Hz, 0.1, 1.0, "%.3f",
                              1.0e3, kMaxFrequency_Hz))
        notifyChanged();
    if (utils::inputFrequency("Sweep IF start (MHz)", m_inputs.search_if_center_start_Hz, 1.0, 10.0,
                              "%.3f", 1.0e3, kMaxFrequency_Hz))
        notifyChanged();
    if (utils::inputFrequency("Sweep IF stop (MHz)", m_inputs.search_if_center_stop_Hz, 1.0, 10.0,
                              "%.3f", 1.0e3, kMaxFrequency_Hz))
        notifyChanged();
    if (utils::inputFrequency("Sweep IF step (MHz)", m_inputs.search_if_center_step_Hz, 0.1, 1.0,
                              "%.3f", 1.0e3, kMaxFrequency_Hz))
        notifyChanged();
    double budget = static_cast<double>(m_inputs.search_max_evaluations);
    if (utils::inputDouble("Search budget", budget, 50.0, 100.0, "%.0f", 1.0, 10000.0)) {
        m_inputs.search_max_evaluations = static_cast<int>(budget + 0.5);
        notifyChanged();
    }
    ImGui::PopItemWidth();

    if (ImGui::Button("Search candidates"))
        runSearch();
    if (m_search_attempted && !sameSearchOptions(m_searched_options, searchOptions())) {
        m_search_attempted = false;
        m_search_result = {};
    }
    if (!m_search_attempted)
        return;
    if (!m_search_result.valid) {
        ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.25f, 1.0f), "%s", m_search_result.error.c_str());
        return;
    }
    std::string status = std::to_string(m_search_result.evaluated) +
                         (m_search_result.evaluated == 1 ? " plan evaluated" : " plans evaluated");
    if (m_search_result.cancelled)
        status += " (cancelled)";
    if (m_search_result.truncated)
        status += " (search budget reached)";
    ImGui::TextUnformatted(status.c_str());
    if (m_search_result.candidates.empty()) {
        if (!m_search_result.cancelled)
            ImGui::TextUnformatted("No candidate plans in the sweep.");
        return;
    }
    int apply_index = -1;
    if (ImGui::BeginTable("frequency_plan_search_table", 7,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                          ImVec2(0.0f, 180.0f))) {
        ImGui::TableSetupColumn("Rank");
        ImGui::TableSetupColumn("LO (MHz)");
        ImGui::TableSetupColumn("IF centre (MHz)");
        ImGui::TableSetupColumn("In-band spurs");
        ImGui::TableSetupColumn("Lowest spur order");
        ImGui::TableSetupColumn("Image distance (MHz)");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < m_search_result.candidates.size(); ++i) {
            const auto &candidate = m_search_result.candidates[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%d", static_cast<int>(i) + 1);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(formatMHz(candidate.plan.lo_Hz).c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(formatMHz(candidate.plan.if_band.center_Hz()).c_str());
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%d", candidate.in_band_spurs);
            ImGui::TableSetColumnIndex(4);
            if (candidate.spur_free())
                ImGui::TextUnformatted("none");
            else
                ImGui::Text("%d", candidate.lowest_spur_order);
            ImGui::TableSetColumnIndex(5);
            ImGui::TextUnformatted(formatMHz(candidate.image_distance_Hz).c_str());
            ImGui::TableSetColumnIndex(6);
            if (ImGui::SmallButton("Use"))
                apply_index = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (apply_index >= 0)
        applySearchCandidate(static_cast<std::size_t>(apply_index));
}

void FrequencyPlanWidget::drawPhaseNoiseSection() {
    ImGui::Separator();
    if (!ImGui::CollapsingHeader("Phase noise and reciprocal mixing",
                                 ImGuiTreeNodeFlags_DefaultOpen))
        return;

    ImGui::TextWrapped(
        "Single-sideband L(f) in dBc/Hz at offsets from the LO. The panel integrates the mask "
        "over the offset band for RMS phase and jitter, and converts each blocker into noise "
        "in the IF channel through reciprocal mixing.");
    ImGui::Text("Carrier (LO): %.3f MHz    Channel bandwidth (IF): %.3f MHz", m_inputs.lo_Hz / 1e6,
                m_inputs.if_bandwidth_Hz / 1e6);

    auto &phase_inputs = m_inputs.phase_noise;

    ImGui::SeparatorText("L(f) mask");
    if (ImGui::BeginTable("phase_noise_mask_table", 3,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Offset (Hz)");
        ImGui::TableSetupColumn("L(f) (dBc/Hz)");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        int remove_index = -1;
        for (std::size_t i = 0; i < phase_inputs.mask.points.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::SetNextItemWidth(-1.0f);
            double offset = phase_inputs.mask.points[i].offset_Hz;
            if (utils::inputFrequency("##pn_offset", offset, 100.0, 1000.0, "%.4g", 1e-3, 1e12,
                                      1.0)) {
                phase_inputs.mask.points[i].offset_Hz = offset;
                notifyChanged();
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1.0f);
            double level = phase_inputs.mask.points[i].level_dBcPerHz;
            if (utils::inputDouble("##pn_level", level, 1.0, 10.0, "%.2f", -300.0, 100.0)) {
                phase_inputs.mask.points[i].level_dBcPerHz = level;
                notifyChanged();
            }
            ImGui::TableSetColumnIndex(2);
            if (ImGui::SmallButton("Remove"))
                remove_index = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (remove_index >= 0) {
            phase_inputs.mask.points.erase(phase_inputs.mask.points.begin() + remove_index);
            notifyChanged();
        }
    }
    if (ImGui::SmallButton("Add L(f) point")) {
        phase_noise::MaskPoint point{1e3, -100.0};
        if (!phase_inputs.mask.points.empty()) {
            point = phase_inputs.mask.points.back();
            point.offset_Hz = std::min(point.offset_Hz * 10.0, 1e12);
            point.level_dBcPerHz -= 10.0;
        }
        phase_inputs.mask.points.push_back(point);
        notifyChanged();
    }

    ImGui::SeparatorText("Blockers");
    if (ImGui::BeginTable("phase_noise_blocker_table", 3,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Offset from wanted (Hz)");
        ImGui::TableSetupColumn("Level (dBm)");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        int remove_index = -1;
        for (std::size_t i = 0; i < phase_inputs.blockers.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::SetNextItemWidth(-1.0f);
            double offset = phase_inputs.blockers[i].offset_Hz;
            if (utils::inputFrequency("##pn_blocker_offset", offset, 100.0, 1000.0, "%.4g", 1e-3,
                                      1e12, 1.0)) {
                phase_inputs.blockers[i].offset_Hz = offset;
                notifyChanged();
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1.0f);
            double level = phase_inputs.blockers[i].level_dBm;
            if (utils::inputDouble("##pn_blocker_level", level, 1.0, 10.0, "%.2f", MIN_POWER,
                                   MAX_POWER)) {
                phase_inputs.blockers[i].level_dBm = level;
                notifyChanged();
            }
            ImGui::TableSetColumnIndex(2);
            if (ImGui::SmallButton("Remove"))
                remove_index = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (remove_index >= 0) {
            phase_inputs.blockers.erase(phase_inputs.blockers.begin() + remove_index);
            notifyChanged();
        }
    }
    if (ImGui::SmallButton("Add blocker")) {
        phase_inputs.blockers.push_back({1e6, -20.0});
        notifyChanged();
    }

    ImGui::SeparatorText("Bands");
    double integration_low = phase_inputs.integration_low_Hz;
    if (utils::inputFrequency("Integration low (Hz)", integration_low, 100.0, 1000.0, "%.4g", 1e-3,
                              1e12, 1.0)) {
        phase_inputs.integration_low_Hz = integration_low;
        notifyChanged();
    }
    double integration_high = phase_inputs.integration_high_Hz;
    if (utils::inputFrequency("Integration high (Hz)", integration_high, 100.0, 1000.0, "%.4g",
                              1e-3, 1e12, 1.0)) {
        phase_inputs.integration_high_Hz = integration_high;
        notifyChanged();
    }
    double spot_offset = phase_inputs.spot_offset_Hz;
    if (utils::inputFrequency("Spot offset (Hz)", spot_offset, 100.0, 1000.0, "%.4g", 1e-3, 1e12,
                              1.0)) {
        phase_inputs.spot_offset_Hz = spot_offset;
        notifyChanged();
    }

    ImGui::SeparatorText("Results");
    if (!m_phase_noise_result.valid) {
        ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.25f, 1.0f), "%s",
                           m_phase_noise_result.error.c_str());
        return;
    }
    ImGui::Text("Spot L(f) at %s: %.2f dBc/Hz", formatOffset(phase_inputs.spot_offset_Hz).c_str(),
                m_phase_noise_result.spot_dBcPerHz);
    ImGui::Text("Integrated noise: %.2f dBc", m_phase_noise_result.integrated_noise_dBc);
    ImGui::Text("Integrated phase: %.4g deg RMS", m_phase_noise_result.integrated_phase_deg);
    ImGui::Text("Integrated jitter: %s RMS", formatJitter(m_phase_noise_result.jitter_s).c_str());
    // The same phase-noise limit through the shared aperture-jitter helper.
    ImGui::Text("Phase-noise-limited SNR: %.2f dB",
                phase_noise::jitterLimitedSnr_dB(m_inputs.lo_Hz, m_phase_noise_result.jitter_s));
    if (m_phase_noise_result.reciprocal.has_blockers) {
        ImGui::Text("Reciprocal mixing in the IF channel: %.2f dBm",
                    m_phase_noise_result.reciprocal.noise_dBm);
    } else {
        ImGui::TextUnformatted("Reciprocal mixing: no blockers");
    }

    if (m_phase_noise_result.valid && phase_inputs.mask.points.size() >= 2) {
        auto points = phase_inputs.mask.points;
        std::sort(points.begin(), points.end(),
                  [](const phase_noise::MaskPoint &a, const phase_noise::MaskPoint &b) {
                      return a.offset_Hz < b.offset_Hz;
                  });
        std::vector<double> offsets;
        std::vector<double> levels;
        for (const auto &point : points) {
            offsets.push_back(point.offset_Hz);
            levels.push_back(point.level_dBcPerHz);
        }
        if (ImPlot::BeginPlot("Phase-noise mask", ImVec2(-1.0f, 190.0f))) {
            ImPlot::SetupAxes("Offset (Hz)", "L(f) (dBc/Hz)");
            ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
            ImPlot::PlotLine("L(f)", offsets.data(), levels.data(),
                             static_cast<int>(offsets.size()));
            ImPlot::EndPlot();
        }
    }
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
