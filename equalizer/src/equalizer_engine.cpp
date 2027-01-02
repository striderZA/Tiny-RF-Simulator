#include "equalizer_engine.h"
#include "logging_core.h"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

EqualizerEngine::EqualizerEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Equalizer", 1, 1) {}

void EqualizerEngine::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_mode = m_sparam_data.load(path) && m_sparam_data.numPorts() >= 2;
    if (m_sparam_data.loaded())
        m_sparam_fwd_idx = 1 * m_sparam_data.numPorts() + 0;
    m_dirty = true;
}

void EqualizerEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];

    // --- S-parameter mode ---
    if (m_sparam_mode && m_sparam_data.loaded()) {
        if (!m_dirty && in_ptr == m_cached_sparam_input &&
            (!in_ptr || in_ptr->generation == m_cached_sparam_generation))
            return;
        m_dirty = false;
        m_cached_sparam_input = in_ptr;
        if (in_ptr)
            m_cached_sparam_generation = in_ptr->generation;

        auto &out = m_node.outputs[0];

        if (in_ptr && !in_ptr->frequencies.empty())
            out.frequencies = in_ptr->frequencies;
        else if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);

        const size_t N = out.frequencies.size();
        int idx = m_sparam_fwd_idx;

        out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
        out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
        for (auto &t : out.tones)
            m_sparam_data.applyToTone(t, idx);
        m_sparam_data.markOutOfBand(in_ptr, out);
        m_sparam_data.applyToBinPhase(in_ptr, out, idx);

        if (N < 2) {
            out.noise_W.assign(N, 0.0);
            out.noise_added_W.assign(N, 0.0);
            out.noise_total_W.assign(N, 0.0);
            out.bumpGeneration();
            return;
        }

        // Passive two-port: noise_total = |S21|^2 * noise_in + kT * max(0, 1 - |S21|^2).
        // Gain (|S21| > 1) adds no thermal term; clamping is the chosen rule for gain.
        const double k = 1.3806e-23;
        const double T = 290.0;
        out.noise_W.assign(N, 0.0);
        out.noise_added_W.assign(N, 0.0);
        out.noise_total_W.resize(N);
        for (size_t i = 0; i < N; ++i) {
            auto S = m_sparam_data.interpolate(out.frequencies[i], idx);
            double mag_sq = std::norm(S);
            double nin =
                (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
            out.noise_W[i] = mag_sq * nin;
            out.noise_added_W[i] = k * T * std::max(0.0, 1.0 - mag_sq);
            out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
        }
        out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
        out.bumpGeneration();
        return;
    }

    // --- Ideal mode ---
    if (!beginUpdate(in_ptr))
        return;

    auto &out = m_node.outputs[0];

    if (in_ptr && !in_ptr->frequencies.empty())
        out.frequencies = in_ptr->frequencies;
    else if (out.frequencies.size() < 2)
        buildDefaultFrequencyGrid(out.frequencies);

    const size_t N = out.frequencies.size();

    // Apply gain vs frequency profile. An equalizer attenuates relative to the
    // reference: the gain never exceeds m_ref_gain_dB, so a positive slope
    // flattens at the reference instead of climbing above it.
    out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.out_of_band = in_ptr ? in_ptr->out_of_band : std::vector<bool>{};
    for (auto &t : out.tones) {
        double f = std::max(std::abs(t.freq_Hz), 1.0);
        double ratio = std::max(f / m_ref_freq_Hz, 1e-30);
        double gain_db = m_ref_gain_dB + std::min(0.0, m_slope_dB_per_decade * std::log10(ratio));
        t.power_dBm += gain_db;
        // No phase rotation in ideal mode
    }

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

    // Passive two-port per bin, same rule as the S-parameter path:
    // noise_total = G * noise_in + kT * max(0, 1 - G). Gain (G > 1) adds no thermal term.
    const double k = 1.3806e-23;
    const double T = 290.0;
    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N);
    for (size_t i = 0; i < N; ++i) {
        double f = std::max(std::abs(out.frequencies[i]), 1.0);
        double ratio = std::max(f / m_ref_freq_Hz, 1e-30);
        double gain_db = m_ref_gain_dB + std::min(0.0, m_slope_dB_per_decade * std::log10(ratio));
        double gain_linear = dbToLinear(gain_db);
        double nin = (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
        out.noise_W[i] = gain_linear * nin;
        out.noise_added_W[i] = k * T * std::max(0.0, 1.0 - gain_linear);
        out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
    }
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    out.bumpGeneration();
}

std::string EqualizerEngine::hoverSummary() const {
    if (m_sparam_mode && m_sparam_data.loaded()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "S-Param Equalizer | %zu pts",
                      m_sparam_data.freqs().size());
        return buf;
    }
    char buf[96];
    std::snprintf(buf, sizeof(buf), "Equalizer | Ref: %.1f dB @ %.0f MHz | Slope: %.1f dB/dec",
                  m_ref_gain_dB, m_ref_freq_Hz / 1e6, m_slope_dB_per_decade);
    return buf;
}

std::shared_ptr<const FileBackedState> EqualizerEngine::captureFileBackedState() const {
    return captureSParamFile(m_sparam_data, m_sparam_mode);
}

void EqualizerEngine::restoreFileBackedState(const FileBackedState &state) {
    restoreSParamFile(state, m_sparam_data, m_sparam_mode);
    const int size = m_sparam_data.numPorts() * m_sparam_data.numPorts();
    m_sparam_fwd_idx = m_sparam_data.loaded() && (m_deserialized_sparam_fwd_idx < 0 ||
                                                  m_deserialized_sparam_fwd_idx >= size)
                           ? m_sparam_data.numPorts()
                           : m_deserialized_sparam_fwd_idx;
    m_dirty = true;
}

bool EqualizerEngine::restoreFileBackedStateJson(const nlohmann::json &json) {
    const auto state = sparamFileStateFromJson(json);
    if (!state)
        return false;
    restoreFileBackedState(*state);
    return true;
}

nlohmann::json EqualizerEngine::serialize() const {
    return {{"ref_gain_dB", m_ref_gain_dB},
            {"ref_freq_Hz", m_ref_freq_Hz},
            {"slope_dB_per_decade", m_slope_dB_per_decade},
            {"sparam_mode", m_sparam_mode},
            {"sparam_filepath", m_sparam_filepath},
            {"sparam_fwd_idx", m_sparam_fwd_idx}};
}

void EqualizerEngine::deserialize(const nlohmann::json &j) {
    m_ref_gain_dB = j.value("ref_gain_dB", 0.0);
    setRefFreq_Hz(j.value("ref_freq_Hz", 1e9));
    m_slope_dB_per_decade = j.value("slope_dB_per_decade", 0.0);
    m_sparam_filepath = j.value("sparam_filepath", j.value("sparam_path", ""));
    if (!m_sparam_filepath.empty())
        m_sparam_data.load(m_sparam_filepath);
    m_sparam_mode =
        j.value("sparam_mode", false) && m_sparam_data.loaded() && m_sparam_data.numPorts() >= 2;
    // An absent index selects S21 for a loaded file, as setSParamFilepath() does.
    const int default_fwd_idx = m_sparam_data.loaded() ? m_sparam_data.numPorts() : 0;
    m_sparam_fwd_idx = j.value("sparam_fwd_idx", default_fwd_idx);
    m_deserialized_sparam_fwd_idx = m_sparam_fwd_idx;
    // An index outside the loaded matrix would read as unity in SParameterData::interpolate,
    // so it falls back to the S21 default. Agent writes then see the adjustment and roll back.
    const int matrix_size = m_sparam_data.numPorts() * m_sparam_data.numPorts();
    if (m_sparam_data.loaded() && (m_sparam_fwd_idx < 0 || m_sparam_fwd_idx >= matrix_size)) {
        LOG_WARN("sparam_fwd_idx %d is outside the %d-port matrix; using S21 (index %d)",
                 m_sparam_fwd_idx, m_sparam_data.numPorts(), default_fwd_idx);
        m_sparam_fwd_idx = default_fwd_idx;
    }
    m_dirty = true;
}
