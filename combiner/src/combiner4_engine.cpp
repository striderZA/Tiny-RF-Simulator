#include "combiner4_engine.h"
#include "common.h"
#include "logging_core.h"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace {

bool hasSpectrumContent(const Spectrum &spectrum) {
    return !spectrum.frequencies.empty() || !spectrum.tones.empty() || !spectrum.noise_W.empty() ||
           !spectrum.noise_added_W.empty() || !spectrum.noise_total_W.empty() ||
           !spectrum.phase_deg.empty();
}

// Empty when the connected inputs may combine. An ADC (complex-baseband) output cannot combine
// with an RF output, and inputs on different grids are refused, not resampled. Inputs without
// content are skipped, as in the SP4T 4:1 switch.
std::string combineRefusal(const Spectrum *const inputs[4]) {
    const Spectrum *reference = nullptr;
    for (int i = 0; i < 4; ++i) {
        const Spectrum *input = inputs[i];
        if (!input || !hasSpectrumContent(*input))
            continue;
        if (!reference) {
            reference = input;
            continue;
        }
        if (input->is_complex_baseband != reference->is_complex_baseband)
            return "ADC (complex-baseband) output cannot combine with RF output";
        if (input->frequencies != reference->frequencies)
            return "inputs are on different frequency grids";
    }
    return {};
}

// Output carries no tones and no noise. Grid and domain metadata follow the success path.
void refuseCombine(Spectrum &out, size_t N, const Spectrum *metadata) {
    out.tones.clear();
    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.assign(N, 0.0);
    out.phase_deg.assign(N, 0.0);
    out.is_complex_baseband = metadata && metadata->is_complex_baseband;
    out.fs_Hz = metadata ? metadata->fs_Hz : 0.0;
    out.bumpGeneration();
}

struct BinNoise {
    double through_W; // connected inputs' noise density, scaled by each branch's power gain
    double added_W;   // thermal term: absent-input termination plus the passive sum rule
};

// Passive combiner noise for one bin. A connected input passes gain*noise through. An absent
// input is a 290 K termination and adds gain*kT. The passive sum rule adds
// kT*max(0, 1 - sum of all gains). With one connected input of gain g this reduces to the
// attenuator's g*noise + kT(1-g).
BinNoise combinerBinNoise(const Spectrum *const inputs[4], size_t bin, const double gains[4]) {
    const double kT = k * T;
    BinNoise result{0.0, 0.0};
    double sum_gain = 0.0;
    for (int i = 0; i < 4; ++i) {
        sum_gain += gains[i];
        if (inputs[i]) {
            const auto &noise = inputs[i]->noise_total_W;
            result.through_W += bin < noise.size() ? gains[i] * noise[bin] : 0.0;
        } else {
            result.added_W += gains[i] * kT;
        }
    }
    result.added_W += kT * std::max(0.0, 1.0 - sum_gain);
    return result;
}

} // namespace

Combiner4Engine::Combiner4Engine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Combiner 4:1", NUM_INPUTS, 1) {}

int Combiner4Engine::inputPinId(int port) const {
    if (!m_graph || m_graph_node_id < 0 || port < 0 || port >= NUM_INPUTS)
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

int Combiner4Engine::outputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0 || index != 0)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (node.output_pin_ids.empty())
                return -1;
            return node.output_pin_ids[0];
        }
    }
    return -1;
}

void Combiner4Engine::setManualMode(bool enabled) {
    m_manual_mode = enabled;
    m_dirty = true;
}

void Combiner4Engine::setSParamMode(bool enabled) {
    // Allow enabling before a file is chosen so the inspector can reveal its picker. A loaded
    // file must be exactly 5-port; update() also enforces this.
    m_sparam_mode = enabled && (!m_sparam_data.loaded() || m_sparam_data.numPorts() == NUM_PORTS);
    m_dirty = true;
}

void Combiner4Engine::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_mode = m_sparam_data.load(path) && m_sparam_data.numPorts() == NUM_PORTS;
    m_dirty = true;
}

std::string Combiner4Engine::hoverSummary() const {
    if (!m_refusal_reason.empty())
