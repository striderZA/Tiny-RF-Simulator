#include "coupler_engine.h"
#include "logging_core.h"
#include "passive_port_network.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <nlohmann/json.hpp>

DirectionalCouplerEngine::DirectionalCouplerEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Directional Coupler", PORTS, PORTS) {
    if (m_graph)
        m_graph->setNodePinLabels(m_graph_node_id, {"1", "2", "3", "4"}, {"1", "2", "3", "4"});
}

int DirectionalCouplerEngine::inputPinId(int port) const {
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

int DirectionalCouplerEngine::outputPinId(int port) const {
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

void DirectionalCouplerEngine::setInsertionLoss_dB(double dB) {
    m_insertion_loss_dB = std::clamp(dB, 0.0, MAX_INSERTION_LOSS_DB);
    m_dirty = true;
}

void DirectionalCouplerEngine::setCoupling_dB(double dB) {
    m_coupling_dB = std::clamp(dB, 0.0, MAX_COUPLING_DB);
    m_dirty = true;
}

void DirectionalCouplerEngine::setDirectivity_dB(double dB) {
    m_directivity_dB = std::clamp(dB, 0.0, MAX_DIRECTIVITY_DB);
    m_dirty = true;
}

std::string DirectionalCouplerEngine::hoverSummary() const {
    if (!m_refusal_reason.empty())
        return "Directional Coupler: REFUSED, " + m_refusal_reason;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "Directional Coupler: IL %.2f dB | C %.1f dB | D %.1f dB",
                  m_insertion_loss_dB, m_coupling_dB, m_directivity_dB);
    return buf;
}

nlohmann::json DirectionalCouplerEngine::serialize() const {
    return {{"insertion_loss_dB", m_insertion_loss_dB},
            {"coupling_dB", m_coupling_dB},
            {"directivity_dB", m_directivity_dB}};
}

void DirectionalCouplerEngine::deserialize(const nlohmann::json &j) {
    setInsertionLoss_dB(j.value("insertion_loss_dB", DEFAULT_INSERTION_LOSS_DB));
    setCoupling_dB(j.value("coupling_dB", DEFAULT_COUPLING_DB));
    setDirectivity_dB(j.value("directivity_dB", DEFAULT_DIRECTIVITY_DB));
    m_refusal_reason.clear();
    m_dirty = true;
}

void DirectionalCouplerEngine::update(double dt) {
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

    // Passive allocation: coupling and directivity determine the coupled and isolated
    // gains, while insertion loss sets the target through gain. If those paths would leave
    // less power than the insertion-loss target requires, the through path gets the
    // remaining power and the isolated path is capped so the row sum never exceeds unity
    // for any allowed parameter combination.
    const double coupled = std::min(1.0, dbToLinear(-m_coupling_dB));
    const double isolated_raw = dbToLinear(-(m_coupling_dB + m_directivity_dB));
    const double isolated = std::min(isolated_raw, std::max(0.0, 1.0 - coupled));
    const double remaining_after_split = std::max(0.0, 1.0 - coupled - isolated);
    const double through = std::min(dbToLinear(-m_insertion_loss_dB), remaining_after_split);
    std::array<std::array<double, PORTS>, PORTS> gains{};
    gains[1][0] = through;
    gains[2][0] = coupled;
    gains[3][0] = isolated;
    gains[0][1] = through;
    gains[3][1] = coupled;
    gains[2][1] = isolated;
    gains[3][2] = through;
    gains[0][2] = coupled;
    gains[1][2] = isolated;
    gains[2][3] = through;
    gains[1][3] = coupled;
    gains[0][3] = isolated;
    passive_port_network::update<PORTS>(m_node, inputs, gains, m_refusal_reason);
    if (!m_refusal_reason.empty())
        LOG_WARN("Directional Coupler: %s; output refused.", m_refusal_reason.c_str());
}
