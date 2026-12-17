#pragma once

#include "utils.h"
#include <cfloat>
#include <cstring>
#include <utility>

namespace property_fields {

// Size from the font, not the value: reserve space for digits and two steppers.
inline float stepperWidth() {
    const auto &style = ImGui::GetStyle();
    return ImGui::CalcTextSize("-000000.00").x +
           2 * (style.FramePadding.x + ImGui::GetFrameHeight() + style.ItemInnerSpacing.x);
}

// Use hidden ImGui labels so the same input keeps focus as the label reflows.
inline void field(const char *id, const char *label = nullptr, float column_width = 0.0f) {
    if (!label)
        label = id + 2; // callers use "##Label" for the widget ID
    const auto &style = ImGui::GetStyle();
    const char *end = std::strstr(label, "##");
    const float label_width = ImGui::CalcTextSize("Ref Insertion Loss (dB)").x;
    if (column_width == 0.0f &&
        ImGui::GetContentRegionAvail().x >= label_width + style.ItemSpacing.x + stepperWidth() &&
        ImGui::CalcTextSize(label, end).x <= label_width) {
        const float start = ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label, end);
        ImGui::SameLine(start + label_width + style.ItemSpacing.x);
    } else {
        if (column_width > 0.0f)
            ImGui::AlignTextToFramePadding();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(label, end);
        ImGui::PopTextWrapPos();
    }
    ImGui::SetNextItemWidth(column_width > 0.0f ? column_width : -FLT_MIN);
}

// Repeated records use equal columns when every cell can fit its label and input.
// Groups align the tops of cells without introducing a second ID scope.
class RecordFields {
  public:
    RecordFields(int count, const char *widest_label) {
        const auto &style = ImGui::GetStyle();
        const float width = std::floor(
            (ImGui::GetContentRegionAvail().x - (count - 1) * style.ItemSpacing.x) / count);
        if (width >= std::max(stepperWidth(), ImGui::CalcTextSize(widest_label).x))
            m_width = width;
    }

    template <typename Draw> auto draw(const char *id, const char *label, Draw submit) {
        if (m_width > 0.0f) {
            if (!m_first)
                ImGui::SameLine();
            ImGui::BeginGroup();
        }
        field(id, label, m_width);
        const auto result = submit(id);
        if (m_width > 0.0f)
            ImGui::EndGroup();
        m_first = false;
        return result;
    }

  private:
    float m_width = 0.0f;
    bool m_first = true;
};

template <typename... Args> bool inputDouble(const char *id, Args &&...args) {
    field(id);
    return utils::inputDouble(id, std::forward<Args>(args)...);
}

template <typename... Args> bool inputFrequency(const char *id, Args &&...args) {
    field(id);
    return utils::inputFrequency(id, std::forward<Args>(args)...);
}

inline float buttonWidth(const char *label) {
    return ImGui::CalcTextSize(label, nullptr, true).x + 2 * ImGui::GetStyle().FramePadding.x;
}

inline void sameLineIfFits(float next_width) {
    const auto &style = ImGui::GetStyle();
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + next_width <= right)
        ImGui::SameLine();
}

} // namespace property_fields
