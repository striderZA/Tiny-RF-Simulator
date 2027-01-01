#pragma once

#include <cstdint>

// Shared colour tokens for the app's visual identity, UI-free so every layer
// (engines, ImGui widgets, and the HTML design-report writer) reads the same
// constants. Values are packed 0xRRGGBB; ImGui consumers convert them with
// `rgbToImU32()` (node_graph/include/node_graph_engine.h) or the IM_COL32
// layout, CSS consumers print them as #rrggbb.
//
// Adding a colour here, not at a call site, is the rule: a second hard-coded
// value for the same role is a defect.
namespace ui_tokens {

// Status semantics (rf_view_ui.h). pass/fail/warn are the byte forms of
// rf_view_ui's ImVec4 status colours.
inline constexpr uint32_t kStatusPass = 0x40D959; // rgb(64, 217, 89)
inline constexpr uint32_t kStatusFail = 0xFF5959; // rgb(255, 89, 89)
inline constexpr uint32_t kStatusWarn = 0xFFC740; // rgb(255, 199, 64)

// Git overlay diff (git_overlay_view.h). The moved ghost's faint grey has no
// shared role yet; it lives here so the overlay stays the one definition.
inline constexpr uint32_t kOverlayMovedGhost = 0xB0B8C4;

// Destructive-action tokens (ui_theme.h). #FF8A80 on #3A1A1A measures 6.85:1,
// WCAG 2.1.
inline constexpr uint32_t kDangerFill = 0x3A1A1A;
inline constexpr uint32_t kDangerHovered = 0x4A2020;
inline constexpr uint32_t kDangerActive = 0x5A2626;
inline constexpr uint32_t kDangerText = 0xFF8A80;

// Node-editor canvas surfaces (node_graph_widget.cpp setupDarkTheme()).
inline constexpr uint32_t kCanvasEditorBg = 0x14141C;
inline constexpr uint32_t kCanvasGridBg = 0x1E1E26;
inline constexpr uint32_t kCanvasGridLine = 0x323241;
inline constexpr uint32_t kCanvasGridLinePrimary = 0x373748;
inline constexpr uint32_t kCanvasLink = 0xB4B4C8;
inline constexpr uint32_t kCanvasNodeBg = 0x232330;
inline constexpr uint32_t kCanvasNodeOutline = 0x505064;
inline constexpr uint32_t kCanvasTitleBar = 0x3C3C50;
inline constexpr uint32_t kCanvasPin = 0xC8C8DC;
inline constexpr uint32_t kCanvasPinHovered = 0x78C8FF;

// Per-node-kind accent colours (themeColor(), node_graph_engine.h). The
// NodeKind enum is view-layer, so only the raw values live here.
inline constexpr uint32_t kAccentGenerator = 0x4ADE80;             // green
inline constexpr uint32_t kAccentAmplifier = 0xFB923C;             // orange
inline constexpr uint32_t kAccentMixer = 0xC084FC;                 // purple
inline constexpr uint32_t kAccentSplitter = 0xFACC15;              // amber
inline constexpr uint32_t kAccentAdc = 0x60A5FA;                   // blue
inline constexpr uint32_t kAccentPfb = 0x22D3EE;                   // cyan
inline constexpr uint32_t kAccentIdealFilter = 0x2DD4BF;           // teal
inline constexpr uint32_t kAccentCoaxCable = 0x94A3B8;             // slate
inline constexpr uint32_t kAccentEqualizer = 0x34D399;             // emerald
inline constexpr uint32_t kAccentAttenuator = 0x64B48C;            // muted green
inline constexpr uint32_t kAccentCombiner = 0xF87171;              // red
inline constexpr uint32_t kAccentSwitch = 0xE879F9;                // fuchsia (both SPDT families)
inline constexpr uint32_t kAccentDigitalStepAttenuator = 0x94C973; // light green
inline constexpr uint32_t kAccentS21Profile = 0xC084FC;            // light purple
inline constexpr uint32_t kAccentCirculator = 0x38BDF8;            // sky
inline constexpr uint32_t kAccentCoupler = 0xA3E635;               // lime
inline constexpr uint32_t kAccentPhaseShifter = 0xF0ABFC;          // light fuchsia
inline constexpr uint32_t kAccentAntenna = 0xF472B6;               // pink
inline constexpr uint32_t kAccentGroupCollapsed = 0x818CF8;        // indigo
inline constexpr uint32_t kAccentUnknown = 0x9CA3AF;               // gray

// Design-report plot series colours (design_report.cpp svgPlot). Screen values
// brightened to read on the dark plot surface; the print block darkens the
// same roles in cssVars(true).
inline constexpr uint32_t kPlotSeries1 = 0x6DB3F2; // blue
inline constexpr uint32_t kPlotSeries2 = 0xF0A04B; // orange
inline constexpr uint32_t kPlotSeries3 = 0x58C98A; // green

// Packs 0xRRGGBB as an opaque colour in ImGui's IM_COL32 layout (0xAABBGGRR, red in the low
// byte, blue in bits 16-23). ImGui consumers without the imgui include spell the layout out
// here; callers with `ImU32` cast the result directly.
constexpr uint32_t imU32FromRgb(uint32_t rgb, uint8_t alpha = 0xFF) {
    return (static_cast<uint32_t>(alpha) << 24) | ((rgb & 0x0000FFu) << 16) | (rgb & 0x00FF00u) |
           ((rgb >> 16) & 0x0000FFu);
}

} // namespace ui_tokens
