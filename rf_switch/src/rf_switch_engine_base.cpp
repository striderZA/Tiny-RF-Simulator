#include "rf_switch_engine_base.h"
#include "common.h"
#include "logging_core.h"
#include "s_parameter_file_state.h"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <span>

int RFSwitchEngineBase::throwCount() const {
    return static_cast<int>(std::max(m_node.inputs.size(), m_node.outputs.size()));
}

void RFSwitchEngineBase::setActiveThrow(int index) {
    m_active_throw = std::clamp(index, 0, throwCount() - 1);
    m_dirty = true;
}

void RFSwitchEngineBase::setInsertionLoss_dB(double dB) {
    m_insertion_loss_dB = std::clamp(dB, 0.0, MAX_INSERTION_LOSS_DB);
    m_dirty = true;
}

void RFSwitchEngineBase::setIsolation_dB(double dB) {
    m_isolation_dB = std::clamp(dB, 0.0, MAX_ISOLATION_DB);
    m_dirty = true;
}

void RFSwitchEngineBase::setEnableNonlinear(bool enabled) {
    m_nonlinear.setEnabled(enabled);
    m_dirty = true;
}

void RFSwitchEngineBase::updateIntercept() {
    // As on the amplifier, a default OIP3 lets P1dB seed the cubic intercept.
    m_nonlinear.setOIP3_dBm(m_oip3_dBm == DEFAULT_NONLINEAR_DBM &&
                                    m_p1db_dBm != DEFAULT_NONLINEAR_DBM
                                ? m_p1db_dBm + NonlinearModel::kOip3OverP1dB_dB
                                : m_oip3_dBm);
    m_dirty = true;
}

void RFSwitchEngineBase::setOIP3_dBm(double dBm) {
    m_oip3_dBm = std::clamp(dBm, MIN_NONLINEAR_DBM, MAX_NONLINEAR_DBM);
    updateIntercept();
}

void RFSwitchEngineBase::setP1dB_dBm(double dBm) {
    m_p1db_dBm = std::clamp(dBm, MIN_NONLINEAR_DBM, MAX_NONLINEAR_DBM);
    updateIntercept();
}

void RFSwitchEngineBase::setSParamMode(bool enabled) {
    m_sparam_mode = enabled && (m_sparam_filepath.empty() || sparamLoaded());
    m_dirty = true;
}

void RFSwitchEngineBase::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_data = {};
    if (!path.empty() && m_sparam_data.load(path) && m_sparam_data.numPorts() != throwCount() + 1) {
        LOG_WARN("Switch Touchstone requires %d ports: %s", throwCount() + 1, path.c_str());
        m_sparam_data = {};
    }
    setSParamMode(sparamLoaded());
}

std::shared_ptr<const FileBackedState> RFSwitchEngineBase::captureFileBackedState() const {
    return m_sparam_filepath.empty() ? nullptr : captureSParamFile(m_sparam_data, m_sparam_mode);
}

void RFSwitchEngineBase::restoreFileBackedState(const FileBackedState &state) {
    restoreSParamFile(state, m_sparam_data, m_sparam_mode);
    m_dirty = true;
}

nlohmann::json RFSwitchEngineBase::serialize() const {
    return {{"active_throw", m_active_throw}, {"insertion_loss_dB", m_insertion_loss_dB},
            {"isolation_dB", m_isolation_dB}, {"enable_nonlinear", enableNonlinear()},
            {"oip3_dBm", m_oip3_dBm},         {"p1db_dBm", m_p1db_dBm},
            {"sparam_mode", m_sparam_mode},   {"sparam_filepath", m_sparam_filepath}};
}

void RFSwitchEngineBase::deserialize(const nlohmann::json &j) {
    if (const auto it = j.find("active_throw"); it != j.end()) {
        if (it->is_number_integer())
            setActiveThrow(it->get<int>());
        else if (throwCount() == 2 && it->is_number_float()) // Legacy SPDT JSON accepted floats.
            setActiveThrow(it->get<double>() >= 1.0 ? 1 : 0);
        else if (it->is_string()) {
            const auto &name = it->get_ref<const std::string &>();
            if (name.size() == 2 && name[0] == 'T' && name[1] >= '1' &&
                name[1] < '1' + throwCount())
                setActiveThrow(name[1] - '1');
        }
    }
    setInsertionLoss_dB(j.value("insertion_loss_dB", DEFAULT_INSERTION_LOSS_DB));
    setIsolation_dB(j.value("isolation_dB", DEFAULT_ISOLATION_DB));
    setOIP3_dBm(j.value("oip3_dBm", DEFAULT_NONLINEAR_DBM));
    setP1dB_dBm(j.value("p1db_dBm", DEFAULT_NONLINEAR_DBM));
    setEnableNonlinear(j.value("enable_nonlinear", false));
    const auto path = j.contains("sparam_filepath") ? j.at("sparam_filepath").get<std::string>()
                                                    : j.value("sparam_path", "");
    if (path != m_sparam_filepath)
        setSParamFilepath(path);
    setSParamMode(j.value("sparam_mode", false));
}

int RFSwitchEngineBase::selectedSparamIndex() const {
    if (!m_sparam_mode || !sparamLoaded())
        return -1;
    // Touchstone port 1 is COM; ports 2–N are T1–Tn. Matrix index = row (out) * N + col (in).
    const int throw_port = m_active_throw + 1;
    return m_node.inputs.size() == 1 ? throw_port * m_sparam_data.numPorts() : throw_port;
}

double RFSwitchEngineBase::selectedPowerGain(int param, double freq_Hz, double ideal_gain) const {
    return param < 0 ? ideal_gain : std::norm(m_sparam_data.interpolate(freq_Hz, param));
}

void RFSwitchEngineBase::transferSelectedTone(Spectrum::Tone &tone, int param) const {
    if (param < 0)
        tone.power_dBm -= m_insertion_loss_dB;
    else {
        m_sparam_data.applyToTone(tone, param);
        tone.out_of_band = tone.out_of_band || !m_sparam_data.inBand(std::abs(tone.freq_Hz));
    }
}

void RFSwitchEngineBase::transferSelectedPhase(const Spectrum *input, Spectrum &out,
                                               int param) const {
    if (param >= 0 && input) {
        m_sparam_data.applyToBinPhase(input, out, param);
        out.out_of_band.resize(out.frequencies.size());
        const bool has_input_mask = input->out_of_band.size() == out.frequencies.size();
        for (size_t bin = 0; bin < out.frequencies.size(); ++bin)
            out.out_of_band[bin] = (has_input_mask && input->out_of_band[bin]) ||
                                   !m_sparam_data.inBand(std::abs(out.frequencies[bin]));
    } else {
        out.out_of_band.clear();
        if (input && !input->phase_deg.empty())
            out.phase_deg = input->phase_deg;
        else
            out.phase_deg.assign(out.frequencies.size(), 0.0);
    }
}

void RFSwitchEngineBase::applyNonlinearity(Spectrum &out, size_t selected_count) const {
    if (!enableNonlinear() || selected_count == 0)
        return;
    // Selected fundamentals already have their linear gain. Leave leakage out of the cubic
    // model and append distortion after every routed tone so lookup order stays unchanged.
    const auto result = m_nonlinear.processThirdOrder(std::span(out.tones).first(selected_count));
    for (size_t i = 0; i < selected_count; ++i)
        out.tones[i].power_dBm += result.tone_compression_dB[i];
    out.tones.insert(out.tones.end(), result.extra_tones.begin(), result.extra_tones.end());
}

void RFSwitchEngineBase::updateFanout(const Spectrum *input, bool zero_tiny_grid) {
    const int selected_param = selectedSparamIndex();
    const double isolation_gain = dbToLinear(-m_isolation_dB);
    const double ideal_gain = selected_param < 0 ? dbToLinear(-m_insertion_loss_dB) : 0.0;
    for (size_t port = 0; port < m_node.outputs.size(); ++port) {
        auto &out = m_node.outputs[port];
        const bool selected = static_cast<int>(port) == m_active_throw;
        if (input && !input->frequencies.empty())
            out.frequencies = input->frequencies;
        else if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);
        if (input)
            out.tones = input->tones;
        else
            out.tones.clear();
        if (selected) {
            for (auto &tone : out.tones)
                transferSelectedTone(tone, selected_param);
            applyNonlinearity(out, out.tones.size());
        } else {
            for (auto &tone : out.tones)
                tone.power_dBm -= m_isolation_dB;
        }
        out.is_complex_baseband = input && input->is_complex_baseband;
        out.fs_Hz = input ? input->fs_Hz : 0.0;
        transferSelectedPhase(input, out, selected ? selected_param : -1);
        const size_t n = out.frequencies.size();
        if (zero_tiny_grid && n < 2) {
            out.noise_W.assign(n, 0.0);
            out.noise_added_W.assign(n, 0.0);
            out.noise_total_W.assign(n, 0.0);
            out.phase_deg.assign(n, 0.0);
        } else {
            out.noise_W.resize(n);
            out.noise_added_W.resize(n);
            out.noise_total_W.resize(n);
            for (size_t bin = 0; bin < n; ++bin) {
                const double gain =
                    selected ? selectedPowerGain(selected_param, out.frequencies[bin], ideal_gain)
                             : isolation_gain;
                const double noise =
                    input && bin < input->noise_total_W.size() ? input->noise_total_W[bin] : 0.0;
                out.noise_W[bin] = gain * noise;
                out.noise_added_W[bin] = k * T * std::max(0.0, 1.0 - gain);
                out.noise_total_W[bin] = out.noise_W[bin] + out.noise_added_W[bin];
            }
        }
        out.bumpGeneration();
    }
}
