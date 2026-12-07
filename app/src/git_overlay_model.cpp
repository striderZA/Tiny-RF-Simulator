// GitOverlayModel (TRS-68): UI-free classification of an old revision against
// the live graph. One parser and one matcher — the exported seam of
// git_history_model.h — and thin classification on top.
#include <algorithm>
#include <map>
#include <utility>

#include "git_overlay_model.h"

namespace simulator::git_overlay {

using simulator::git_history::parseGraphsJson;

bool GitOverlayModel::build(const std::string &old_project_json,
                            const std::vector<OverlayLiveComponent> &live,
                            const std::string &graph_name,
                            const std::vector<OverlayLiveLink> &live_links) {
    m_graph = OverlayGraph{};

    const std::vector<simulator::git_history::ParsedGraphData> graphs =
        parseGraphsJson(old_project_json);
    const auto old_it = std::find_if(graphs.begin(), graphs.end(),
                                     [&](const simulator::git_history::ParsedGraphData &graph) {
                                         return graph.name == graph_name;
                                     });
    if (old_it == graphs.end()) {
        m_graph.status = "The older side has no graph named \"" + graph_name + "\".";
        return false;
    }

    // The live side keyed by its own type string for the matcher.
    std::vector<simulator::git_history::ParsedComponentData> new_components;
    new_components.reserve(live.size());
    for (const OverlayLiveComponent &component : live) {
        simulator::git_history::ParsedComponentData parsed;
        parsed.type = component.type;
        parsed.params = component.params;
        parsed.guid = component.guid;
        parsed.has_pos = component.has_pos;
        parsed.pos_x = component.x;
        parsed.pos_y = component.y;
        new_components.push_back(std::move(parsed));
    }

    const simulator::git_history::MatchResultData match =
        simulator::git_history::matchParsedComponents(old_it->components, new_components);

    // old index -> live component for remapped link endpoints and labels.
    std::map<int, const OverlayLiveComponent *> old_to_live;
    for (const auto &[old_index, new_index] : match.pairs)
        old_to_live[old_index] = &live[static_cast<std::size_t>(new_index)];

    // Label helper: "Type index", exactly how the diff table names a row
    // (componentLabel, 0-based). Live labels use the node id like the canvas.
    auto old_label = [&old_it](int old_index) {
        return old_it->components[static_cast<std::size_t>(old_index)].type + " " +
               std::to_string(old_index);
    };

    m_graph.name = graph_name;

    // Unmatched live components: AddedLive.
    for (std::size_t j = 0; j < live.size(); ++j) {
        if (match.new_matched[j])
            continue;
        const OverlayLiveComponent &live_component = live[j];
        OverlayNodeState node;
        node.kind = OverlayKind::AddedLive;
        node.live_node_id = live_component.node_id;
        node.label = live_component.type + " " + std::to_string(live_component.node_id);
        node.new_x = live_component.x;
        node.new_y = live_component.y;
        m_graph.nodes.push_back(std::move(node));
    }

    // Matched pairs: Changed or nothing (an identical pair with identical
    // position, or a pure move, splits out below).
    for (const auto &[old_index, new_index] : match.pairs) {
        const simulator::git_history::ParsedComponentData &old_component =
            old_it->components[static_cast<std::size_t>(old_index)];
        const OverlayLiveComponent &live_component = live[static_cast<std::size_t>(new_index)];

        const std::vector<std::string> changed_keys =
            simulator::git_history::changedParamKeys(old_component.params, live_component.params);

        const bool position_changed =
            old_component.has_pos != live_component.has_pos ||
            (old_component.has_pos &&
             (old_component.pos_x != live_component.x || old_component.pos_y != live_component.y));

        OverlayNodeState node;
        node.live_node_id = live_component.node_id;
        node.label = live_component.type + " " + std::to_string(live_component.node_id);
        node.old_label = old_label(old_index);
        node.has_pos = old_component.has_pos;
        node.old_x = old_component.pos_x;
        node.old_y = old_component.pos_y;
        node.new_x = live_component.x;
        node.new_y = live_component.y;

        if (!changed_keys.empty()) {
            node.kind = OverlayKind::ChangedLive;
            node.changed_params = std::move(changed_keys);
            m_graph.nodes.push_back(std::move(node));
        } else if (position_changed) {
            node.kind = OverlayKind::MovedLive;
            m_graph.nodes.push_back(std::move(node));
        } else {
            // Identical pair at an identical position: carries no cue; the
            // side-by-side old pane draws it.
            node.kind = OverlayKind::UnchangedLive;
            m_graph.nodes.push_back(std::move(node));
        }
    }

    // Unmatched old components: RemovedOld ghosts at their old positions.
    for (std::size_t i = 0; i < old_it->components.size(); ++i) {
        if (match.old_matched[i])
            continue;
        OverlayNodeState node;
        node.kind = OverlayKind::RemovedOld;
        node.old_label = old_label(static_cast<int>(i));
        const simulator::git_history::ParsedComponentData &old_component = old_it->components[i];
        node.has_pos = old_component.has_pos;
        node.old_x = old_component.pos_x;
        node.old_y = old_component.pos_y;
        m_graph.nodes.push_back(std::move(node));
    }

    // Removed links: an old link whose mapped endpoints no longer sit on an
    // equal live link. This includes links rewired away while both of their
    // components survived. A matched endpoint resolves to its live position,
    // an unmatched one to its own old position, so the view never misses.
    auto survives = [&](const simulator::git_history::ParsedLinkData &link) {
        const auto from_it = match.pairs.find(link.from);
        const auto to_it = match.pairs.find(link.to);
        if (from_it == match.pairs.end() || to_it == match.pairs.end())
            return false;
        // The parser canonicalizes the old link (smaller component index holds
        // `from`); the live file can store either direction, so canonicalize
        // the live side the same way before comparing. Ports follow their own
        // endpoints: a reversed comparison swaps the port pairs too.
        for (const OverlayLiveLink &live_link : live_links) {
            const bool same_direction =
                live_link.from == from_it->second && live_link.to == to_it->second;
            const bool reversed_direction =
                live_link.from == to_it->second && live_link.to == from_it->second;
            const bool forward = same_direction && live_link.from_port == link.from_port &&
                                 live_link.to_port == link.to_port;
            const bool reversed = reversed_direction && live_link.from_port == link.to_port &&
                                  live_link.to_port == link.from_port;
            if (forward || reversed)
                return true;
        }
        return false;
    };
    // Every old link, canonicalized like the parser (the smaller component
    // index holds `from`).
    for (const simulator::git_history::ParsedLinkData &link : old_it->links) {
        OverlayOldLink old_link;
        old_link.old_from = link.reversed ? link.to : link.from;
        old_link.old_to = link.reversed ? link.from : link.to;
        old_link.from_port = link.from_port;
        old_link.to_port = link.to_port;
        old_link.reversed = link.reversed;
        m_graph.old_links.push_back(old_link);
    }
    // The old pane's own position map: every old component with a serialized
    // "pos", regardless of matching.
    for (std::size_t i = 0; i < old_it->components.size(); ++i) {
        const simulator::git_history::ParsedComponentData &old_component = old_it->components[i];
        if (old_component.has_pos)
            m_graph.old_positions[static_cast<int>(i)] = {old_component.pos_x, old_component.pos_y};
    }

    for (const simulator::git_history::ParsedLinkData &link : old_it->links) {
        if (survives(link))
            continue;
        OverlayLinkState removed;
        removed.old_from = link.from;
        removed.old_to = link.to;
        m_graph.removed_links.push_back(removed);
        for (const int endpoint : {link.from, link.to}) {
            const auto live_it = old_to_live.find(endpoint);
            if (live_it != old_to_live.end())
                m_graph.link_endpoints[endpoint] = {live_it->second->x, live_it->second->y};
            else {
                const simulator::git_history::ParsedComponentData &old_component =
                    old_it->components[static_cast<std::size_t>(endpoint)];
                if (old_component.has_pos)
                    m_graph.link_endpoints[endpoint] = {old_component.pos_x, old_component.pos_y};
            }
        }
    }

    return true;
}

} // namespace simulator::git_overlay
