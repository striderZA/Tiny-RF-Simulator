#include "rf_switch_1to4_engine.h"
#include <cstdio>

RFSwitch1to4Engine::RFSwitch1to4Engine(int id, NodeGraphEngine &graph)
    : RFSwitchEngineBase(id, graph, "SP4T Switch (1:4)", 1, 4) {
    if (m_graph)
        m_graph->setNodePinLabels(m_graph_node_id, {"COM"}, {"T1", "T2", "T3", "T4"});
}
int RFSwitch1to4Engine::inputPinId(int index) const {
    return !m_graph || m_graph_node_id < 0 || index != 0 ? -1
                                                         : m_graph->inputPinId(m_graph_node_id);
}
int RFSwitch1to4Engine::outputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0 || index < 0 || index >= 4)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (static_cast<size_t>(index) >= node.output_pin_ids.size())
                return -1;
            return node.output_pin_ids[index];
        }
    }
    return -1;
}
void RFSwitch1to4Engine::update(double dt) {
    (void)dt;
    const Spectrum *in = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (beginUpdate(in))
        updateFanout(in, false);
}
std::string RFSwitch1to4Engine::hoverSummary() const {
    char text[128];
    std::snprintf(text, sizeof(text), "SP4T 1:4: T%d active | IL %.2f dB | ISO %.1f dB",
                  m_active_throw + 1, m_insertion_loss_dB, m_isolation_dB);
    return text;
}
