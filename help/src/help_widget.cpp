#include "help_widget.h"
#include <imgui.h>
#include <vector>

namespace {

struct HelpSection {
    const char *title;
    const char *bullets[12]; // max 12 bullets per section
    int bullet_count;
};

// Data-driven help content — add new sections here to extend the help window.
const HelpSection sections[] = {
    {"Navigating the Node Graph",
     {
         "Pan: middle-click drag",
         "Zoom: mouse wheel",
         "Select a node: left-click on it",
         "Select multiple nodes: Ctrl+click or rubber-band selection",
         "Delete: removes selected nodes and links while the Node Editor has focus",
         "Rotate a component 90°: select it and press R (or right-click > Rotate 90°); "
         "its ports and attached wires turn with it",
         "Undo: Ctrl+Z  Redo: Ctrl+Shift+Z or Ctrl+Y",
         "Align or distribute selected nodes: right-click one of them, then choose Align or "
         "Distribute",
         "Snap selected nodes to the grid: right-click one of them, then choose Snap selection to "
         "grid",
         "Drag snapping to the grid: Edit > Snap to Grid (off by default)",
         "Right-click canvas: open context menu to add components",
         "New here? Help > Tutorial runs a guided walkthrough of this workflow",
     },
     11},
    {"Adding and Removing Components",
     {
         "Right-click the canvas and choose a component from the context menu",
         "Or select a part in the Component Library and click Add",
         "Connect pins: click an output pin, drag to an input pin, release",
         "Disconnect: select the link and press Delete, or right-click and remove",
         "Remove a node: select it and press Delete",
     },
     5},
    {"Configuring Parameters",
     {
         "Select a node to load its properties in the docked Properties panel",
         "Press E over a component (or with one selected on the focused canvas) to open its "
         "Properties popup; press Esc or click outside to close it",
         "Use sliders, text fields, and dropdowns to adjust parameters",
         "Changes take effect immediately in the signal chain",
         "Use the Component Library to browse available parts with data files",
     },
     5},
    {"Viewing Signal Chain Results",
     {
         "Ctrl+click an output pin to probe it — the Spectrum Analyzer shows that node's signal",
         "Ctrl+click a node body to probe that node's first output (it also multi-selects)",
         "Up to eight probes supported, each with a distinct color",
         "Toggle individual probe trace visibility in the Spectrum Analyzer legend",
         "PFB Channelizer nodes show a channel overview and the selected channel's spectrum",
         "Each widget can be resized, docked, or hidden via the View menu",
         "Auxiliary panels (Receiver Requirements, RF Budget, Frequency Planner, Filter "
         "Designer, Filter Calculator, Test Flow, Agent, S-Parameter Viewer, this help, and "
         "Extensions) open docked in the Utility Space window beside the main window; drag any "
         "of them out or between the two windows freely, and toggle the second window itself "
         "from View > Utility Space",
         "Window visibility is saved and restored between sessions on Windows",
     },
     9},
    {"Using the Inspector Panel",
     {
         "The Inspector (Properties) panel shows details for the selected node",
         "Parameters include gain, frequency, attenuation, filter type, etc.",
         "Some components support Touchstone (.s2p to .s9p) data file loading",
         "The panel updates in real time as you change values",
     },
     4},
};

} // namespace

void HelpWidget::draw(const char *title, bool *p_open) {
    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }

    ImGui::Text("Tiny RF Simulator — Quick Reference");
    ImGui::Separator();
    ImGui::Spacing();

    for (const auto &section : sections) {
        if (ImGui::CollapsingHeader(section.title, ImGuiTreeNodeFlags_DefaultOpen)) {
            for (int i = 0; i < section.bullet_count; ++i) {
                ImGui::BulletText("%s", section.bullets[i]);
            }
            ImGui::Spacing();
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextDisabled("Press F1 or use Help > How to Use to toggle this window.");

    ImGui::End();
}
