#pragma once

#include "group.h"
#include "signal_node.h"
#include "spectrum_probe_slots.h"
#include "ui_tokens.h"
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

enum class LinkRefusalReason {
    None,
    InvalidPins,
    IncompatiblePorts,
    InputOccupied,
    Cycle,
};

struct LinkCreationResult {
    std::optional<int> link_id;
    LinkRefusalReason refusal_reason = LinkRefusalReason::None;
};

// Normalizes a signed quarter-turn count into 0-3 (TRS-90 glyph-only rotation).
int normalizeRotationQuarters(int quarters);

struct GraphNode {
    int node_id;
    std::vector<int> input_pin_ids;
    std::vector<int> output_pin_ids;
    SignalNode *signal_node;
    std::string label;
    std::string part_number; // library part number (e.g. "ZX60-33LN+"), empty for manual nodes
    // Stable per-component identity, persisted in the project file (TRS-69).
    // Empty only on a node whose assignment path has not run yet.
    std::string guid;

    // Per-pin labels for rendering (empty → default "IN"/"OUT")
    std::vector<std::string> input_labels;
    std::vector<std::string> output_labels;

    // Glyph-only rotation in quarter turns (0-3). Pins, wires, and the DSP stay
    // side-agnostic; only the schematic symbol drawing rotates (TRS-90).
    int rotation_quarters = 0;
    // Footprint rotation is independent of legacy glyph-only rotation.
    int footprint_rotation_quarters = 0;
};

struct GraphLink {
    int link_id;
    int start_pin_id;
    int end_pin_id;
};

// A resolved signal source: the owning node plus the output-port index whose
// Spectrum the link/probe carries. output_index == -1 means "no port" (null).
struct SignalSource {
    SignalNode *node = nullptr;
    int output_index = -1;
};

class NodeGraphEngine {
  public:
    int addNode(const std::string &label, SignalNode *signal_node, int num_inputs, int num_outputs);
    void removeNode(int node_id);
    void removeNodeForSignalNode(SignalNode *signal_node);

    int addLink(int start_pin, int end_pin);
    void removeLink(int link_id);
    void removeAllLinks();

    // Set internal ID counters for project save/load
    void setNextIds(int node_id, int pin_id, int link_id);
    int nextNodeId() const { return m_next_node_id; }
    int nextPinId() const { return m_next_pin_id; }
    int nextLinkId() const { return m_next_link_id; }

    int inputPinId(int node_id) const;
    int outputPinId(int node_id) const;

    SignalSource getSourceForInput(int input_pin_id) const;
    std::vector<SignalSource> getSourcesForInput(int input_pin_id) const;
    std::vector<int> topologicalOrder() const;

    // Structural editing-policy queries, evaluated by the editor and the
    // project loader before a link is committed. addLink() itself stays
    // permissive so callers that intentionally build multi-source inputs keep
    // working; the physical ADC->PFB rule lives separately in
    // graphLinkAllowed() and is applied alongside these at each commit point.
    // A pin that resolves to no node is treated as unconstrained, so callers
    // remain responsible for validating that the pins exist.
    // inputHasLink() is true when any existing link already terminates at
    // input_pin_id (the rewire pass honours only the first such link).
    bool inputHasLink(int input_pin_id) const;
    // wouldCreateCycle() is true when start_pin and end_pin already sit on the
    // same node, or when end_pin's node can reach start_pin's node through
    // existing links (so adding the edge would close a directed cycle). It is
    // false when either pin resolves to no node.
    bool wouldCreateCycle(int start_pin, int end_pin) const;
    // canAddLink() rejects a duplicate link into an occupied input pin and any
    // link that would introduce a cycle.
    bool canAddLink(int start_pin, int end_pin) const;

    static constexpr int MAX_PROBES = spectrum_probe_slots::kCapacity;

    const std::vector<int> &probePins() const { return m_probe_pins; }
    bool addProbePin(int pin_id);
    bool removeProbePin(int pin_id);
    void clearProbes();
    int probeSlotForPin(int pin_id) const;
    // The pin's probe colour slot (0..MAX_PROBES-1). Assigned when the probe is added and kept
    // while it exists, so removing another probe never recolours this one on the canvas.
    int probeColorSlotForPin(int pin_id) const;
    std::vector<SignalSource> probedSignalNodes() const;

    const std::vector<GraphNode> &nodes() const { return m_nodes; }
    const std::vector<GraphLink> &links() const { return m_links; }

    int nodeIdForPin(int pin_id) const;

    // Set pin labels for a node (for rendering in the node graph widget)
    void setNodePinLabels(int node_id, const std::vector<std::string> &input_labels,
                          const std::vector<std::string> &output_labels);

    // Set the library part number for a node (for display in the node graph)
    void setNodePartNumber(int node_id, const std::string &part_number);

    // Set the glyph rotation of a node in quarter turns (normalized to 0-3).
    // False when the node does not exist.
    bool setNodeRotation(int node_id, int quarters);

    // Set the footprint rotation in quarter turns, normalized to 0-3.
    bool setNodeFootprintRotation(int node_id, int quarters);

    // Set the stable component GUID of a node (TRS-69). False when the node
    // does not exist; the stored value is never validated here (the callers
    // gate it through simulator::component_guid::isStable()).
    bool setNodeGuid(int node_id, const std::string &guid);

    // Group counter accessors for project save/load
    int nextGroupId() const { return m_next_group_id; }
    int nextBoundaryPinId() const { return m_next_boundary_pin_id; }
    void setNextGroupId(int id) { m_next_group_id = id; }
    void setNextBoundaryPinId(int id) { m_next_boundary_pin_id = id; }

    // Group operations
    int addGroup(std::string name, std::vector<int> member_node_ids);
    void removeGroup(int group_id, bool rebuild_cache = true);

    // Group collection + accessors
    const std::vector<Group> &groups() const { return m_groups; }
    const Group *groupById(int group_id) const;
    int numGroups() const { return static_cast<int>(m_groups.size()); }
    int selectedGroupId() const { return m_selected_group_id; }
    void setSelectedGroupId(int id);
    void renameGroup(int group_id, std::string name);
    void setGroupCollapsed(int group_id, bool collapsed);
    bool isGroupCollapsed(int group_id) const;
    void rebuildGroupBoundaryPins(int group_id);
    // Internal pin id of `group_id`'s first output boundary pin, or -1 when the
    // group has no cross-boundary output link. `NodeGraphWidget` derives both its
    // collapsed-block probe target and that block's probe hint from this, so the
    // hint cannot advertise a gesture with nothing to probe.
    int firstOutputBoundaryPin(int group_id) const;
    int groupIdForNode(int node_id) const;
    const std::vector<int> &groupsContainingNode(int node_id) const;

    // Re-targets the references that survive an in-place component replacement: group membership
    // moves from old_node_id to new_node_id, and each probed pin found in pin_map is replaced in
    // place so the probe keeps its slot. A probed pin absent from pin_map is left alone, so the
    // caller must refuse the replacement first; removeNode() would otherwise drop that probe.
    void remapNodeReferences(int old_node_id, int new_node_id, const std::map<int, int> &pin_map);

  private:
    int m_next_node_id = 1;
    int m_next_pin_id = 100;
    int m_next_link_id = 1000;
    int m_next_group_id = 50000;
    int m_next_boundary_pin_id = 100000;
    int m_selected_group_id = -1;
    std::vector<int> m_probe_pins;
    std::vector<int> m_probe_color_slots; // parallel to m_probe_pins, stable per probe
    std::vector<GraphNode> m_nodes;
    std::vector<GraphLink> m_links;
    std::vector<Group> m_groups;
    std::unordered_map<int, std::vector<int>> m_node_to_group_cache;

    void rebuildNodeToGroupCache();
    void removeNodeAt(std::vector<GraphNode>::iterator it);
};

// View-layer component type. Used by NodeGraphWidget to pick a color and
// schematic symbol. The engine never reads, stores, or returns this type;
// it is derived from GraphNode::label at render time.
enum class NodeKind {
    Unknown,
    Generator,
    Amplifier,
    Splitter,
    Splitter1to4,
    Mixer,
    Adc,
    PFB,
    IdealFilter,
    CoaxCable,
    Equalizer,
    Attenuator,
    Combiner,
    Combiner4to1,
    RFSwitchSPDT,
    RFSwitchSPDT2to1,
    RFSwitchSP3T1to3,
    RFSwitchSP3T3to1,
    RFSwitchSP4T1to4,
    RFSwitchSP4T4to1,
    DigitalStepAttenuator,
    Antenna,
    S21Profile,
    Circulator,
    Isolator,
    DirectionalCoupler,
    PhaseShifter,
    GroupCollapsed
};

// Packs 0xRRGGBB as an opaque colour in ImGui's IM_COL32 layout (0xAABBGGRR, red in the low
// byte, blue in bits 16-23). The engine has no imgui include, so the layout is spelled out here
// via ui_tokens::imU32FromRgb; the widget casts the result to ImU32 without swapping channels.
constexpr uint32_t rgbToImU32(uint32_t rgb) { return ui_tokens::imU32FromRgb(rgb); }

// Per-NodeKind colour, in IM_COL32 layout (see rgbToImU32). The values come
// from the shared token header (core/include/ui_tokens.h); this switch only
// maps the view-layer NodeKind onto them.
inline uint32_t themeColor(NodeKind k) {
    using namespace ui_tokens;
    switch (k) {
    case NodeKind::Generator:
        return rgbToImU32(kAccentGenerator);
    case NodeKind::Amplifier:
        return rgbToImU32(kAccentAmplifier);
    case NodeKind::Mixer:
        return rgbToImU32(kAccentMixer);
    case NodeKind::Splitter:
    case NodeKind::Splitter1to4:
        return rgbToImU32(kAccentSplitter);
    case NodeKind::Adc:
        return rgbToImU32(kAccentAdc);
    case NodeKind::PFB:
        return rgbToImU32(kAccentPfb);
    case NodeKind::IdealFilter:
        return rgbToImU32(kAccentIdealFilter);
    case NodeKind::CoaxCable:
        return rgbToImU32(kAccentCoaxCable);
    case NodeKind::Equalizer:
        return rgbToImU32(kAccentEqualizer);
    case NodeKind::Attenuator:
        return rgbToImU32(kAccentAttenuator);
    case NodeKind::Combiner:
    case NodeKind::Combiner4to1:
        return rgbToImU32(kAccentCombiner);
    case NodeKind::RFSwitchSPDT:
    case NodeKind::RFSwitchSPDT2to1:
    case NodeKind::RFSwitchSP3T1to3:
    case NodeKind::RFSwitchSP3T3to1:
    case NodeKind::RFSwitchSP4T1to4:
    case NodeKind::RFSwitchSP4T4to1:
        return rgbToImU32(kAccentSwitch);
    case NodeKind::DigitalStepAttenuator:
        return rgbToImU32(kAccentDigitalStepAttenuator);
    case NodeKind::Antenna:
        return rgbToImU32(kAccentAntenna);
    case NodeKind::S21Profile:
        return rgbToImU32(kAccentS21Profile);
    case NodeKind::Circulator:
    case NodeKind::Isolator:
        return rgbToImU32(kAccentCirculator);
    case NodeKind::DirectionalCoupler:
        return rgbToImU32(kAccentCoupler);
    case NodeKind::PhaseShifter:
        return rgbToImU32(kAccentPhaseShifter);
    case NodeKind::GroupCollapsed:
        return rgbToImU32(kAccentGroupCollapsed);
    case NodeKind::Unknown: // fallthrough
    default:
        return rgbToImU32(kAccentUnknown);
    }
}
