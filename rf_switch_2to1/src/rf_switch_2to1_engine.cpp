#include "rf_switch_2to1_engine.h"
#include "common.h"
#include <cstdio>

RFSwitch2to1Engine::RFSwitch2to1Engine(int id, NodeGraphEngine &graph)
    : RFSwitchEngineBase(id, graph, "SPDT Switch (2:1)", 2, 1) {
    if (m_graph)
        m_graph->setNodePinLabels(m_graph_node_id, {"T1", "T2"}, {"COM"});
}

int RFSwitch2to1Engine::inputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (index < 0 || static_cast<size_t>(index) >= node.input_pin_ids.size())
                return -1;
            return node.input_pin_ids[index];
        }
    }
    return -1;
}

int RFSwitch2to1Engine::outputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0)
        return -1;
    if (index != 0)
        return -1;
    return m_graph->outputPinId(m_graph_node_id);
}

void RFSwitch2to1Engine::update(double dt) {
    (void)dt;
    const Spectrum *in0 = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    const Spectrum *in1 = m_node.inputs.size() < 2 ? nullptr : m_node.inputs[1];
    const Spectrum *inputs[2] = {in0, in1};
    if (!m_input_invalidation.beginUpdate(inputs, m_dirty))
        return;

    const Spectrum *in_sel = (m_active_throw == 0) ? in0 : in1;
    const Spectrum *in_unsel = (m_active_throw == 0) ? in1 : in0;

    auto &out = m_node.outputs[0];

    if (in_sel && !in_sel->frequencies.empty())
        out.frequencies = in_sel->frequencies;
    else if (in_unsel && !in_unsel->frequencies.empty())
        out.frequencies = in_unsel->frequencies;
    else if (out.frequencies.size() < 2)
        buildDefaultFrequencyGrid(out.frequencies);

    const size_t N = out.frequencies.size();
    const int param = selectedSparamIndex();
    const double ideal_gain = param < 0 ? dbToLinear(-m_insertion_loss_dB) : 0.0;
    const double G_ISO = dbToLinear(-m_isolation_dB);

    // Superpose the two throw paths: the selected throw at insertion loss
    // first, then the unselected throw's leakage at the isolation floor
    // (the Combiner manual-mode convention: per-tone power adjustment, tones
    // concatenated rather than vector-summed).
    out.tones.clear();
    if (in_sel) {
        for (const auto &tone : in_sel->tones)
            transferSelectedTone(out.tones.emplace_back(tone), param);
    }
    const size_t selected_count = out.tones.size();
    if (in_unsel) {
        for (const auto &tone : in_unsel->tones)
            out.tones.emplace_back(tone).power_dBm -= m_isolation_dB;
    }
    applyNonlinearity(out, selected_count);

    out.is_complex_baseband =
        (in_sel && in_sel->is_complex_baseband) || (in_unsel && in_unsel->is_complex_baseband);
    out.fs_Hz = in_sel ? in_sel->fs_Hz : (in_unsel ? in_unsel->fs_Hz : 0.0);

    // The selected path is the signal path, so its phase is the output's.
    transferSelectedPhase(in_sel, out, param);

    if (N < 2) {
        out.noise_W.assign(N, 0.0);
        out.noise_added_W.assign(N, 0.0);
        out.noise_total_W.assign(N, 0.0);
        out.phase_deg.assign(N, 0.0);
        out.bumpGeneration();
        return;
    }

    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N);
    for (size_t i = 0; i < N; ++i) {
        const double G_IL = selectedPowerGain(param, out.frequencies[i], ideal_gain);
        const double n_sel =
            (in_sel && i < in_sel->noise_total_W.size() ? in_sel->noise_total_W[i] : 0.0);
        const double n_unsel =
            (in_unsel && i < in_unsel->noise_total_W.size() ? in_unsel->noise_total_W[i] : 0.0);
        out.noise_W[i] = G_IL * n_sel + G_ISO * n_unsel;
        out.noise_added_W[i] = k * T * std::max(0.0, 1.0 - G_IL - G_ISO);
        out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
    }

    out.bumpGeneration();
}

std::string RFSwitch2to1Engine::hoverSummary() const {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "SPDT 2:1: %s active | IL %.2f dB | ISO %.1f dB",
                  m_active_throw == 0 ? "T1" : "T2", m_insertion_loss_dB, m_isolation_dB);
    return buf;
}
