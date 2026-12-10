#include "graph_editor_actions.h"
#include <algorithm>
#include <utility>

GraphEditorActions::GraphEditorActions(CircuitRuntime &runtime) : m_runtime(runtime) {}

bool GraphEditorActions::addProbePin(int pin_id) { return m_runtime.m_graph.addProbePin(pin_id); }

bool GraphEditorActions::removeProbePin(int pin_id) {
    return m_runtime.m_graph.removeProbePin(pin_id);
}

void GraphEditorActions::clearProbes() { m_runtime.m_graph.clearProbes(); }

void GraphEditorActions::setProbePins(const std::vector<int> &pins) {
    m_runtime.m_graph.clearProbes();
    for (int pin_id : pins)
        m_runtime.m_graph.addProbePin(pin_id);
}

int GraphEditorActions::createGroup(std::string name, std::vector<int> member_node_ids) {
    return m_runtime.m_graph.addGroup(std::move(name), std::move(member_node_ids));
}

int GraphEditorActions::restoreGroup(int group_id, const GroupState &state) {
    if (m_runtime.m_graph.groupById(group_id))
        return -1;

    const int prior_next_group_id = m_runtime.m_graph.nextGroupId();
    // addGroup() allocates from the counter, so seeding it with group_id recreates the old id.
    m_runtime.m_graph.setNextGroupId(group_id);
    int created = -1;
    try {
        created = m_runtime.m_graph.addGroup(state.name, state.members);
    } catch (...) {
        // The counter was lowered before the call; restore it before the
        // exception leaves.
        m_runtime.m_graph.setNextGroupId(
            std::max(prior_next_group_id, m_runtime.m_graph.nextGroupId()));
        throw;
    }
    // addGroup() always creates the group collapsed; apply the recorded flag.
    if (created >= 0)
        m_runtime.m_graph.setGroupCollapsed(created, state.collapsed);
    m_runtime.m_graph.setNextGroupId(
        std::max(prior_next_group_id, m_runtime.m_graph.nextGroupId()));
    return created;
}

bool GraphEditorActions::removeGroup(int group_id) {
    if (!m_runtime.m_graph.groupById(group_id))
        return false;
    m_runtime.m_graph.removeGroup(group_id);
    return true;
}

bool GraphEditorActions::renameGroup(int group_id, std::string name) {
    if (!m_runtime.m_graph.groupById(group_id))
        return false;
    m_runtime.m_graph.renameGroup(group_id, std::move(name));
    return true;
}

bool GraphEditorActions::setGroupCollapsed(int group_id, bool collapsed) {
    if (!m_runtime.m_graph.groupById(group_id))
        return false;
    m_runtime.m_graph.setGroupCollapsed(group_id, collapsed);
    return true;
}

void GraphEditorActions::selectGroup(int group_id) {
    m_runtime.m_graph.setSelectedGroupId(group_id);
}

bool GraphEditorActions::setNodePartNumber(int node_id, std::string part_number) {
    const auto &nodes = m_runtime.m_graph.nodes();
    if (std::none_of(nodes.begin(), nodes.end(),
                     [node_id](const GraphNode &node) { return node.node_id == node_id; }))
        return false;
    m_runtime.m_graph.setNodePartNumber(node_id, part_number);
    return true;
}

bool GraphEditorActions::setNodeRotation(int node_id, int quarters) {
    const auto &nodes = m_runtime.m_graph.nodes();
    if (std::none_of(nodes.begin(), nodes.end(),
                     [node_id](const GraphNode &node) { return node.node_id == node_id; }))
        return false;
    m_runtime.m_graph.setNodeRotation(node_id, quarters);
    return true;
}

bool GraphEditorActions::setNodeFootprintRotation(int node_id, int quarters) {
    const auto &nodes = m_runtime.m_graph.nodes();
    if (std::none_of(nodes.begin(), nodes.end(),
                     [node_id](const GraphNode &node) { return node.node_id == node_id; }))
        return false;
    m_runtime.m_graph.setNodeFootprintRotation(node_id, quarters);
    return true;
}

bool GraphEditorActions::setNodeGuid(int node_id, std::string guid) {
    const auto &nodes = m_runtime.m_graph.nodes();
    if (std::none_of(nodes.begin(), nodes.end(),
                     [node_id](const GraphNode &node) { return node.node_id == node_id; }))
        return false;
    m_runtime.m_graph.setNodeGuid(node_id, guid);
    return true;
}

void GraphEditorActions::resetForProjectReplacement() {
    m_runtime.m_graph.clearProbes();
    while (!m_runtime.m_graph.groups().empty())
        m_runtime.m_graph.removeGroup(m_runtime.m_graph.groups().back().id);
    m_runtime.m_graph.setSelectedGroupId(-1);
    m_runtime.m_graph.setNextGroupId(50000);
    m_runtime.m_graph.setNextBoundaryPinId(100000);
}

void GraphEditorActions::topologyChanged() {
    for (const auto &group : m_runtime.m_graph.groups())
        m_runtime.m_graph.rebuildGroupBoundaryPins(group.id);
}

void GraphEditorActions::replaceNodeReferences(int old_node_id, int new_node_id,
                                               const std::map<int, int> &pin_map) {
    m_runtime.m_graph.remapNodeReferences(old_node_id, new_node_id, pin_map);
}
