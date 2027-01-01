#include "antenna_engine.h"
#include "common.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <nlohmann/json.hpp>

namespace {
constexpr double kSpeedOfLight_m_per_s = 299792458.0;

} // namespace

AntennaEngine::AntennaEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Antenna", 1, 1) {
    updatePinLabels();
}

void AntennaEngine::updatePinLabels() {
    m_graph->setNodePinLabels(m_graph_node_id,
                              m_role == Role::Rx ? std::vector<std::string>{"EIRP source"}
                                                 : std::vector<std::string>{},
                              {std::string(m_role == Role::Rx ? kReceivedOutputPinLabel
                                                              : kOutputPinLabel)});
}

bool AntennaEngine::setRole(Role role) {
    if (role != Role::Tx && role != Role::Rx)
        return false;
    if (m_role == role)
        return true;
    m_role = role;
    updatePinLabels();
    m_dirty = true;
    return true;
}

bool AntennaEngine::setPathLossMode(PathLossMode mode) {
    if (mode != PathLossMode::None && mode != PathLossMode::ExplicitDb &&
        mode != PathLossMode::FreeSpace)
        return false;
    if (m_path_loss_mode != mode) {
        m_path_loss_mode = mode;
        m_dirty = true;
    }
    return true;
}

bool AntennaEngine::setPathLoss_dB(double loss_dB) {
    if (!std::isfinite(loss_dB) || loss_dB < 0.0)
        return false;
    if (m_path_loss_dB != loss_dB) {
        m_path_loss_dB = loss_dB;
        m_dirty = true;
    }
    return true;
}

bool AntennaEngine::setDistance_m(double distance_m) {
    if (!std::isfinite(distance_m) || distance_m <= 0.0)
        return false;
    if (m_distance_m != distance_m) {
        m_distance_m = distance_m;
        m_dirty = true;
    }
    return true;
}

double AntennaEngine::pathLoss_dB(double frequency_Hz) const {
    if (m_path_loss_mode == PathLossMode::None)
        return 0.0;
    if (m_path_loss_mode == PathLossMode::ExplicitDb)
        return m_path_loss_dB;
    if (!std::isfinite(frequency_Hz) || frequency_Hz <= 0.0 || !std::isfinite(m_distance_m) ||
        m_distance_m <= 0.0)
        return std::numeric_limits<double>::infinity();
    return 20.0 * (std::log10(4.0 * std::numbers::pi) + std::log10(m_distance_m) +
                   std::log10(frequency_Hz) - std::log10(kSpeedOfLight_m_per_s));
}

double AntennaEngine::transferGain_dB(double frequency_Hz) const {
    const double loss =
        m_role == Role::Rx ? pathLoss_dB(frequency_Hz) + m_polarization_mismatch_dB : 0.0;
    return effectiveGain_dB() - loss;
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

bool AntennaEngine::setPolarizationMismatch_dB(double loss_dB) {
    if (!std::isfinite(loss_dB) || loss_dB < 0.0)
        return false;
    if (m_polarization_mismatch_dB != loss_dB) {
        m_polarization_mismatch_dB = loss_dB;
        m_dirty = true;
    }
    return true;
}

bool AntennaEngine::setNoiseTemperatureK(double kelvin) {
    if (!std::isfinite(kelvin) || kelvin < 0.0)
        return false;
    if (m_noise_temperature_K != kelvin) {
        m_noise_temperature_K = kelvin;
        m_dirty = true;
    }
    return true;
}

double AntennaEngine::gOverT_dB_per_K() const {
    if (m_role != Role::Rx || !std::isfinite(m_noise_temperature_K) || m_noise_temperature_K <= 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    const double receive_gain_dB = effectiveGain_dB() - m_polarization_mismatch_dB;
    return receive_gain_dB - 10.0 * std::log10(m_noise_temperature_K);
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

double AntennaEngine::strongestToneFrequency_Hz() const {
    double strongest = std::numeric_limits<double>::quiet_NaN();
    double frequency_Hz = std::numeric_limits<double>::quiet_NaN();
    for (const auto *input : m_node.inputs) {
        if (!input)
            continue;
        for (const auto &tone : input->tones)
            if (!std::isnan(strongest) ? tone.power_dBm > strongest : std::isfinite(tone.power_dBm)) {
                strongest = tone.power_dBm;
                frequency_Hz = tone.freq_Hz;
            }
    }
    return frequency_Hz;
}

double AntennaEngine::outputTonePower_dBm(double frequency_Hz) const {
    double strongest = std::numeric_limits<double>::quiet_NaN();
    for (const auto &tone : m_node.outputs[0].tones)
        if (tone.freq_Hz == frequency_Hz && std::isfinite(tone.power_dBm) &&
            (!std::isfinite(strongest) || tone.power_dBm > strongest))
            strongest = tone.power_dBm;
    return strongest;
}

double AntennaEngine::eirp_dBm() const {
    if (m_role != Role::Tx)
        return std::numeric_limits<double>::quiet_NaN();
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
    if (m_role == Role::Rx) {
        std::snprintf(buf, sizeof(buf),
                      "Antenna RX: Effective gain %.2f dB | polarisation %s | Polarization "
                      "mismatch %.2f dB | Noise temperature %.1f K",
                      effectiveGain_dB(), m_polarization.c_str(), m_polarization_mismatch_dB,
                      m_noise_temperature_K);
        std::string summary = buf;
        const double g_over_t = gOverT_dB_per_K();
        if (std::isfinite(g_over_t)) {
            std::snprintf(buf, sizeof(buf), " | G/T %.2f dB/K", g_over_t);
            summary += buf;
        } else {
            summary += " | G/T --";
        }
        const double frequency_Hz = strongestToneFrequency_Hz();
        const double path_loss = pathLoss_dB(frequency_Hz);
        if (std::isfinite(frequency_Hz) && std::isfinite(path_loss)) {
            std::snprintf(buf, sizeof(buf), " | Path loss %.2f dB at %.6g Hz", path_loss,
                          frequency_Hz);
            summary += buf;
        } else {
            summary += " | Path loss: --";
        }
        const double p_in = portPower_dBm();
        if (std::isnan(p_in))
            return summary + " | EIRP input: -- | Received: --";
        const double received = outputTonePower_dBm(frequency_Hz);
        if (std::isfinite(received))
            std::snprintf(buf, sizeof(buf),
                          " | EIRP input %.2f dBm | Received at input peak %.2f dBm", p_in,
                          received);
        else
            std::snprintf(buf, sizeof(buf),
                          " | EIRP input %.2f dBm | Received at input peak: --", p_in);
        return summary + buf;
    }
    std::snprintf(buf, sizeof(buf), "Antenna TX: gain %d dB | polarisation %s",
                  static_cast<int>(std::round(effectiveGain_dB())), m_polarization.c_str());
    std::string summary = buf;
    const double p_in = portPower_dBm();
    if (std::isnan(p_in))
        return summary + " | P_in: -- | EIRP: -- | S_boresight: --";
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
    if (in_ptr && !in_ptr->frequencies.empty())
        out.frequencies = in_ptr->frequencies;
    else if (out.frequencies.size() < 2)
        buildDefaultFrequencyGrid(out.frequencies);
    const size_t N = out.frequencies.size();

    out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    out.out_of_band = in_ptr ? in_ptr->out_of_band : std::vector<bool>{};
    for (auto &tone : out.tones)
        tone.power_dBm += transferGain_dB(tone.freq_Hz);

    if (in_ptr && !in_ptr->phase_deg.empty())
        out.phase_deg = in_ptr->phase_deg;
    else
        out.phase_deg.assign(N, 0.0);

    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.resize(N);
    const bool adds_antenna_noise =
        m_role == Role::Rx && std::isfinite(m_noise_temperature_K) && m_noise_temperature_K > 0.0;
    for (size_t i = 0; i < N; ++i) {
        const double noise_in =
            in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0;
        const double transfer_dB = transferGain_dB(out.frequencies[i]);
        const double gain = dbToLinear(transfer_dB);
        out.noise_W[i] = gain * noise_in;
        // An unavailable free-space frequency bin stays silent; every available
        // RX bin carries the same k*T_ant density.
        if (adds_antenna_noise && std::isfinite(transfer_dB))
            out.noise_added_W[i] = k * m_noise_temperature_K;
        out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
    }
    out.bumpGeneration();
}

nlohmann::json AntennaEngine::serialize() const {
    return {{"gain_dBi", m_gain_dBi},
            {"feed_loss_dB", m_feed_loss_dB},
            {"polarization", m_polarization},
            {"polarization_mismatch_dB", m_polarization_mismatch_dB},
            {"noise_temperature_K", m_noise_temperature_K},
            {"reference_distance_m", m_reference_distance_m},
            {"role", static_cast<int>(m_role)},
            {"path_loss_mode", static_cast<int>(m_path_loss_mode)},
            {"path_loss_dB", m_path_loss_dB},
            {"distance_m", m_distance_m}};
}

void AntennaEngine::deserialize(const nlohmann::json &j) {
    m_gain_dBi = j.value("gain_dBi", 0.0);
    m_feed_loss_dB = j.value("feed_loss_dB", 0.0);
    m_polarization = j.value("polarization", std::string());
    m_polarization_mismatch_dB = 0.0;
    if (j.contains("polarization_mismatch_dB") && j["polarization_mismatch_dB"].is_number())
        setPolarizationMismatch_dB(j["polarization_mismatch_dB"].get<double>());
    m_noise_temperature_K = 0.0;
    if (j.contains("noise_temperature_K") && j["noise_temperature_K"].is_number())
        setNoiseTemperatureK(j["noise_temperature_K"].get<double>());
    m_reference_distance_m = j.value("reference_distance_m", kDefaultReferenceDistance_m);

    m_role = Role::Tx;
    if (j.contains("role")) {
        if (j["role"].is_string()) {
            if (j["role"].get<std::string>() == "RX")
                m_role = Role::Rx;
        } else {
            const int role = j.value("role", 0);
            if (role == static_cast<int>(Role::Rx))
                m_role = Role::Rx;
        }
    }
    m_path_loss_mode = PathLossMode::None;
    if (j.contains("path_loss_mode")) {
        if (j["path_loss_mode"].is_string()) {
            const std::string mode = j["path_loss_mode"].get<std::string>();
            m_path_loss_mode = mode == "Explicit dB loss" ? PathLossMode::ExplicitDb
                               : mode == "Free-space (distance)" ? PathLossMode::FreeSpace
                                                                  : PathLossMode::None;
        } else {
            const int mode = j.value("path_loss_mode", 0);
            m_path_loss_mode = mode == static_cast<int>(PathLossMode::ExplicitDb)
                                   ? PathLossMode::ExplicitDb
                               : mode == static_cast<int>(PathLossMode::FreeSpace)
                                   ? PathLossMode::FreeSpace
                                   : PathLossMode::None;
        }
    }
    m_path_loss_dB = 0.0;
    if (j.contains("path_loss_dB") && j["path_loss_dB"].is_number())
        setPathLoss_dB(j["path_loss_dB"].get<double>());
    m_distance_m = 1.0;
    if (j.contains("distance_m") && j["distance_m"].is_number())
        setDistance_m(j["distance_m"].get<double>());
    updatePinLabels();
    m_dirty = true;
}
