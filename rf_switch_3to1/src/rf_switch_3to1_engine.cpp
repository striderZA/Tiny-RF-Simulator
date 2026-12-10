#include "rf_switch_3to1_engine.h"
#include "common.h"
#include <algorithm>
#include <cstdio>
#include <nlohmann/json.hpp>

RFSwitch3to1Engine::RFSwitch3to1Engine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "SP3T Switch (3:1)", 3, 1) {
    if (m_graph)
        m_graph->setNodePinLabels(m_graph_node_id, {"T1", "T2", "T3"}, {"COM"});
}

int RFSwitch3to1Engine::inputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0 || index < 0 || index >= 3)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (static_cast<size_t>(index) >= node.input_pin_ids.size())
                return -1;
            return node.input_pin_ids[index];
        }
    }
    return -1;
}
int RFSwitch3to1Engine::outputPinId(int index) const {
    return !m_graph || m_graph_node_id < 0 || index != 0 ? -1
                                                         : m_graph->outputPinId(m_graph_node_id);
}
void RFSwitch3to1Engine::setActiveThrow(int index) {
    m_active_throw = std::clamp(index, 0, 2);
    m_dirty = true;
}
void RFSwitch3to1Engine::setInsertionLoss_dB(double dB) {
    m_insertion_loss_dB = std::clamp(dB, 0.0, MAX_INSERTION_LOSS_DB);
    m_dirty = true;
}
void RFSwitch3to1Engine::setIsolation_dB(double dB) {
    m_isolation_dB = std::clamp(dB, 0.0, MAX_ISOLATION_DB);
    m_dirty = true;
}
bool RFSwitch3to1Engine::beginUpdate3(const Spectrum *a, const Spectrum *b, const Spectrum *c) {
    const Spectrum *inputs[] = {a, b, c};
    bool changed = m_dirty;
    for (int i = 0; i < 3; ++i)
        changed = changed || inputs[i] != m_cached_inputs[i] ||
                  (inputs[i] && inputs[i]->generation != m_cached_generations[i]);
    if (!changed)
        return false;
    m_dirty = false;
    for (int i = 0; i < 3; ++i) {
        m_cached_inputs[i] = inputs[i];
        m_cached_generations[i] = inputs[i] ? inputs[i]->generation : 0;
    }
    return true;
}
void RFSwitch3to1Engine::update(double dt) {
    (void)dt;
    const Spectrum *inputs[3] = {m_node.inputs.size() > 0 ? m_node.inputs[0] : nullptr,
                                 m_node.inputs.size() > 1 ? m_node.inputs[1] : nullptr,
                                 m_node.inputs.size() > 2 ? m_node.inputs[2] : nullptr};
    if (!beginUpdate3(inputs[0], inputs[1], inputs[2]))
        return;
    const Spectrum *selected = inputs[m_active_throw];
    auto &out = m_node.outputs[0];
    if (selected && !selected->frequencies.empty())
        out.frequencies = selected->frequencies;
    else {
        for (const Spectrum *input : inputs)
            if (input && !input->frequencies.empty()) {
                out.frequencies = input->frequencies;
                break;
            }
        if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);
    }
    const size_t n = out.frequencies.size();
    double gains[3] = {dbToLinear(-m_isolation_dB), dbToLinear(-m_isolation_dB),
                       dbToLinear(-m_isolation_dB)};
    gains[m_active_throw] = dbToLinear(-m_insertion_loss_dB);
    out.tones.clear();
    out.is_complex_baseband = false;
    // Keep the active throw first, matching SPDT 2:1. The Network Analyzer
    // resolves coincident tones by first index, so selected signal must beat leakage.
    for (int pass = 0; pass < 2; ++pass) {
        for (int port = 0; port < 3; ++port) {
            if ((port == m_active_throw) != (pass == 0))
                continue;
            const Spectrum *input = inputs[port];
            if (!input)
                continue;
            out.is_complex_baseband = out.is_complex_baseband || input->is_complex_baseband;
            for (const auto &tone : input->tones) {
                auto routed = tone;
                routed.power_dBm -= port == m_active_throw ? m_insertion_loss_dB : m_isolation_dB;
                out.tones.push_back(routed);
            }
        }
    }
    out.fs_Hz = selected ? selected->fs_Hz
                         : (inputs[0]   ? inputs[0]->fs_Hz
                            : inputs[1] ? inputs[1]->fs_Hz
                            : inputs[2] ? inputs[2]->fs_Hz
                                        : 0.0);
    out.phase_deg = selected && !selected->phase_deg.empty() ? selected->phase_deg
                                                             : std::vector<double>(n, 0.0);
    out.noise_W.assign(n, 0.0);
    out.noise_added_W.assign(n, 0.0);
    out.noise_total_W.resize(n);
    for (size_t bin = 0; bin < n; ++bin) {
        double propagated = 0.0;
        double sum_gain = 0.0;
        for (int port = 0; port < 3; ++port) {
            const Spectrum *input = inputs[port];
            if (input && bin < input->noise_total_W.size())
                propagated += gains[port] * input->noise_total_W[bin];
            sum_gain += gains[port];
        }
        out.noise_W[bin] = propagated;
        out.noise_added_W[bin] = k * T * std::max(0.0, 1.0 - sum_gain);
        out.noise_total_W[bin] = out.noise_W[bin] + out.noise_added_W[bin];
    }
    out.bumpGeneration();
}
nlohmann::json RFSwitch3to1Engine::serialize() const {
    return {{"active_throw", m_active_throw},
            {"insertion_loss_dB", m_insertion_loss_dB},
            {"isolation_dB", m_isolation_dB}};
}
void RFSwitch3to1Engine::deserialize(const nlohmann::json &j) {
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
        }
    }
    setInsertionLoss_dB(j.value("insertion_loss_dB", DEFAULT_INSERTION_LOSS_DB));
    setIsolation_dB(j.value("isolation_dB", DEFAULT_ISOLATION_DB));
    m_dirty = true;
}
std::string RFSwitch3to1Engine::hoverSummary() const {
    char text[128];
    std::snprintf(text, sizeof(text), "SP3T 3:1: T%d active | IL %.2f dB | ISO %.1f dB",
                  m_active_throw + 1, m_insertion_loss_dB, m_isolation_dB);
    return text;
}
