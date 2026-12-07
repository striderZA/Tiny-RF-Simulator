#include "antenna_engine.h"
#include "common.h"
#include <cmath>
#include <nlohmann/json.hpp>

AntennaEngine::AntennaEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Antenna", 1, 1) {}

void AntennaEngine::setGain_dBi(double gain_dBi) {
    m_gain_dBi = gain_dBi;
    m_dirty = true;
}

void AntennaEngine::setFeedLoss_dB(double loss_dB) {
    m_feed_loss_dB = loss_dB;
    m_dirty = true;
}

void AntennaEngine::setPolarization(const std::string &polarization) {
    m_polarization = polarization;
    m_dirty = true;
}

std::string AntennaEngine::hoverSummary() const {
    return "Antenna: gain " + std::to_string(static_cast<int>(std::round(effectiveGain_dB()))) +
           " dB | polarisation " + m_polarization;
}

void AntennaEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!beginUpdate(in_ptr))
        return;

    auto &out = m_node.outputs[0];
    const double gain_linear = dbToLinear(effectiveGain_dB());

    if (in_ptr && !in_ptr->frequencies.empty()) {
        out.frequencies = in_ptr->frequencies;
    } else if (out.frequencies.size() < 2) {
        buildDefaultFrequencyGrid(out.frequencies);
    }
    const size_t N = out.frequencies.size();

    out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    // The attenuator precedent: a pass-through stage carries its input's
    // out-of-band marks through (they are upstream facts).
    out.out_of_band = in_ptr ? in_ptr->out_of_band : std::vector<bool>{};
    for (auto &t : out.tones)
        t.power_dBm += effectiveGain_dB();

    if (in_ptr && !in_ptr->phase_deg.empty())
        out.phase_deg = in_ptr->phase_deg;
    else
        out.phase_deg.assign(N, 0.0);

    // Pure gain: input noise scaled, nothing added by the antenna itself.
    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N);
    for (size_t i = 0; i < N; ++i) {
        const double noise_in =
            (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
        out.noise_W[i] = gain_linear * noise_in;
        out.noise_total_W[i] = out.noise_W[i];
    }

    out.bumpGeneration();
}

nlohmann::json AntennaEngine::serialize() const {
    return {{"gain_dBi", m_gain_dBi},
            {"feed_loss_dB", m_feed_loss_dB},
            {"polarization", m_polarization}};
}

void AntennaEngine::deserialize(const nlohmann::json &j) {
    m_gain_dBi = j.value("gain_dBi", 0.0);
    m_feed_loss_dB = j.value("feed_loss_dB", 0.0);
    m_polarization = j.value("polarization", std::string());
    m_dirty = true;
}
