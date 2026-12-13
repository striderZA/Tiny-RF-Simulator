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
        return "Combiner 4:1: REFUSED, " + m_refusal_reason;
    return "Combiner 4:1: 4→1, -6 dB";
}

std::shared_ptr<const FileBackedState> Combiner4Engine::captureFileBackedState() const {
    return captureSParamFile(m_sparam_data, m_sparam_mode);
}

void Combiner4Engine::restoreFileBackedState(const FileBackedState &state) {
    restoreSParamFile(state, m_sparam_data, m_sparam_mode);
    m_dirty = true;
}

nlohmann::json Combiner4Engine::serialize() const {
    return {{"manual_mode", m_manual_mode},
            {"sparam_mode", m_sparam_mode},
            {"sparam_filepath", m_sparam_filepath}};
}

void Combiner4Engine::deserialize(const nlohmann::json &j) {
    m_manual_mode = j.value("manual_mode", true);
    m_sparam_filepath = j.value("sparam_filepath", j.value("sparam_path", ""));
    if (!m_sparam_filepath.empty())
        m_sparam_data.load(m_sparam_filepath);
    m_sparam_mode = j.value("sparam_mode", false) && m_sparam_data.loaded() &&
                    m_sparam_data.numPorts() == NUM_PORTS;
    m_dirty = true;
}

void Combiner4Engine::update(double dt) {
    (void)dt;
    const Spectrum *inputs[4] = {m_node.inputs.size() > 0 ? m_node.inputs[0] : nullptr,
                                 m_node.inputs.size() > 1 ? m_node.inputs[1] : nullptr,
                                 m_node.inputs.size() > 2 ? m_node.inputs[2] : nullptr,
                                 m_node.inputs.size() > 3 ? m_node.inputs[3] : nullptr};

    bool changed = m_dirty;
    for (int i = 0; i < NUM_INPUTS; ++i)
        changed = changed || inputs[i] != m_cached_inputs[i] ||
                  (inputs[i] && inputs[i]->generation != m_cached_generations[i]);
    if (!changed)
        return;
    m_dirty = false;
    for (int i = 0; i < NUM_INPUTS; ++i) {
        m_cached_inputs[i] = inputs[i];
        m_cached_generations[i] = inputs[i] ? inputs[i]->generation : 0;
    }

    // S-parameter mode needs a loaded 5-port file; the output is port 4 and input i is port i.
    const bool sparam =
        m_sparam_mode && m_sparam_data.loaded() && m_sparam_data.numPorts() == NUM_PORTS;
    const int idx_out_row = (NUM_PORTS - 1) * NUM_PORTS;

    auto &out = m_node.outputs[0];

    // Grid and metadata come from the first connected input that carries content.
    const Spectrum *metadata = nullptr;
    for (const Spectrum *input : inputs)
        if (input && hasSpectrumContent(*input)) {
            metadata = input;
            break;
        }
    if (metadata && !metadata->frequencies.empty()) {
        out.frequencies = metadata->frequencies;
    } else {
        for (const Spectrum *input : inputs)
            if (input && !input->frequencies.empty()) {
                out.frequencies = input->frequencies;
                break;
            }
        if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);
    }
    const size_t N = out.frequencies.size();

    m_refusal_reason = combineRefusal(inputs);
    if (!m_refusal_reason.empty())
        LOG_WARN("Combiner 4:1: %s; output refused.", m_refusal_reason.c_str());
    if (N < 2) {
        out.tones.clear();
        out.noise_W.assign(N, 0.0);
        out.noise_added_W.assign(N, 0.0);
        out.noise_total_W.assign(N, 0.0);
        out.phase_deg.assign(N, 0.0);
        out.bumpGeneration();
        return;
    }
    if (!m_refusal_reason.empty()) {
        refuseCombine(out, N, metadata);
        return;
    }

    out.tones.clear();
    for (int i = 0; i < NUM_INPUTS; ++i) {
        if (!inputs[i])
            continue;
        for (const auto &t : inputs[i]->tones) {
            Spectrum::Tone t_out = t;
            if (sparam)
                m_sparam_data.applyToTone(t_out, idx_out_row + i);
            else
                t_out.power_dBm -= COMBINER_LOSS_DB;
            out.tones.push_back(t_out);
        }
    }
    out.is_complex_baseband = metadata && metadata->is_complex_baseband;

    // Noise: S-parameter mode takes each branch's power gain |S(out, in_i)|^2 per bin; manual
    // mode uses the 1/4 split. The shared passive rule adds the thermal term in both.
    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N);
    const double manual_gain = dbToLinear(-COMBINER_LOSS_DB);
    for (size_t bin = 0; bin < N; ++bin) {
        double gains[NUM_INPUTS];
        for (int i = 0; i < NUM_INPUTS; ++i)
            gains[i] =
                sparam ? std::norm(m_sparam_data.interpolate(out.frequencies[bin], idx_out_row + i))
                       : manual_gain;
        const BinNoise noise = combinerBinNoise(inputs, bin, gains);
        out.noise_W[bin] = noise.through_W;
        out.noise_added_W[bin] = noise.added_W;
        out.noise_total_W[bin] = noise.through_W + noise.added_W;
    }

    // The output's bin phase follows input 0's path, as in the 2-input combiner.
    if (sparam)
        m_sparam_data.applyToBinPhase(inputs[0], out, idx_out_row);
    else if (inputs[0] && !inputs[0]->phase_deg.empty())
        out.phase_deg = inputs[0]->phase_deg;
    else
        out.phase_deg.assign(N, 0.0);
    out.fs_Hz = metadata ? metadata->fs_Hz : 0.0;
    out.bumpGeneration();
}
