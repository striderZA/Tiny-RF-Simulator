#include "attenuator_engine.h"
#include "common.h"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

// The label is the graph node title; derived classes pass their own so the
// canvas resolves their NodeKind from the ComponentTypeRegistry prefix.
AttenuatorEngine::AttenuatorEngine(int id, NodeGraphEngine &graph, std::string_view label)
    : ComponentEngineBase(id, graph, label, 1, 1) {}

int AttenuatorEngine::outputPinId(int index) const {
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

void AttenuatorEngine::setAttenuation(double dB) {
    m_atten_dB = std::clamp(dB, 0.0, 200.0);
    m_dirty = true;
}

void AttenuatorEngine::setSParamMode(bool enabled) {
    m_sparam_mode = enabled && (!m_sparam_data.loaded() || m_sparam_data.numPorts() >= 2);
    m_dirty = true;
}

void AttenuatorEngine::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_mode = m_sparam_data.load(path) && m_sparam_data.numPorts() >= 2;
    m_dirty = true;
}

void AttenuatorEngine::update(double dt) {
    (void)dt;
    updateWithS21(m_sparam_mode && m_sparam_data.loaded() ? &m_sparam_data : nullptr);
}

void AttenuatorEngine::updateWithS21(const SParameterData *response) {
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];

    // --- S-parameter mode ---
    if (response) {
        if (!m_dirty && in_ptr == m_cached_input_ptr &&
            (!in_ptr || in_ptr->generation == m_cached_input_generation))
            return;
        m_dirty = false;
        m_cached_input_ptr = in_ptr;
        if (in_ptr)
            m_cached_input_generation = in_ptr->generation;

        auto &out = m_node.outputs[0];

        if (in_ptr && !in_ptr->frequencies.empty())
            out.frequencies = in_ptr->frequencies;
        else if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);

        const size_t N = out.frequencies.size();
        const int idx = response->numPorts(); // S21 index

        out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
        out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
        for (auto &t : out.tones)
            response->applyToTone(t, idx);
        response->markOutOfBand(in_ptr, out);
        response->applyToBinPhase(in_ptr, out, idx);

        if (N < 2) {
            out.noise_W.assign(N, 0.0);
            out.noise_added_W.assign(N, 0.0);
            out.noise_total_W.assign(N, 0.0);
            out.bumpGeneration();
            return;
        }

        // Passive noise model: noise_total = noise_in * |S21|^2 + k*T*(1 - |S21|^2)
        const double k = 1.3806e-23;
        const double T = 290.0;

        out.noise_W.assign(N, 0.0);
        out.noise_added_W.assign(N, 0.0);
        out.noise_total_W.resize(N);

        for (size_t i = 0; i < N; ++i) {
            const double mag_sq = std::norm(response->interpolate(out.frequencies[i], idx));
            double noise_in =
                (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);

            out.noise_W[i] = noise_in * mag_sq;
            out.noise_added_W[i] = k * T * (1.0 - mag_sq);
            out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
        }

        out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
        out.bumpGeneration();
        return;
    }

    // --- Manual mode ---
    if (!beginUpdate(in_ptr))
        return;

    auto &out = m_node.outputs[0];

    if (in_ptr && !in_ptr->frequencies.empty())
        out.frequencies = in_ptr->frequencies;
    else if (out.frequencies.size() < 2)
        buildDefaultFrequencyGrid(out.frequencies);

    const size_t N = out.frequencies.size();

    // Attenuate tones
    out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.out_of_band = in_ptr ? in_ptr->out_of_band : std::vector<bool>{};
    for (auto &t : out.tones) {
        t.power_dBm -= m_atten_dB;
        // Phase unchanged in manual mode
    }

    // Copy phase
    if (in_ptr && !in_ptr->phase_deg.empty())
        out.phase_deg = in_ptr->phase_deg;
    else
        out.phase_deg.assign(N, 0.0);

    if (N < 2) {
        out.noise_W.assign(N, 0.0);
        out.noise_added_W.assign(N, 0.0);
        out.noise_total_W.assign(N, 0.0);
        out.bumpGeneration();
        return;
    }

    // Passive noise model: noise_total = noise_in * G + k*T*(1 - G)
    const double k = 1.3806e-23;
    const double T = 290.0;
    const double G_linear = std::pow(10.0, -m_atten_dB / 10.0);

    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N);

    for (size_t i = 0; i < N; ++i) {
        double noise_in =
            (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);

        out.noise_W[i] = noise_in * G_linear;
        out.noise_added_W[i] = k * T * (1.0 - G_linear);
        out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
    }

    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    out.bumpGeneration();
}

std::shared_ptr<const FileBackedState> AttenuatorEngine::captureFileBackedState() const {
    return captureSParamFile(m_sparam_data, m_sparam_mode);
}

void AttenuatorEngine::restoreFileBackedState(const FileBackedState &state) {
    restoreSParamFile(state, m_sparam_data, m_sparam_mode);
    m_dirty = true;
}

bool AttenuatorEngine::restoreFileBackedStateJson(const nlohmann::json &json) {
    const auto state = sparamFileStateFromJson(json);
    if (!state)
        return false;
    restoreFileBackedState(*state);
    return true;
}

nlohmann::json AttenuatorEngine::serialize() const {
    return {{"atten_dB", m_atten_dB},
            {"sparam_mode", m_sparam_mode},
            {"sparam_filepath", m_sparam_filepath}};
}

void AttenuatorEngine::deserialize(const nlohmann::json &j) {
    m_atten_dB =
        j.contains("atten_dB") ? j["atten_dB"].get<double>() : j.value("attenuation_dB", 0.0);
    m_sparam_filepath = j.value("sparam_filepath", j.value("sparam_path", ""));
    if (!m_sparam_filepath.empty())
        m_sparam_data.load(m_sparam_filepath);
    m_sparam_mode =
        j.value("sparam_mode", false) && m_sparam_data.loaded() && m_sparam_data.numPorts() >= 2;
    m_dirty = true;
}

std::string AttenuatorEngine::hoverSummary() const {
    return "Attenuator: -" + std::to_string(static_cast<int>(m_atten_dB)) + " dB";
}
