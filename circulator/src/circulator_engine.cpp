#include "circulator_engine.h"
#include "logging_core.h"
#include "passive_port_network.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <nlohmann/json.hpp>

CirculatorEngine::CirculatorEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Circulator", PORTS, PORTS) {
    if (m_graph)
        m_graph->setNodePinLabels(m_graph_node_id, {"1", "2", "3"}, {"1", "2", "3"});
}

int CirculatorEngine::inputPinId(int port) const {
    if (!m_graph || m_graph_node_id < 0 || port < 0 || port >= PORTS)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (static_cast<size_t>(port) >= node.input_pin_ids.size())
                return -1;
            return node.input_pin_ids[port];
        }
    }
    return -1;
}

int CirculatorEngine::outputPinId(int port) const {
    if (!m_graph || m_graph_node_id < 0 || port < 0 || port >= PORTS)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (static_cast<size_t>(port) >= node.output_pin_ids.size())
                return -1;
            return node.output_pin_ids[port];
        }
    }
    return -1;
}

void CirculatorEngine::setInsertionLoss_dB(double dB) {
    m_insertion_loss_dB = std::clamp(dB, 0.0, MAX_INSERTION_LOSS_DB);
    m_dirty = true;
}

void CirculatorEngine::setIsolation_dB(double dB) {
    m_isolation_dB = std::clamp(dB, 0.0, MAX_ISOLATION_DB);
    m_dirty = true;
}

std::string CirculatorEngine::hoverSummary() const {
    if (!m_refusal_reason.empty())
        return "Circulator: REFUSED, " + m_refusal_reason;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "Circulator: 1→2→3→1 | IL %.2f dB | ISO %.1f dB",
                  m_insertion_loss_dB, m_isolation_dB);
    return buf;
}

nlohmann::json CirculatorEngine::serialize() const {
    return {{"insertion_loss_dB", m_insertion_loss_dB}, {"isolation_dB", m_isolation_dB}};
}

void CirculatorEngine::deserialize(const nlohmann::json &j) {
    setInsertionLoss_dB(j.value("insertion_loss_dB", DEFAULT_INSERTION_LOSS_DB));
    setIsolation_dB(j.value("isolation_dB", DEFAULT_ISOLATION_DB));
    m_refusal_reason.clear();
    m_dirty = true;
}

void CirculatorEngine::update(double dt) {
    (void)dt;
    const Spectrum *raw_inputs[PORTS] = {};
    for (int port = 0; port < PORTS; ++port)
        raw_inputs[port] =
            m_node.inputs.size() > static_cast<size_t>(port) ? m_node.inputs[port] : nullptr;
    if (!m_input_invalidation.beginUpdate(raw_inputs, m_dirty))
        return;
    std::array<const Spectrum *, PORTS> inputs{};
    for (int port = 0; port < PORTS; ++port)
        inputs[port] = raw_inputs[port];

    const double forward_gain = dbToLinear(-m_insertion_loss_dB);
    const double reverse_gain = dbToLinear(-m_isolation_dB);
    std::array<std::array<double, PORTS>, PORTS> gains{};
    for (int port = 0; port < PORTS; ++port) {
        gains[(port + 1) % PORTS][port] = forward_gain;
        gains[(port + 2) % PORTS][port] = reverse_gain;
    }
    passive_port_network::update<PORTS>(m_node, inputs, gains, m_refusal_reason);
    if (!m_refusal_reason.empty())
        LOG_WARN("Circulator: %s; output refused.", m_refusal_reason.c_str());
}
