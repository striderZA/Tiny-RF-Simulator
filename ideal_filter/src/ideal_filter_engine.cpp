#include "ideal_filter_engine.h"
#include "logging_core.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <nlohmann/json.hpp>

IdealFilterEngine::IdealFilterEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "IdealFilter", 1, 1) {}

void IdealFilterEngine::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_mode = m_sparam_data.load(path) && m_sparam_data.numPorts() >= 2;
    if (m_sparam_data.loaded())
        m_sparam_fwd_idx = 1 * m_sparam_data.numPorts() + 0;
    m_dirty = true;
}

bool IdealFilterEngine::isInPassband(double freq_Hz) const {
    const double freq = std::abs(freq_Hz);
    switch (m_type) {
    case FilterType::LPF:
        return freq <= m_fc_low_Hz;
    case FilterType::HPF:
        return freq > m_fc_low_Hz;
    case FilterType::BPF:
        return freq >= m_fc_low_Hz && freq <= m_fc_high_Hz;
    case FilterType::BSF:
        return freq < m_fc_low_Hz || freq > m_fc_high_Hz;
    }
    return true;
}

void IdealFilterEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!m_dirty && in_ptr == m_cached_input_ptr &&
        (!in_ptr || in_ptr->generation == m_cached_input_generation))
        return;

    // --- S-parameter mode ---
    if (m_sparam_mode && m_sparam_data.loaded()) {
        if (!m_dirty && in_ptr == m_cached_sparam_input &&
            (!in_ptr || in_ptr->generation == m_cached_sparam_generation))
            return;
        m_dirty = false;
        m_cached_sparam_input = in_ptr;
        m_cached_input_ptr = in_ptr;
        if (in_ptr) {
            m_cached_sparam_generation = in_ptr->generation;
            m_cached_input_generation = in_ptr->generation;
        }

        auto &out = m_node.outputs[0];

        if (in_ptr && !in_ptr->frequencies.empty())
            out.frequencies = in_ptr->frequencies;
        else if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);

        const size_t N = out.frequencies.size();
        int idx = m_sparam_fwd_idx;

        // Apply S21 to tones
        out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
        out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
        for (auto &t : out.tones)
            m_sparam_data.applyToTone(t, idx);
        m_sparam_data.markOutOfBand(in_ptr, out);

        // Phase follows the same coefficient as the tones.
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

    m_dirty = false;
    m_cached_input_ptr = in_ptr;
    if (in_ptr)
        m_cached_input_generation = in_ptr->generation;

    auto &out = m_node.outputs[0];

    if (in_ptr && !in_ptr->frequencies.empty()) {
        out.frequencies = in_ptr->frequencies;
    } else if (out.frequencies.size() < 2) {
        buildDefaultFrequencyGrid(out.frequencies);
    }

    const size_t N = out.frequencies.size();

    out.tones.clear();
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.out_of_band = in_ptr ? in_ptr->out_of_band : std::vector<bool>{};
    if (in_ptr) {
        for (const auto &t : in_ptr->tones) {
            if (isInPassband(t.freq_Hz))
                out.tones.push_back(t);
        }
    }

    if (in_ptr && !in_ptr->phase_deg.empty()) {
        out.phase_deg = in_ptr->phase_deg;
    } else {
        out.phase_deg.assign(N, 0.0);
    }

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
    out.noise_total_W.assign(N, 0.0);
    for (size_t i = 0; i < N; ++i) {
        if (isInPassband(out.frequencies[i])) {
            // Propagate the input's TOTAL noise (input noise + upstream added
            // noise), exactly as the amplifier/attenuator engines do. Copying
            // only in_ptr->noise_W silently drops upstream added noise: for a
            // 0 dB ideal filter the in-band noise_total must equal the input's
            // noise_total, otherwise the noise floor drops discontinuously
            // across the filter when an amplifier sits upstream.
            double nin =
                (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
            out.noise_W[i] = nin;
            out.noise_total_W[i] = nin;
        }
    }

    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    out.bumpGeneration();
}

std::shared_ptr<const FileBackedState> IdealFilterEngine::captureFileBackedState() const {
    return captureSParamFile(m_sparam_data, m_sparam_mode);
}

void IdealFilterEngine::restoreFileBackedState(const FileBackedState &state) {
    restoreSParamFile(state, m_sparam_data, m_sparam_mode);
    const int size = m_sparam_data.numPorts() * m_sparam_data.numPorts();
    m_sparam_fwd_idx = m_sparam_data.loaded() && (m_deserialized_sparam_fwd_idx < 0 ||
                                                  m_deserialized_sparam_fwd_idx >= size)
                           ? m_sparam_data.numPorts()
                           : m_deserialized_sparam_fwd_idx;
    m_dirty = true;
}

bool IdealFilterEngine::restoreFileBackedStateJson(const nlohmann::json &json) {
    const auto state = sparamFileStateFromJson(json);
    if (!state)
        return false;
    restoreFileBackedState(*state);
    return true;
}

nlohmann::json IdealFilterEngine::serialize() const {
    return {{"filter_type", static_cast<int>(m_type)},
            {"fc_low_Hz", m_fc_low_Hz},
            {"fc_high_Hz", m_fc_high_Hz},
            {"sparam_mode", m_sparam_mode},
            {"sparam_filepath", m_sparam_filepath},
            {"sparam_fwd_idx", m_sparam_fwd_idx}};
}

void IdealFilterEngine::deserialize(const nlohmann::json &j) {
    // Parse into locals and validate before any member changes, so a rejected band
    // leaves the engine exactly as it was.
    FilterType type = m_type;
    if (j.contains("filter_type")) {
        if (j["filter_type"].is_string()) {
            const std::string ft = j["filter_type"].get<std::string>();
            if (ft == "LPF")
                type = FilterType::LPF;
            else if (ft == "HPF")
                type = FilterType::HPF;
            else if (ft == "BPF")
                type = FilterType::BPF;
            else if (ft == "BSF")
                type = FilterType::BSF;
        } else {
            int ft = j.value("filter_type", 0);
            if (ft < 0)
                ft = 0;
            if (ft > 3)
                ft = 3;
            type = static_cast<FilterType>(ft);
        }
    }
    // Preserve the old registry factory's conditional cutoff semantics:
    // both present -> both cutoffs; only fc_low -> fc_low mirrored to high;
    // neither -> keep current cutoffs.
    double low = m_fc_low_Hz;
    double high = m_fc_high_Hz;
    if (j.contains("fc_low_Hz") && j.contains("fc_high_Hz")) {
        low = j["fc_low_Hz"].get<double>();
        high = j["fc_high_Hz"].get<double>();
    } else if (j.contains("fc_low_Hz")) {
        low = high = j["fc_low_Hz"].get<double>();
    }
    if (!isValidCutoffPair(type, low, high))
        throw std::invalid_argument(kInvertedBandError);
    m_type = type;
    m_fc_low_Hz = low;
    m_fc_high_Hz = high;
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

std::string IdealFilterEngine::hoverSummary() const {
    if (m_sparam_mode && m_sparam_data.loaded()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "S-Param Filter | %zu pts", m_sparam_data.freqs().size());
        return buf;
    }

    const char *type_names[] = {"LPF", "HPF", "BPF", "BSF"};
    const char *tn = type_names[static_cast<int>(m_type)];
    char buf[128];
    if (m_type == FilterType::BPF || m_type == FilterType::BSF) {
        std::snprintf(buf, sizeof(buf), "Ideal %s | %.1f-%.1f MHz", tn, m_fc_low_Hz / 1e6,
                      m_fc_high_Hz / 1e6);
    } else {
        std::snprintf(buf, sizeof(buf), "Ideal %s | fc=%.1f MHz", tn, m_fc_low_Hz / 1e6);
    }
    return buf;
}
