#pragma once

#include "common.h"
#include "signal_node.h"

namespace switch_fanout_detail {
inline void update(SignalNode &node, const Spectrum *in, int active_throw, double insertion_loss_dB,
                   double isolation_dB, bool zero_tiny_grid) {
    for (size_t port = 0; port < node.outputs.size(); ++port) {
        auto &out = node.outputs[port];
        const bool selected = static_cast<int>(port) == active_throw;
        const double loss = selected ? insertion_loss_dB : isolation_dB;
        const double gain = dbToLinear(-loss);
        if (in && !in->frequencies.empty())
            out.frequencies = in->frequencies;
        else if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);
        const size_t n = out.frequencies.size();
        if (in)
            out.tones = in->tones;
        else
            out.tones.clear();
        for (auto &tone : out.tones)
            tone.power_dBm -= loss;
        out.is_complex_baseband = in && in->is_complex_baseband;
        out.fs_Hz = in ? in->fs_Hz : 0.0;
        if (zero_tiny_grid && n < 2) {
            out.noise_W.assign(n, 0.0);
            out.noise_added_W.assign(n, 0.0);
            out.noise_total_W.assign(n, 0.0);
            out.phase_deg.assign(n, 0.0);
            out.bumpGeneration();
            continue;
        }
        if (in && !in->phase_deg.empty())
            out.phase_deg = in->phase_deg;
        else
            out.phase_deg.assign(n, 0.0);
        out.noise_W.resize(n);
        out.noise_added_W.resize(n);
        out.noise_total_W.resize(n);
        for (size_t bin = 0; bin < n; ++bin) {
            const double noise =
                in && bin < in->noise_total_W.size() ? in->noise_total_W[bin] : 0.0;
            out.noise_W[bin] = gain * noise;
            out.noise_added_W[bin] = k * T * (1.0 - gain);
            out.noise_total_W[bin] = out.noise_W[bin] + out.noise_added_W[bin];
        }
        out.bumpGeneration();
    }
}
} // namespace switch_fanout_detail
