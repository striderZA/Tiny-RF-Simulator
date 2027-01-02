#include "combiner_engine.h"
#include "combiner_bin_noise.h"
#include "logging_core.h"
#include <cmath>
#include <nlohmann/json.hpp>
#include <utility>

namespace {

// Empty when the inputs may combine. An ADC (complex-baseband) output cannot
// combine with an RF output, and inputs on different grids are refused, not resampled.
std::string combineRefusal(const Spectrum *a, const Spectrum *b) {
    if (!a || !b)
        return {};
    if (a->is_complex_baseband != b->is_complex_baseband)
        return "ADC (complex-baseband) output cannot combine with RF output";
    if (a->frequencies != b->frequencies)
        return "inputs are on different frequency grids";
    return {};
}

// Output carries no tones and no noise. Grid and domain metadata follow the success path.
void refuseCombine(Spectrum &out, size_t N, const Spectrum *a, const Spectrum *b) {
    out.tones.clear();
    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.assign(N, 0.0);
    out.phase_deg.assign(N, 0.0);
    out.is_complex_baseband = (a && a->is_complex_baseband) || (b && b->is_complex_baseband);
    out.fs_Hz = a ? a->fs_Hz : (b ? b->fs_Hz : 0.0);
    out.bumpGeneration();
}

} // namespace

CombinerEngine::CombinerEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Combiner", 2, 1) {}

int CombinerEngine::inputPinId(int port) const {
    if (!m_graph || m_graph_node_id < 0 || port < 0 || port >= 2)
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

int CombinerEngine::outputPinId(int index) const {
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

void CombinerEngine::setManualMode(bool enabled) {
    m_manual_mode = enabled;
    m_dirty = true;
}

void CombinerEngine::setSParamMode(bool enabled) {
    // Allow enabling before a file is chosen so the inspector can reveal its
    // picker. A loaded file must be exactly 3-port; update() also enforces this.
    m_sparam_mode = enabled && (!m_sparam_data.loaded() || m_sparam_data.numPorts() == 3);
    m_dirty = true;
}

void CombinerEngine::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_mode = m_sparam_data.load(path) && m_sparam_data.numPorts() == 3;
    m_dirty = true;
}

std::string CombinerEngine::hoverSummary() const {
    if (!m_refusal_reason.empty())
        return "Combiner: REFUSED, " + m_refusal_reason;
    return "Combiner: 2→1, -3 dB";
}

std::shared_ptr<const FileBackedState> CombinerEngine::captureFileBackedState() const {
    return captureSParamFile(m_sparam_data, m_sparam_mode);
}

void CombinerEngine::restoreFileBackedState(const FileBackedState &state) {
    restoreSParamFile(state, m_sparam_data, m_sparam_mode);
    m_dirty = true;
}

bool CombinerEngine::restoreFileBackedStateJson(const nlohmann::json &json) {
    const auto state = sparamFileStateFromJson(json);
    if (!state)
        return false;
    restoreFileBackedState(*state);
    return true;
}

nlohmann::json CombinerEngine::serialize() const {
    return {{"manual_mode", m_manual_mode},
            {"sparam_mode", m_sparam_mode},
            {"sparam_filepath", m_sparam_filepath}};
}

void CombinerEngine::deserialize(const nlohmann::json &j) {
    m_manual_mode = j.value("manual_mode", true);
    m_sparam_filepath = j.value("sparam_filepath", j.value("sparam_path", ""));
    if (!m_sparam_filepath.empty())
        m_sparam_data.load(m_sparam_filepath);
    m_sparam_mode =
        j.value("sparam_mode", false) && m_sparam_data.loaded() && m_sparam_data.numPorts() == 3;
    m_dirty = true;
}

void CombinerEngine::update(double dt) {
    (void)dt;
    const Spectrum *in0 = m_node.inputs.size() > 0 ? m_node.inputs[0] : nullptr;
    const Spectrum *in1 = m_node.inputs.size() > 1 ? m_node.inputs[1] : nullptr;

    const Spectrum *inputs[2] = {in0, in1};
    if (!m_input_invalidation.beginUpdate(inputs, m_dirty))
        return;

    // The loaded 3-port's output row contains S31 (input 0) and S32 (input 1).
    const bool sparam = m_sparam_mode && m_sparam_data.loaded() && m_sparam_data.numPorts() == 3;
    constexpr int idx_out_row = 6;

    auto &out = m_node.outputs[0];

    if (in0 && !in0->frequencies.empty()) {
        out.frequencies = in0->frequencies;
    } else if (in1 && !in1->frequencies.empty()) {
        out.frequencies = in1->frequencies;
    } else if (out.frequencies.size() < 2) {
        buildDefaultFrequencyGrid(out.frequencies);
    }

    const size_t N = out.frequencies.size();

    m_refusal_reason = combineRefusal(in0, in1);
    if (!m_refusal_reason.empty())
        LOG_WARN("Combiner: %s; output refused.", m_refusal_reason.c_str());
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
        refuseCombine(out, N, in0, in1);
        return;
    }

    std::vector<Spectrum::Tone> combined_tones;
    for (int port = 0; port < 2; ++port) {
        if (!inputs[port])
            continue;
        for (auto tone : inputs[port]->tones) {
            if (sparam)
                m_sparam_data.applyToTone(tone, idx_out_row + port);
            else
                tone.power_dBm -= COMBINER_LOSS_DB;
            combined_tones.push_back(tone);
        }
    }
    out.tones = std::move(combined_tones);
    out.is_complex_baseband =
        (in0 && in0->is_complex_baseband) || (in1 && in1->is_complex_baseband);

    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N);
    const double manual_gain = std::pow(10.0, -COMBINER_LOSS_DB / 10.0);
    for (size_t bin = 0; bin < N; ++bin) {
        double gains[2];
        for (int port = 0; port < 2; ++port)
            gains[port] =
                sparam
                    ? std::norm(m_sparam_data.interpolate(out.frequencies[bin], idx_out_row + port))
                    : manual_gain;
        writeCombinerBinNoise(out, bin, inputs, gains);
    }

    // Bin phase follows input 0, not the grid or metadata reference.
    if (sparam)
        m_sparam_data.applyToBinPhase(in0, out, idx_out_row);
    else if (in0 && !in0->phase_deg.empty())
        out.phase_deg = in0->phase_deg;
    else
        out.phase_deg.assign(N, 0.0);
    out.fs_Hz = in0 ? in0->fs_Hz : (in1 ? in1->fs_Hz : 0.0);
    out.bumpGeneration();
}
