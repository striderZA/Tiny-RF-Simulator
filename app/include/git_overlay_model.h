#pragma once

#include "git_history_model.h"

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <utility>
#include <vector>

// UI-free graphical overlay diff (TRS-68). Classifies the selected old
// revision's components against the live graph's components using the same
// matcher the structural diff uses, and carries the old snapshot the node
// editor draws as ghosts. Read-only over git: the caller hands in revision
// texts it already fetched (GitHistoryModel::lastOldText()); no new git call
// happens here and none may be added.
namespace simulator::git_overlay {

// One classified node of the overlay.
enum class OverlayKind {
    // The live component has no old partner: green highlight on the live node.
    AddedLive,
    // The old component has no live partner: red ghost at its old position.
    RemovedOld,
    // A matched pair whose params differ: amber badge on the live node.
    ChangedLive,
    // A matched pair with identical params whose position moved: faint ghost
    // at the old position plus a "moved" badge on the live node.
    MovedLive,
    // A matched pair with identical params at an identical position. Overlay
    // mode draws nothing; the side-by-side old pane draws it.
    UnchangedLive,
};

// One classified node of the overlay.
struct OverlayNodeState {
    OverlayKind kind = OverlayKind::AddedLive;
    // For AddedLive / ChangedLive / MovedLive: the live graph node id.
    int live_node_id = -1;
    // For RemovedOld / ChangedLive / MovedLive: the old side's label
    // ("Type index", matching the diff table's 0-based row label).
    std::string old_label;
    // For AddedLive / ChangedLive / MovedLive: "Type node-id", like a canvas
    // node label.
    std::string label;
    // The old grid position (serialized "pos"); false when the old component
    // carries no position, so nothing is drawn at an old position.
    bool has_pos = false;
    float old_x = 0.0f;
    float old_y = 0.0f;
    // The live grid position (the widget's gridPositionForSave).
    float new_x = 0.0f;
    float new_y = 0.0f;
    // ChangedLive only: the changed parameter keys.
    std::vector<std::string> changed_params;
};

// One removed link between old components.
struct OverlayLinkState {
    int old_from = -1;
    int old_to = -1;
};

// One old link, canonicalized with the smaller component index as `from` and
// `reversed` recording the stored orientation (the parsed-link convention).
// The side-by-side old pane draws every old link; overlay mode draws only the
// removed ones.
struct OverlayOldLink {
    int old_from = -1;
    int old_to = -1;
    int from_port = 0;
    int to_port = 0;
    bool reversed = false;
};

// The classified overlay for one graph.
struct OverlayGraph {
    std::string name;
    std::vector<OverlayNodeState> nodes;
    std::vector<OverlayLinkState> removed_links;
    // Every old link (the parsed-link convention above). Overlay mode ignores
    // it; the side-by-side old pane draws it.
    std::vector<OverlayOldLink> old_links;
    // Old-component index -> old grid position, for drawing removed links:
    // an endpoint whose old component is unmatched sits at that old position,
    // and one whose partner matched attaches to the live node instead.
    std::map<int, std::pair<float, float>> link_endpoints;
    // Old-component index -> old grid position, for the side-by-side pane:
    // every old component that carries a serialized "pos", so the old pane's
    // links anchor at the old layout even when the pair moved in the live graph.
    std::map<int, std::pair<float, float>> old_positions;
    // "old label -> new label" for the overlay header, filled by the app from
    // the diff request; empty when unknown.
    std::string summary;
    // Non-empty when the overlay could not be built: the refusal reason shown
    // to the user. An empty status marks a usable overlay.
    std::string status;
};

// One live component the app gathered from the current engine.
struct OverlayLiveComponent {
    int node_id = -1;
    std::string type;
    nlohmann::json params = nlohmann::json::object();
    // The stable component identity of the owning graph node (TRS-69).
    std::string guid;
    bool has_pos = false;
    float x = 0.0f;
    float y = 0.0f;
};

// One live link between two live components, in the same component-index +
// port space the saved file uses (registry order), so an old link can be
// matched against the live wiring.
struct OverlayLiveLink {
    int from = -1;
    int from_port = 0;
    int to = -1;
    int to_port = 0;
};

class GitOverlayModel {
  public:
    // Classifies |old_project_json| against |live| for graph |graph_name|.
    // Reads the old revision only; the live side arrives pre-gathered. Returns
    // false and fills graph().status when the old text is unusable or does not
    // carry the named graph. |live_links| carries the live wiring in the same
    // component-index space as |live|; an old link survives when its endpoints
    // map onto an equal live link.
    bool build(const std::string &old_project_json, const std::vector<OverlayLiveComponent> &live,
               const std::string &graph_name, const std::vector<OverlayLiveLink> &live_links = {});

    // The last build's result. After a failed build the status names the
    // reason and the node list is empty.
    const OverlayGraph &graph() const { return m_graph; }

  private:
    OverlayGraph m_graph;
};

} // namespace simulator::git_overlay
