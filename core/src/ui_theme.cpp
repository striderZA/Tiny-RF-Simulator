#include "ui_theme.h"

#include "ui_tokens.h"

namespace {

// The shared danger tokens packed into IM_COL32 layout (red in the low byte).
constexpr ImU32 kDangerFill = static_cast<ImU32>(ui_tokens::imU32FromRgb(ui_tokens::kDangerFill));
constexpr ImU32 kDangerHovered =
    static_cast<ImU32>(ui_tokens::imU32FromRgb(ui_tokens::kDangerHovered));
constexpr ImU32 kDangerActive =
    static_cast<ImU32>(ui_tokens::imU32FromRgb(ui_tokens::kDangerActive));
constexpr ImU32 kDangerText = static_cast<ImU32>(ui_tokens::imU32FromRgb(ui_tokens::kDangerText));

void pushDangerColors() {
    ImGui::PushStyleColor(ImGuiCol_Button, kDangerFill);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kDangerHovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kDangerActive);
    ImGui::PushStyleColor(ImGuiCol_Text, kDangerText);
}

} // namespace

namespace ui {

bool dangerButton(const char *label, const ImVec2 &size) {
    pushDangerColors();
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

bool dangerSmallButton(const char *label) {
    pushDangerColors();
    const bool pressed = ImGui::SmallButton(label);
    ImGui::PopStyleColor(4);
    return pressed;
}

} // namespace ui
