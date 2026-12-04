#include "signal_generator_engine.h"
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>

SignalGeneratorEngine::SignalGeneratorEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Generator", 0, 1) {
    rebuildFrequencyGrid();
}

void SignalGeneratorEngine::rebuildFrequencyGrid() {
    const double start_Hz = MIN_FREQ;
    const double stop_Hz = MAX_FREQ;
    constexpr double fixed_step = 10e6;
    int n = static_cast<int>((stop_Hz - start_Hz) / fixed_step);
    if (n < 2)
        n = 2;

    m_node.outputs.resize(1);
    m_node.outputs[0].frequencies.resize(n);
    for (int i = 0; i < n; ++i) {
        m_node.outputs[0].frequencies[i] = start_Hz + i * fixed_step;
    }

    m_node.outputs[0].noise_W.assign(n, 0.0);
    m_node.outputs[0].noise_added_W.assign(n, 0.0);
    m_node.outputs[0].phase_deg.assign(n, 0.0);
    m_node.outputs[0].computeTotalNoise();
}

void SignalGeneratorEngine::update(double) {
    if (!m_dirty)
        return;
    m_dirty = false;

    auto &out = m_node.outputs[0];

    out.tones.clear();
    for (const auto &t : m_tones) {
        out.tones.push_back(t);
    }

    const size_t N = out.frequencies.size();
    if (N < 2) {
        out.noise_W.assign(N, 0.0);
        out.noise_added_W.assign(N, 0.0);
        out.noise_total_W.assign(N, 0.0);
        out.phase_deg.assign(N, 0.0);
        out.bumpGeneration();
        return;
    }

    // Source-vs-added noise contract: with no RF input nothing can pass
    // through, so noise_W stays zero and the k*T_source thermal floor this
    // source emits is accounted entirely as self-added noise (noise_added_W).
    // The numeric noise_total_W is unchanged (0 + k*T_source).
    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, k * m_noise_temperature_K);

    out.phase_deg.assign(N, 0.0);

    out.noise_total_W.assign(N, 0.0);
    for (size_t i = 0; i < N; ++i) {
        out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
    }

    out.fs_Hz = m_fs_Hz;
    out.is_complex_baseband = false;
    out.bumpGeneration();
}

nlohmann::json SignalGeneratorEngine::serialize() const {
    nlohmann::json tones = nlohmann::json::array();
    for (const auto &t : m_tones) {
        tones.push_back(
            {{"freq_Hz", t.freq_Hz}, {"power_dBm", t.power_dBm}, {"phase_deg", t.phase_deg}});
    }
    return {{"tones", tones}, {"fs_Hz", m_fs_Hz}, {"noise_temperature_K", m_noise_temperature_K}};
}

void SignalGeneratorEngine::deserialize(const nlohmann::json &j) {
    m_tones.clear();
    if (j.contains("tones") && j["tones"].is_array()) {
        for (const auto &tj : j["tones"]) {
            m_tones.push_back({tj.value("freq_Hz", 100e6), tj.value("power_dBm", -20.0),
                               tj.value("phase_deg", 0.0)});
        }
    }
    m_fs_Hz = j.value("fs_Hz", 0.0);
    const double noise_temperature = j.value("noise_temperature_K", T);
    m_noise_temperature_K = noise_temperature > 0.0 ? noise_temperature : 0.0;
    m_dirty = true;
}

double SignalGeneratorEngine::noiseEnrDb() const {
    if (!(m_noise_temperature_K > T))
        return -std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(m_noise_temperature_K / T - 1.0);
}

std::string SignalGeneratorEngine::hoverSummary() const {
    if (m_tones.empty())
        return "0 tones";
    std::string s = std::to_string(m_tones.size()) + " tones: ";
    for (size_t i = 0; i < m_tones.size() && i < 3; ++i) {
        if (i > 0)
            s += ", ";
        s += std::to_string(m_tones[i].freq_Hz / 1e6) + " MHz @ " +
             std::to_string(m_tones[i].power_dBm) + " dBm";
    }
    if (m_tones.size() > 3)
        s += ", ...";
    return s;
}
