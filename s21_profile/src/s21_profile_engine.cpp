#include "s21_profile_engine.h"
#include "common.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>

S21ProfileEngine::S21ProfileEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "S21 Profile", 1, 1) {}

void S21ProfileEngine::setPoints(const std::vector<double> &freqs_Hz,
                                 const std::vector<double> &gains_dB) {
    if (freqs_Hz.size() != gains_dB.size() || freqs_Hz.size() > kMaxPoints)
        return;
    for (size_t i = 0; i < freqs_Hz.size(); ++i) {
        if (!std::isfinite(freqs_Hz[i]) || !std::isfinite(gains_dB[i]))
            return;
    }

    std::vector<size_t> order(freqs_Hz.size());
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(),
                     [&](size_t a, size_t b) { return freqs_Hz[a] < freqs_Hz[b]; });

    std::vector<double> sorted_f, sorted_g;
    sorted_f.reserve(order.size());
    sorted_g.reserve(order.size());
    for (size_t idx : order) {
        // A duplicate frequency keeps the last gain written for it: drop the
        // earlier copy. The sort is stable, so the last input order wins.
        if (!sorted_f.empty() && sorted_f.back() == freqs_Hz[idx]) {
            sorted_g.back() = gains_dB[idx];
            continue;
        }
        sorted_f.push_back(freqs_Hz[idx]);
        sorted_g.push_back(gains_dB[idx]);
    }

    m_freqs = std::move(sorted_f);
    m_gains_dB = std::move(sorted_g);
    m_sparam_data = SParameterData{};
    if (!m_freqs.empty()) {
        std::vector<double> linear(m_gains_dB.size());
        for (size_t i = 0; i < m_gains_dB.size(); ++i)
            // dB magnitudes are wave ratios: 20·log10, not the power-ratio
            // 10·log10. Same rule TouchstoneParser applies to DB-format data.
            linear[i] = std::pow(10.0, m_gains_dB[i] / 20.0);
        m_sparam_data.installGainProfile(m_freqs, linear);
    }
    m_dirty = true;
}

void S21ProfileEngine::setNF_dB(double nf_dB) {
    if (!std::isfinite(nf_dB))
        return;
    const double clamped = std::clamp(nf_dB, 0.0, 30.0);
    if (clamped != m_nf_dB) {
        m_nf_dB = clamped;
        m_dirty = true;
    }
}

double S21ProfileEngine::gainAt_Hz(double freq_Hz) const {
    if (!m_sparam_data.loaded())
        return 0.0;
    const auto s = m_sparam_data.interpolate(freq_Hz, 2);
    return 20.0 * std::log10(std::max(std::abs(s), std::numeric_limits<double>::min()));
}

std::string S21ProfileEngine::hoverSummary() const {
    if (!m_sparam_data.loaded())
        return "S21 profile: pass-through (no table)";
    return "S21 profile: " + std::to_string(m_freqs.size()) + " pts, " +
           std::to_string(m_freqs.front() / 1e9) + "-" + std::to_string(m_freqs.back() / 1e9) +
           " GHz";
}

nlohmann::json S21ProfileEngine::serialize() const {
    nlohmann::json points = nlohmann::json::array();
    for (size_t i = 0; i < m_freqs.size(); ++i)
        points.push_back({{"freq_Hz", m_freqs[i]}, {"gain_dB", m_gains_dB[i]}});
    return {{"points", points}, {"nf_dB", m_nf_dB}};
}

void S21ProfileEngine::deserialize(const nlohmann::json &j) {
    std::vector<double> f, g;
    if (j.contains("points") && j["points"].is_array()) {
        for (const auto &p : j["points"]) {
            if (!p.is_object() || !p.contains("freq_Hz") || !p.contains("gain_dB"))
                continue;
            const double freq = p.value("freq_Hz", 0.0);
            const double gain = p.value("gain_dB", 0.0);
            if (std::isfinite(freq) && std::isfinite(gain)) {
                f.push_back(freq);
                g.push_back(gain);
            }
        }
    }
    setPoints(f, g);
    setNF_dB(j.value("nf_dB", 0.0));
}

void S21ProfileEngine::applyToOutput(const Spectrum *in_ptr, Spectrum &out) {
    if (in_ptr && !in_ptr->frequencies.empty())
        out.frequencies = in_ptr->frequencies;
    else if (out.frequencies.size() < 2)
        buildDefaultFrequencyGrid(out.frequencies);

    const size_t N = out.frequencies.size();

    out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    if (m_sparam_data.loaded()) {
        for (auto &t : out.tones)
            m_sparam_data.applyToTone(t, 2);
        m_sparam_data.markOutOfBand(in_ptr, out);
        m_sparam_data.applyToBinPhase(in_ptr, out, 2);
    } else {
        // Pure pass-through: no gain, no phase, input marks carried through
        // (the ideal-mode precedent: upstream facts are not dropped).
        out.out_of_band = in_ptr ? in_ptr->out_of_band : std::vector<bool>{};
        out.phase_deg = (in_ptr && !in_ptr->phase_deg.empty()) ? in_ptr->phase_deg
                                                               : std::vector<double>(N, 0.0);
    }


    // A configured NF sets the stage's equivalent added-noise factor while
    // passive loss remains its physical minimum. For power gain G and noise
    // factor F, added noise is kT * max(1-G, G*(F-1), 0).
    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N);
    const double noise_factor = std::pow(10.0, m_nf_dB / 10.0);
    for (size_t i = 0; i < N; ++i) {
        const double gain =
            m_sparam_data.loaded()
                ? std::norm(m_sparam_data.interpolate(out.frequencies[i], 2))
                : 1.0;
        const double nin =
            (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
        out.noise_W[i] = gain * nin;
        const double added_noise_factor =
            std::max(0.0, std::max(1.0 - gain, gain * (noise_factor - 1.0)));
        out.noise_added_W[i] = k * T * added_noise_factor;
        out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
    }
    out.bumpGeneration();
}

void S21ProfileEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!beginUpdate(in_ptr))
        return;
    applyToOutput(in_ptr, m_node.outputs[0]);
}
