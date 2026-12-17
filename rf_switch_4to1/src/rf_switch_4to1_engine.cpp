#include "rf_switch_4to1_engine.h"
#include "common.h"
#include "logging_core.h"
#include <cstdio>

namespace {

bool hasSpectrumContent(const Spectrum &spectrum) {
    return !spectrum.frequencies.empty() || !spectrum.tones.empty() ||
           !spectrum.out_of_band.empty() || !spectrum.noise_W.empty() ||
           !spectrum.noise_added_W.empty() || !spectrum.noise_total_W.empty() ||
           !spectrum.phase_deg.empty();
}

} // namespace

RFSwitch4to1Engine::RFSwitch4to1Engine(int id, NodeGraphEngine &graph)
    : RFSwitchEngineBase(id, graph, "SP4T Switch (4:1)", 4, 1) {
    if (m_graph)
        m_graph->setNodePinLabels(m_graph_node_id, {"T1", "T2", "T3", "T4"}, {"COM"});
}
int RFSwitch4to1Engine::inputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0 || index < 0 || index >= 4)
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
int RFSwitch4to1Engine::outputPinId(int index) const {
    return !m_graph || m_graph_node_id < 0 || index != 0 ? -1
                                                         : m_graph->outputPinId(m_graph_node_id);
}
void RFSwitch4to1Engine::update(double dt) {
    (void)dt;
    const Spectrum *inputs[4] = {m_node.inputs.size() > 0 ? m_node.inputs[0] : nullptr,
                                 m_node.inputs.size() > 1 ? m_node.inputs[1] : nullptr,
                                 m_node.inputs.size() > 2 ? m_node.inputs[2] : nullptr,
                                 m_node.inputs.size() > 3 ? m_node.inputs[3] : nullptr};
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
    const double isolation_gain = dbToLinear(-m_isolation_dB);
    const int param = selectedSparamIndex();
    const double ideal_gain = param < 0 ? dbToLinear(-m_insertion_loss_dB) : 0.0;
    const Spectrum *reference_input = nullptr;
    const char *refusal = nullptr;
    for (const Spectrum *input : inputs) {
        if (!input || !hasSpectrumContent(*input))
            continue;
        if (!reference_input) {
            reference_input = input;
            continue;
        }
        if (input->frequencies != reference_input->frequencies) {
            refusal = "inputs are on different frequency grids";
            break;
        }
        if (input->is_complex_baseband != reference_input->is_complex_baseband) {
            refusal = "complex-baseband and RF inputs cannot be combined";
            break;
        }
    }
    const Spectrum *metadata_input =
        selected && hasSpectrumContent(*selected) ? selected : reference_input;
    out.is_complex_baseband = metadata_input && metadata_input->is_complex_baseband;
    out.fs_Hz = metadata_input ? metadata_input->fs_Hz : 0.0;
    out.tones.clear();
    if (refusal) {
        LOG_WARN("SP4T 4:1: %s; output refused.", refusal);
        out.out_of_band.clear();
        out.phase_deg.assign(n, 0.0);
        out.noise_W.assign(n, 0.0);
        out.noise_added_W.assign(n, 0.0);
        out.noise_total_W.assign(n, 0.0);
        out.bumpGeneration();
        return;
    }
    // The Network Analyzer resolves coincident tones by first index; selected tones must win.
    for (int pass = 0; pass < 2; ++pass) {
        for (int port = 0; port < 4; ++port) {
            if ((port == m_active_throw) != (pass == 0))
                continue;
            const Spectrum *input = inputs[port];
            if (!input || !hasSpectrumContent(*input))
                continue;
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
    transferSelectedPhase(metadata_input, out, metadata_input == selected ? param : -1);
    out.noise_W.assign(n, 0.0);
    out.noise_added_W.assign(n, 0.0);
    out.noise_total_W.resize(n);
    for (size_t bin = 0; bin < n; ++bin) {
        double propagated = 0.0;
        double sum_gain = 0.0;
        const double insertion_gain = selectedPowerGain(param, out.frequencies[bin], ideal_gain);
        for (int port = 0; port < 4; ++port) {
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
std::string RFSwitch4to1Engine::hoverSummary() const {
    char text[128];
    std::snprintf(text, sizeof(text), "SP4T 4:1: T%d active | IL %.2f dB | ISO %.1f dB",
                  m_active_throw + 1, m_insertion_loss_dB, m_isolation_dB);
    return text;
}
