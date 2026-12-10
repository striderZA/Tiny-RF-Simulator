#include "rf_switch_1to4_engine.h"
#include "common.h"
#include <algorithm>
#include <cstdio>
#include <nlohmann/json.hpp>

RFSwitch1to4Engine::RFSwitch1to4Engine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "SP4T Switch (1:4)", 1, 4) {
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
void RFSwitch1to4Engine::setActiveThrow(int index) {
    m_active_throw = std::clamp(index, 0, 3);
    m_dirty = true;
}
void RFSwitch1to4Engine::setInsertionLoss_dB(double dB) {
    m_insertion_loss_dB = std::clamp(dB, 0.0, MAX_INSERTION_LOSS_DB);
    m_dirty = true;
}
void RFSwitch1to4Engine::setIsolation_dB(double dB) {
    m_isolation_dB = std::clamp(dB, 0.0, MAX_ISOLATION_DB);
    m_dirty = true;
}
void RFSwitch1to4Engine::update(double dt) {
    (void)dt;
    const Spectrum *in = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!beginUpdate(in))
        return;
    for (size_t port = 0; port < m_node.outputs.size(); ++port) {
        auto &out = m_node.outputs[port];
        const bool selected = static_cast<int>(port) == m_active_throw;
        const double loss = selected ? m_insertion_loss_dB : m_isolation_dB;
        const double gain = dbToLinear(-loss);
        if (in && !in->frequencies.empty())
            out.frequencies = in->frequencies;
        else if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);
        const size_t n = out.frequencies.size();
        out.tones = in ? in->tones : std::vector<Spectrum::Tone>{};
        for (auto &tone : out.tones)
            tone.power_dBm -= loss;
        out.is_complex_baseband = in && in->is_complex_baseband;
        out.fs_Hz = in ? in->fs_Hz : 0.0;
        out.phase_deg = in && !in->phase_deg.empty() ? in->phase_deg : std::vector<double>(n, 0.0);
        out.noise_W.resize(n);
        out.noise_added_W.resize(n);
        out.noise_total_W.resize(n);
        for (size_t bin = 0; bin < n; ++bin) {
            const double noise =
                in && bin < in->noise_total_W.size() ? in->noise_total_W[bin] : 0.0;
            out.noise_W[bin] = gain * noise;
            out.noise_added_W[bin] = k * T * (1.0 - gain);
            out.noise_total_W[bin] = out.noise_W[bin] + out.noise_added_W[bin];
        }
        out.bumpGeneration();
    }
}
nlohmann::json RFSwitch1to4Engine::serialize() const {
    return {{"active_throw", m_active_throw},
            {"insertion_loss_dB", m_insertion_loss_dB},
            {"isolation_dB", m_isolation_dB}};
}
void RFSwitch1to4Engine::deserialize(const nlohmann::json &j) {
    if (j.contains("active_throw")) {
        if (j["active_throw"].is_number_integer())
            setActiveThrow(j["active_throw"].get<int>());
        else if (j["active_throw"].is_string()) {
            const auto name = j["active_throw"].get<std::string>();
            if (name == "T1")
                setActiveThrow(0);
            else if (name == "T2")
                setActiveThrow(1);
            else if (name == "T3")
                setActiveThrow(2);
            else if (name == "T4")
                setActiveThrow(3);
        }
    }
    setInsertionLoss_dB(j.value("insertion_loss_dB", DEFAULT_INSERTION_LOSS_DB));
    setIsolation_dB(j.value("isolation_dB", DEFAULT_ISOLATION_DB));
    m_dirty = true;
}
std::string RFSwitch1to4Engine::hoverSummary() const {
    char text[128];
    std::snprintf(text, sizeof(text), "SP4T 1:4: T%d active | IL %.2f dB | ISO %.1f dB",
                  m_active_throw + 1, m_insertion_loss_dB, m_isolation_dB);
    return text;
}
