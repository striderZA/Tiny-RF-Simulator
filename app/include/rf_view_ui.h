#pragma once

#include "imgui.h"
#include "receiver_requirements.h"
#include "receiver_requirements_widget.h"
#include "ui_tokens.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>

// Shared presentation primitives for the Receiver Requirements and RF Budget views. Everything
// here is non-interactive: a badge or a hint consumes a fixed amount of space and submits no
// focusable item, so window scrolling, keyboard navigation, and scripted item lookup stay
// predictable.
namespace rf_view_ui {

inline ImVec4 rgbColor(uint32_t rgb) {
    return ImVec4(static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
                  static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                  static_cast<float>(rgb & 0xFF) / 255.0f, 1.0f);
}
// The shared token header (core/include/ui_tokens.h) is the single source for the status
// colours; these wrappers keep the ImVec4 call sites.
inline ImVec4 passColor() { return rgbColor(ui_tokens::kStatusPass); }
inline ImVec4 failColor() { return rgbColor(ui_tokens::kStatusFail); }
inline ImVec4 warnColor() { return rgbColor(ui_tokens::kStatusWarn); }

inline const char *statusText(ReceiverRequirementStatus status) {
    switch (status) {
    case ReceiverRequirementStatus::NotConfigured:
        return "Not configured";
    case ReceiverRequirementStatus::InvalidConfiguration:
        return "Invalid configuration";
    case ReceiverRequirementStatus::Incomplete:
        return "Incomplete";
    case ReceiverRequirementStatus::Pass:
        return "Pass";
    case ReceiverRequirementStatus::Fail:
        return "Fail";
    }
    return "Incomplete";
}

inline ImVec4 statusColor(ReceiverRequirementStatus status) {
    switch (receiverRequirementStatusTone(status)) {
    case ReceiverRequirementStatusTone::PassGreen:
        return passColor();
    case ReceiverRequirementStatusTone::FailRed:
        return failColor();
    case ReceiverRequirementStatusTone::Neutral:
        return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

// A pill-shaped label. The text carries the meaning, so the colour is reinforcement only.
inline void tag(const char *text, const ImVec4 &color, bool dot) {
    const ImVec2 text_size = ImGui::CalcTextSize(text);
    const float pad_x = 6.0f;
    const float pad_y = 2.0f;
    const float dot_width = dot ? 8.0f : 0.0f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size(text_size.x + 2.0f * pad_x + dot_width, text_size.y + 2.0f * pad_y);
    const ImVec2 max(pos.x + size.x, pos.y + size.y);
    const float rounding = size.y * 0.5f;
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImU32 fill = ImGui::GetColorU32(ImVec4(color.x, color.y, color.z, color.w * 0.16f));
    const ImU32 edge = ImGui::GetColorU32(ImVec4(color.x, color.y, color.z, color.w * 0.55f));
    draw->AddRectFilled(pos, max, fill, rounding);
    draw->AddRect(pos, max, edge, rounding);
    if (dot)
        draw->AddCircleFilled(
            ImVec2(pos.x + pad_x + dot_width * 0.5f - 1.0f, pos.y + size.y * 0.5f), 2.5f,
            ImGui::GetColorU32(color));
    draw->AddText(ImVec2(pos.x + pad_x + dot_width, pos.y + pad_y), ImGui::GetColorU32(color),
                  text);
    ImGui::Dummy(size);
}

// A status pill; a tooltip is shown on hover when `tooltip` is non-null. `neutral` draws the
// pill in the disabled text colour, so results for the applied limits read as unverified while a
// draft is pending.
inline void statusBadge(ReceiverRequirementStatus status, const char *tooltip = nullptr,
                        bool neutral = false) {
    const bool dot =
        status == ReceiverRequirementStatus::Pass || status == ReceiverRequirementStatus::Fail;
    const ImVec4 color =
        neutral ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) : statusColor(status);
    tag(statusText(status), color, dot);
    if (tooltip && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tooltip);
}

// A dB or dBm value as text: three decimals with trailing zeros removed down to two, so 3.0103
// reads 3.01, 5.004 reads 5.004, and 19.5 reads 19.50. `decimals` is the rounding precision.
inline std::string formatDb(double value, int decimals = 3) {
    char text[400];
    std::snprintf(text, sizeof(text), "%.*f", decimals, value);
    std::string out = text;
    const std::size_t dot = out.find('.');
    if (dot == std::string::npos)
        return out; // inf or nan
    std::size_t end = out.size();
    while (end > dot + 3 && out[end - 1] == '0')
        --end;
    out.erase(end);
    return out;
}

// A value range as text: "low to high", or one value when the ends are equal. Ends that print the
// same at three decimals are shown to six, so a spread of a millionth or more still reads as a
// range.
inline std::string rangeText(double low, double high) {
    if (low == high)
        return formatDb(low);
    std::string low_text = formatDb(low);
    std::string high_text = formatDb(high);
    if (low_text == high_text) {
        low_text = formatDb(low, 6);
        high_text = formatDb(high, 6);
    }
    return low_text + " to " + high_text;
}

// The observed range of a metric as text, or "-" when nothing was measured.
inline std::string observedString(const ReceiverMetricEvaluation &metric, const char *unit) {
    if (!metric.observed_min || !metric.observed_max)
        return "-";
    return rangeText(*metric.observed_min, *metric.observed_max) + " " + unit;
}

// A limit as text for the result table: "19.50 to 20.50 dB", "max 5.00 dB", "min 10.00 dBm", or
// "-" when the metric is not required.
inline std::string limitRange(const std::optional<double> &low, const std::optional<double> &high,
                              const char *unit) {
    if (low && high)
        return formatDb(*low) + " to " + formatDb(*high) + " " + unit;
    if (high)
        return "max " + formatDb(*high) + " " + unit;
    if (low)
        return "min " + formatDb(*low) + " " + unit;
    return "-";
}

// A requirements mode's name as both Mode combos show it: "HF receive (budgeted)" when the mode
// has a budget record, the bare name otherwise.
inline std::string modeLabel(const std::string &name, bool budgeted) {
    return budgeted ? name + " (budgeted)" : name;
}

// The budget-state sentence both views open their not-budgeted hint with. Each view then names
// the action its user can take.
inline constexpr const char *kNotBudgetedLead = "Not budgeted for this mode.";

// One column of a fixed-width table: the short header it shows and the full name its hover tooltip
// gives. The short header keeps the column narrow; the tooltip keeps the abbreviation explained.
struct HeaderColumn {
    const char *header;
    const char *name;
};

// Sets up the columns and draws the header row; hovering a header shows its full name.
template <std::size_t N> void tableHeaders(const HeaderColumn (&columns)[N]) {
    for (const HeaderColumn &column : columns)
        ImGui::TableSetupColumn(column.header);
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    for (std::size_t index = 0; index < N; ++index) {
        ImGui::TableSetColumnIndex(static_cast<int>(index));
        ImGui::TableHeader(columns[index].header);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", columns[index].name);
    }
}

// The observed range of a metric, or a dash when nothing was measured.
inline void observedText(const ReceiverMetricEvaluation &metric, const char *unit) {
    if (!metric.observed_min || !metric.observed_max) {
        ImGui::TextDisabled("-");
        return;
    }
    ImGui::TextUnformatted(observedString(metric, unit).c_str());
}

// A status pill that also explains its worst case on hover.
inline void metricStatus(const ReceiverMetricEvaluation &metric, bool neutral = false) {
    std::string tooltip;
    if (metric.observed_min && metric.observed_max)
        tooltip = "Worst case: " + rangeText(*metric.observed_min, *metric.observed_max);
    statusBadge(metric.status, tooltip.empty() ? nullptr : tooltip.c_str(), neutral);
}

inline void sectionHeader(const char *label) {
    ImGui::Spacing();
    ImGui::SeparatorText(label);
    ImGui::Spacing();
}

inline void hint(const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

// Always consumes one text line, so a line that appears and disappears never shifts the
// controls below it.
inline void reservedLine(const char *text) {
    if (text && *text)
        ImGui::TextDisabled("%s", text);
    else
        ImGui::Dummy(ImVec2(0.0f, ImGui::GetTextLineHeight()));
}

// "%.2f" for a finite value; infinities are real budget results, not blanks.
inline void formatSeriesValue(double value, char *buffer, std::size_t size) {
    if (std::isinf(value))
        std::snprintf(buffer, size, "%s", value > 0.0 ? "+inf" : "-inf");
    else
        std::snprintf(buffer, size, "%.2f", value);
}

} // namespace rf_view_ui
