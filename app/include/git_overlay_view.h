#pragma once

#include "git_overlay_model.h"
#include "ui_tokens.h"

#include <imgui.h>

#include <string>
#include <vector>

// Drawing seam for the graphical overlay diff (TRS-68). Takes the classified
// OverlayGraph and paints it onto a draw list: red translucent ghosts at old
// positions for removed components, faint ghosts plus a moved cue for moved
// pairs, badge cues on the live node positions for changed pairs and green
// cues for added components, red polylines for removed links, and a summary
// line. Pure drawing: no ImGui state, no model logic, nothing interactive.
namespace simulator::git_overlay {

// Overlay palette over the app's shared tokens (ui_tokens.h). imU32FromRgb
// packs the same byte order IM_COL32 lists, so alpha is applied at the call.
inline constexpr ImU32 kOverlayAddedCue = ui_tokens::imU32FromRgb(ui_tokens::kStatusPass, 255);
inline constexpr ImU32 kOverlayRemovedFill = ui_tokens::imU32FromRgb(ui_tokens::kStatusFail, 40);
inline constexpr ImU32 kOverlayRemovedOutline =
    ui_tokens::imU32FromRgb(ui_tokens::kStatusFail, 200);
inline constexpr ImU32 kOverlayRemovedLink = ui_tokens::imU32FromRgb(ui_tokens::kStatusFail, 160);
inline constexpr ImU32 kOverlayChangedCue = ui_tokens::imU32FromRgb(ui_tokens::kStatusWarn, 255);
inline constexpr ImU32 kOverlayMovedCue = ui_tokens::imU32FromRgb(ui_tokens::kStatusWarn, 200);
inline constexpr ImU32 kOverlayMovedGhost =
    ui_tokens::imU32FromRgb(ui_tokens::kOverlayMovedGhost, 70);
inline constexpr ImU32 kOverlayGhostText = ui_tokens::imU32FromRgb(ui_tokens::kStatusFail, 255);

// Draws `graph` shifted by `origin` (editor-space to canvas-space). The node
// body box matches the live canvas: 96x64. A node with no old position draws
// nothing for its old-side ghost.
void drawOverlayDiff(ImDrawList *draw_list, const OverlayGraph &graph, const ImVec2 &origin);

// Draws the old revision as a full schematic pane (the side-by-side toggle):
// every old component with a position as a plain outline box labelled with its
// old label, plus every old link between positioned endpoints. Reads the same
// OverlayGraph; the unchanged and moved states draw like the live canvas they
// represent.
void drawOldGraphPane(ImDrawList *draw_list, const OverlayGraph &graph, const ImVec2 &origin);

} // namespace simulator::git_overlay
