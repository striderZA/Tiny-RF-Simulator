#pragma once

#include "component_interface.h"
#include "component_type_registry.h"
#include "editor_commands.h"
#include "library_browser_widget.h"
#include "node_graph_engine.h"
#include "signal_node.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class AdcEngine;
class AmplifierEngine;
class CoaxCableEngine;
class EqualizerEngine;
class MixerEngine;
class SignalGeneratorEngine;
class SplitterEngine;
class Splitter4Engine;
class IdealFilterEngine;
class AttenuatorEngine;
class AntennaEngine;
class S21ProfileEngine;
class DigitalStepAttenuatorEngine;
class CombinerEngine;
class Combiner4Engine;
class CirculatorEngine;
class IsolatorEngine;
class DirectionalCouplerEngine;
class PhaseShifterEngine;
class PFBChannelizerEngine;
class RFSwitch2to1Engine;
class RFSwitch1to3Engine;
class RFSwitch3to1Engine;
class RFSwitch1to4Engine;
class RFSwitch4to1Engine;
class RFSwitchEngine;
class ComponentRegistry;
struct ComponentDefinition;
struct LibraryPart;
class AntennaTxWidget;
class AntennaRxWidget;

struct ViewToggles {
    bool *log = nullptr;
    bool *spectrum = nullptr;
    bool *properties = nullptr;
    bool *node_editor = nullptr;
};

class FileDialogService;

class InspectorPanel {
  public:
    // Group rename/ungroup/selection go through the editor command service,
    // which records the edit itself; parameter edits report via onParamChange.
    InspectorPanel(const NodeGraphEngine &graph, const ComponentRegistry &components,
                   EditorCommands &editor_commands);

    void draw(const char *title, bool *p_open = nullptr);
    // Draws and reports edits for an explicit target in the current ImGui host.
    // No selection, dock header, part replacement, or window lifetime is required.
    void drawComponentParameters(IComponentEngine &engine);
    static std::string componentLabel(const IComponentEngine &engine);
    // Out of line: the role-specific antenna widgets are forward-declared here.
    ~InspectorPanel();
    void setPFBs(const std::vector<PFBChannelizerEngine *> &pfbs) {
        const bool selection_survives =
            m_selected_pfb_index >= 0 && m_selected_pfb_index < static_cast<int>(pfbs.size()) &&
            m_selected_pfb_index < static_cast<int>(m_pfb_ptrs.size()) &&
            pfbs[m_selected_pfb_index] == m_pfb_ptrs[m_selected_pfb_index];
        m_pfb_ptrs = pfbs;
        if (m_selected_pfb_index >= static_cast<int>(m_pfb_ptrs.size()))
            m_selected_pfb_index = std::max(0, static_cast<int>(m_pfb_ptrs.size()) - 1);
        // A PFB was added/removed and the combo selection did not survive the
        // reshuffle: drop the anchor so draw() re-follows the graph selection.
        if (!selection_survives)
            m_pfb_combo_graph_id = -1;
    }
    // Vectors are owned by the caller (RfSimulatorApp) and stay stable across frames;
    // only their contents are rebuilt on add/remove, so storing the vector pointers
    // here is safe as long as we index into them fresh on every draw() call.
    void setPFBWindowVisibility(std::vector<bool> *grid_visible) {
        m_pfb_grid_visible = grid_visible;
    }

    std::function<void(int graph_node_id)> onRemoveNode;
    // Library parts the Replace picker lists for a placed library component.
    std::function<std::vector<LibraryPart>()> libraryParts;
    // Returns the node to display the inline result on: the successor on success,
    // or the unchanged predecessor on refusal.
    std::function<std::pair<int, std::string>(int graph_node_id, const ComponentDefinition &)>
        onSwapLibraryPart;
    std::function<void(const IComponentEngine &)> onParamChange;
    void setViewToggles(const ViewToggles &t) { m_viewToggles = t; }
    bool m_param_edited = false;

    // Called once at startup; wires ComponentTypeRegistry draw_inspector
    // callbacks to this panel's property drawers.
    void registerDrawers(ComponentTypeRegistry &registry);

    // True if a property drawer is registered for the given canonical type
    // key (e.g. "amplifier"). Exposed so tests can assert that every
    // ComponentTypeRegistry row has inspector coverage; a registry type with
    // no drawer logs an error from registerDrawers() instead of silently
    // rendering an empty properties panel.
    static bool hasDrawer(std::string_view type);

    void drawAmplifierProperties(AmplifierEngine &engine, int index);
    void drawCoaxCableProperties(CoaxCableEngine &engine, int index);

    // Async native file dialogs for the Browse buttons. The app sets the
    // service once; a null service (tests) leaves Browse as a no-op. A
    // completion re-resolves the engine by graph node id, so a component
    // removed while its dialog is open cannot dangle.
    void setFileDialogService(FileDialogService *service);
    // The IComponentEngine registered under |graph_node_id|, or null.
    IComponentEngine *resolveEngine(int graph_node_id);
    // Public seam for the amplifier Browse button (drawer reuse and tests):
    // opens the async S-parameter file dialog for |engine|.
    void browseSparamFile(AmplifierEngine &engine);
    void drawEqualizerProperties(EqualizerEngine &engine, int index);
    void drawMixerProperties(MixerEngine &engine, int index);
    void drawSplitterProperties(SplitterEngine &engine, int index);
    void drawSplitter4Properties(Splitter4Engine &engine, int index);
    void drawAntennaProperties(AntennaEngine &engine, int index);
    void drawS21ProfileProperties(S21ProfileEngine &engine);
    void drawAdcProperties(AdcEngine &engine, int index);
    void drawGeneratorProperties(SignalGeneratorEngine &engine, int index);
    void drawPFBProperties(PFBChannelizerEngine &engine);
    void drawIdealFilterProperties(IdealFilterEngine &engine, int index);
    void drawAttenuatorProperties(AttenuatorEngine &engine, int index);
    void drawDigitalStepAttenuatorProperties(DigitalStepAttenuatorEngine &engine, int index);
    void drawCombinerProperties(CombinerEngine &engine, int index);
    void drawCombiner4Properties(Combiner4Engine &engine, int index);
    void drawCirculatorProperties(CirculatorEngine &engine, int index);
    void drawIsolatorProperties(IsolatorEngine &engine, int index);
    void drawDirectionalCouplerProperties(DirectionalCouplerEngine &engine, int index);
    void drawPhaseShifterProperties(PhaseShifterEngine &engine, int index);
    void drawRFSwitchProperties(RFSwitchEngine &engine, int index);
    void drawRFSwitch2to1Properties(RFSwitch2to1Engine &engine, int index);
    void drawRFSwitch1to3Properties(RFSwitch1to3Engine &engine, int index);
    void drawRFSwitch3to1Properties(RFSwitch3to1Engine &engine, int index);
    void drawRFSwitch1to4Properties(RFSwitch1to4Engine &engine, int index);
    void drawRFSwitch4to1Properties(RFSwitch4to1Engine &engine, int index);
    void drawGroupPanel(int group_id);

  private:
    const NodeGraphEngine &m_graph;
    const ComponentRegistry *m_components = nullptr;
    EditorCommands &m_editor_commands;
    FileDialogService *m_dialogs = nullptr;
    std::vector<PFBChannelizerEngine *> m_pfb_ptrs;
    int m_selected_pfb_index = 0;
    // Graph-selected PFB id that the combo selection is anchored to; -1 means
    // draw() must re-follow the graph selection (initial state, or after the
    // PFB set changed underneath the selection).
    int m_pfb_combo_graph_id = -1;
    ViewToggles m_viewToggles;
    std::vector<bool> *m_pfb_grid_visible = nullptr;
    std::unique_ptr<AntennaTxWidget> m_tx_antenna_widget;
    std::unique_ptr<AntennaRxWidget> m_rx_antenna_widget;

    struct S21FrequencyGesture {
        unsigned int field_id = 0;
        uint64_t output_id = 0;
        int frame = -1;
        double original_Hz = 0.0;
        double pending_Hz = 0.0;
    } m_s21_frequency_gesture;

    struct Hit {
        const ComponentTypeDescriptor *desc = nullptr;
        IComponentEngine *engine = nullptr;
    };
    Hit findSelected() const;
    // Draws Replace for a placed library component; a manual component has no part.
    void drawPartPicker(const IComponentEngine &engine);
    // Runs the part swap picked this frame. It runs after the drawers, because a swap deletes the
    // engine they draw.
    void applyPendingPartSwap();
    // Runs the header's Remove after the drawers, for the same reason: the drawers still use the
    // engine this frame.
    void applyPendingRemove();
    LibraryPartPicker m_replacement_picker;
    bool m_include_other_part_types = false;
    const ComponentDefinition *m_pending_part = nullptr;
    int m_pending_part_node = -1;
    int m_pending_remove_node = -1;
    std::string m_part_swap_feedback;
    int m_part_swap_feedback_node = -1;
};
