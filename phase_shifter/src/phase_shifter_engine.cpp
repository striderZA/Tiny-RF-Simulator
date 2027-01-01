#include "phase_shifter_engine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <nlohmann/json.hpp>

PhaseShifterEngine::PhaseShifterEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Phase Shifter", 1, 1) {}

void PhaseShifterEngine::setPhase_deg(double deg) {
    m_phase_deg = std::clamp(deg, -MAX_ABS_PHASE_DEG, MAX_ABS_PHASE_DEG);
    m_dirty = true;
}

void PhaseShifterEngine::setDelay_s(double seconds) {
    m_delay_s = std::clamp(seconds, 0.0, MAX_DELAY_S);
    m_dirty = true;
}

void PhaseShifterEngine::setInsertionLoss_dB(double dB) {
    m_insertion_loss_dB = std::clamp(dB, 0.0, MAX_INSERTION_LOSS_DB);
    m_dirty = true;
}

double PhaseShifterEngine::phaseShiftDeg(double freq_Hz) const {
    double wrapped = std::fmod(m_phase_deg - 360.0 * freq_Hz * m_delay_s, 360.0);
    if (wrapped > 180.0)
        wrapped -= 360.0;
    else if (wrapped <= -180.0)
        wrapped += 360.0;
    return wrapped;
}

std::string PhaseShifterEngine::hoverSummary() const {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "Phase Shifter: phase %.1f deg | delay %.4g ns | IL %.2f dB",
                  m_phase_deg, m_delay_s * 1e9, m_insertion_loss_dB);
    return buf;
}

nlohmann::json PhaseShifterEngine::serialize() const {
    return {{"phase_deg", m_phase_deg},
            {"delay_s", m_delay_s},
            {"insertion_loss_dB", m_insertion_loss_dB}};
}

void PhaseShifterEngine::deserialize(const nlohmann::json &j) {
    setPhase_deg(j.value("phase_deg", 0.0));
    setDelay_s(j.value("delay_s", 0.0));
    setInsertionLoss_dB(j.value("insertion_loss_dB", 0.0));
    m_dirty = true;
}

void PhaseShifterEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!beginUpdate(in_ptr))
        return;

    auto &out = m_node.outputs[0];
    if (in_ptr && !in_ptr->frequencies.empty())
        out.frequencies = in_ptr->frequencies;
    else if (out.frequencies.size() < 2)
        buildDefaultFrequencyGrid(out.frequencies);
    const std::size_t bin_count = out.frequencies.size();

    out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.out_of_band = in_ptr ? in_ptr->out_of_band : std::vector<bool>{};
    for (auto &tone : out.tones) {
        tone.power_dBm -= m_insertion_loss_dB;
        tone.phase_deg += phaseShiftDeg(tone.freq_Hz);
    }

    out.phase_deg.assign(bin_count, 0.0);
    if (in_ptr) {
        const std::size_t count = std::min(bin_count, in_ptr->phase_deg.size());
        std::copy_n(in_ptr->phase_deg.begin(), count, out.phase_deg.begin());
    }
    for (std::size_t bin = 0; bin < bin_count; ++bin)
        out.phase_deg[bin] += phaseShiftDeg(out.frequencies[bin]);

    if (bin_count < 2) {
        out.noise_W.assign(bin_count, 0.0);
        out.noise_added_W.assign(bin_count, 0.0);
        out.noise_total_W.assign(bin_count, 0.0);
        out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
        out.bumpGeneration();
        return;
    }

    const double gain = dbToLinear(-m_insertion_loss_dB);
    out.noise_W.assign(bin_count, 0.0);
    out.noise_added_W.assign(bin_count, 0.0);
    out.noise_total_W.resize(bin_count);
    for (std::size_t bin = 0; bin < bin_count; ++bin) {
        const double nin =
            (in_ptr && bin < in_ptr->noise_total_W.size()) ? in_ptr->noise_total_W[bin] : 0.0;
        out.noise_W[bin] = gain * nin;
        out.noise_added_W[bin] = k * T * (1.0 - gain);
        out.noise_total_W[bin] = out.noise_W[bin] + out.noise_added_W[bin];
    }
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    out.bumpGeneration();
}
