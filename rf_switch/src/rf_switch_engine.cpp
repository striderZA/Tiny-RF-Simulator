#include "rf_switch_engine.h"
#include <cstdio>

RFSwitchEngine::RFSwitchEngine(int id, NodeGraphEngine &graph)
    : RFSwitchEngineBase(id, graph, "SPDT Switch", 1, 2) {
    if (m_graph)
        m_graph->setNodePinLabels(m_graph_node_id, {"COM"}, {"T1", "T2"});
}

int RFSwitchEngine::inputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0)
        return -1;
    if (index != 0)
        return -1;
    return m_graph->inputPinId(m_graph_node_id);
}

int RFSwitchEngine::outputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (index < 0 || static_cast<size_t>(index) >= node.output_pin_ids.size())
                return -1;
            return node.output_pin_ids[index];
        }
    }
    return -1;
}

void RFSwitchEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (beginUpdate(in_ptr))
        updateFanout(in_ptr, true);
}

std::string RFSwitchEngine::hoverSummary() const {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "SPDT: %s active | IL %.2f dB | ISO %.1f dB",
                  m_active_throw == 0 ? "T1" : "T2", m_insertion_loss_dB, m_isolation_dB);
    return buf;
}
