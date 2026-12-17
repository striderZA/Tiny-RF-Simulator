#include "rf_switch_3to1_engine.h"
#include "common.h"
#include <cstdio>

RFSwitch3to1Engine::RFSwitch3to1Engine(int id, NodeGraphEngine &graph)
    : RFSwitchEngineBase(id, graph, "SP3T Switch (3:1)", 3, 1) {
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
void RFSwitch3to1Engine::update(double dt) {
    (void)dt;
    const Spectrum *inputs[3] = {m_node.inputs.size() > 0 ? m_node.inputs[0] : nullptr,
                                 m_node.inputs.size() > 1 ? m_node.inputs[1] : nullptr,
                                 m_node.inputs.size() > 2 ? m_node.inputs[2] : nullptr};
    if (!m_input_invalidation.beginUpdate(inputs, m_dirty))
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
    const int param = selectedSparamIndex();
    const double ideal_gain = param < 0 ? dbToLinear(-m_insertion_loss_dB) : 0.0;
    const double isolation_gain = dbToLinear(-m_isolation_dB);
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
                auto &routed = out.tones.emplace_back(tone);
                if (port == m_active_throw)
                    transferSelectedTone(routed, param);
                else
                    routed.power_dBm -= m_isolation_dB;
            }
        }
    }
    applyNonlinearity(out, selected ? selected->tones.size() : 0);
    out.fs_Hz = selected ? selected->fs_Hz
                         : (inputs[0]   ? inputs[0]->fs_Hz
                            : inputs[1] ? inputs[1]->fs_Hz
                            : inputs[2] ? inputs[2]->fs_Hz
                                        : 0.0);
    transferSelectedPhase(selected, out, param);
    out.noise_W.assign(n, 0.0);
    out.noise_added_W.assign(n, 0.0);
    out.noise_total_W.resize(n);
    for (size_t bin = 0; bin < n; ++bin) {
        double propagated = 0.0;
        double sum_gain = 0.0;
        const double insertion_gain = selectedPowerGain(param, out.frequencies[bin], ideal_gain);
        for (int port = 0; port < 3; ++port) {
            const Spectrum *input = inputs[port];
            const double gain = port == m_active_throw ? insertion_gain : isolation_gain;
            if (input && bin < input->noise_total_W.size())
                propagated += gain * input->noise_total_W[bin];
            sum_gain += gain;
        }
        out.noise_W[bin] = propagated;
        out.noise_added_W[bin] = k * T * std::max(0.0, 1.0 - sum_gain);
        out.noise_total_W[bin] = out.noise_W[bin] + out.noise_added_W[bin];
    }
    out.bumpGeneration();
}
std::string RFSwitch3to1Engine::hoverSummary() const {
    char text[128];
    std::snprintf(text, sizeof(text), "SP3T 3:1: T%d active | IL %.2f dB | ISO %.1f dB",
                  m_active_throw + 1, m_insertion_loss_dB, m_isolation_dB);
    return text;
}
