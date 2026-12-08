#include "antenna_engine.h"
#include "common.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <nlohmann/json.hpp>

AntennaEngine::AntennaEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Antenna", 1, 1) {
    // The output Spectrum's tone powers are EIRPs (isotropic-equivalent), not conducted
    // watts — the pin says so wherever it is drawn (node canvas, agent read, export).
    m_graph->setNodePinLabels(m_graph_node_id, {}, {std::string(kOutputPinLabel)});
}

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

void AntennaEngine::setReferenceDistance_m(double r_m) {
    if (r_m == m_reference_distance_m)
        return;
    m_reference_distance_m = r_m;
    m_dirty = true;
}

double AntennaEngine::strongestTonePower_dBm() const {
    double strongest = std::numeric_limits<double>::quiet_NaN();
    for (const auto *input : m_node.inputs) {
        if (!input)
            continue;
        for (const auto &t : input->tones)
            if (!std::isnan(strongest) ? t.power_dBm > strongest : std::isfinite(t.power_dBm))
                strongest = t.power_dBm;
    }
    return strongest;
}

double AntennaEngine::portPower_dBm() const { return strongestTonePower_dBm(); }

double AntennaEngine::eirp_dBm() const {
    const double p_in = portPower_dBm();
    return std::isnan(p_in) ? p_in : p_in + effectiveGain_dB();
}

double AntennaEngine::boresightDensityAtReference() const {
    const double eirp = eirp_dBm();
    if (std::isnan(eirp) || !(m_reference_distance_m > 0.0) || !std::isfinite(m_reference_distance_m))
        return std::numeric_limits<double>::quiet_NaN();
    const double eirp_W = dbToLinear(eirp) * 1e-3;
    const double r = m_reference_distance_m;
    return eirp_W / (4.0 * std::numbers::pi * r * r);
}

std::string AntennaEngine::hoverSummary() const {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "Antenna: gain %d dB | polarisation %s",
                  static_cast<int>(std::round(effectiveGain_dB())), m_polarization.c_str());
    std::string summary = buf;
    const double p_in = portPower_dBm();
    if (std::isnan(p_in)) {
        // No input tone yet: the radiated quantities are unavailable (the documented
        // hover contract reads "--"), but the summary still names the fallback field.
        return summary + " | S_boresight: --";
    }
    // Readout-only radiated quantities (TRS-71 §3): density lives here, never in
    // Spectrum bins. EIRP in dBm; the density in W/m² and dBW/m² at the reference
    // distance R.
    std::snprintf(buf, sizeof(buf), " | P_in %.2f dBm | EIRP %.2f dBm", p_in, eirp_dBm());
    summary += buf;
    const double s_wm2 = boresightDensityAtReference();
    if (std::isfinite(s_wm2)) {
        std::snprintf(buf, sizeof(buf), " | S_boresight(%.4g m) %.3g W/m2 (%.2f dBW/m2)",
                      m_reference_distance_m, s_wm2, 10.0 * std::log10(s_wm2));
        summary += buf;
    } else {
        summary += " | S_boresight: --";
    }
    return summary;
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
            {"polarization", m_polarization},
            {"reference_distance_m", m_reference_distance_m}};
}

void AntennaEngine::deserialize(const nlohmann::json &j) {
    m_gain_dBi = j.value("gain_dBi", 0.0);
    m_feed_loss_dB = j.value("feed_loss_dB", 0.0);
    m_polarization = j.value("polarization", std::string());
    // A project saved before the field existed keeps the display default.
    m_reference_distance_m =
        j.value("reference_distance_m", kDefaultReferenceDistance_m);
    m_dirty = true;
}
