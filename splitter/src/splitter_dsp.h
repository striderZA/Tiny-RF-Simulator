#pragma once

#include "common.h"
#include "s_parameter_data.h"
#include "signal_node.h"
#include <cmath>

namespace splitter_detail {
inline void update(SignalNode &node, const Spectrum *in_ptr, bool sparam_mode,
                   const SParameterData &data, int ports, double split_loss_dB) {
    // --- S-parameter mode ---
    if (sparam_mode && data.loaded() && data.numPorts() == ports) {
        // Output k receives S(k+1, 0), row-major with (row, col) = (out, in).

        for (size_t out_idx = 0; out_idx < node.outputs.size(); ++out_idx) {
            auto &out = node.outputs[out_idx];
            const int param_idx = static_cast<int>(out_idx + 1) * ports;

            if (in_ptr && !in_ptr->frequencies.empty())
                out.frequencies = in_ptr->frequencies;
            else if (out.frequencies.size() < 2)
                buildDefaultFrequencyGrid(out.frequencies);

            const size_t N = out.frequencies.size();

            out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
            out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;

            out.tones.clear();
            if (in_ptr) {
                for (const auto &t : in_ptr->tones) {
                    Spectrum::Tone t_out = t;
                    data.applyToTone(t_out, param_idx);
                    out.tones.push_back(t_out);
                }
            }

            data.applyToBinPhase(in_ptr, out, param_idx);
            if (N < 2) {
                out.noise_W.assign(N, 0.0);
                out.noise_added_W.assign(N, 0.0);
                out.noise_total_W.assign(N, 0.0);
                out.bumpGeneration();
                continue;
            }

            out.noise_W.assign(N, 0.0);
            out.noise_added_W.assign(N, 0.0);
            out.noise_total_W.resize(N);

            for (size_t i = 0; i < N; ++i) {
                auto S = data.interpolate(out.frequencies[i], param_idx);
                const double gain = std::norm(S);
                const double nin =
                    (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
                // Passive lossy stage: input noise times power gain plus kT(1-gain).
                out.noise_W[i] = gain * nin;
                out.noise_added_W[i] = k * T * (1.0 - gain);
                out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
            }

            data.markOutOfBand(in_ptr, out);
            out.bumpGeneration();
        }
        return;
    }

    // --- Manual (ideal) mode ---
    for (auto &out : node.outputs) {
        if (in_ptr && !in_ptr->frequencies.empty()) {
            out.frequencies = in_ptr->frequencies;
        } else if (out.frequencies.size() < 2) {
            buildDefaultFrequencyGrid(out.frequencies);
        }

        const size_t N = out.frequencies.size();

        if (in_ptr)
            out.tones = in_ptr->tones;
        else
            out.tones.clear();
        out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
        out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
        // Attenuator precedent: manual mode carries upstream out-of-band marks through and
        // drops any marks a previous S-parameter frame set on this output.
        if (in_ptr)
            out.out_of_band = in_ptr->out_of_band;
        else
            out.out_of_band.clear();
        for (auto &t : out.tones) {
            t.power_dBm -= split_loss_dB;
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
            // The manual tiny-grid path also gets the final fanout-wide bump below.
            out.bumpGeneration();
            continue;
        }

        const double loss_linear = dbToLinear(-split_loss_dB);

        out.noise_W.assign(N, 0.0);
        for (size_t i = 0; i < N; ++i) {
            const double nin =
                (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
            out.noise_W[i] = loss_linear * nin;
        }

        // Passive lossy split: each output adds kT(1-gain), as the attenuator does.
        out.noise_added_W.assign(N, k * T * (1.0 - loss_linear));
        out.noise_total_W.resize(N);
        for (size_t i = 0; i < N; ++i) {
            out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
        }
    }

    for (auto &out : node.outputs)
        out.bumpGeneration();
}
} // namespace splitter_detail
