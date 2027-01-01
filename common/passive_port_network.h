#pragma once

#include "common.h"
#include "signal_node.h"
#include "spectrum.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

// Shared DSP for the passive N-port routing engines (circulator, isolator, directional
// coupler). Each physical port has one input (the wave entering that port) and one output
// (the wave leaving it); gains[out][in] is the power gain from input port `in` to output
// port `out`, so a zero entry is an isolated path and a diagonal entry is a matched port.
namespace passive_port_network {

inline bool hasContent(const Spectrum &spectrum) {
    return !spectrum.frequencies.empty() || !spectrum.tones.empty() || !spectrum.noise_W.empty() ||
           !spectrum.noise_added_W.empty() || !spectrum.noise_total_W.empty() ||
           !spectrum.phase_deg.empty();
}

// Empty when the connected inputs may combine; otherwise the refusal text used by the
// hover summary and log. Like the four-way combiner, empty inputs are skipped.
template <int Ports> std::string refusalReason(const std::array<const Spectrum *, Ports> &inputs) {
    const Spectrum *reference = nullptr;
    for (const Spectrum *input : inputs) {
        if (!input || !hasContent(*input))
            continue;
        if (!reference) {
            reference = input;
            continue;
        }
        if (reference->is_complex_baseband != input->is_complex_baseband)
            return "ADC (complex-baseband) output cannot combine with RF output";
        if (reference->frequencies != input->frequencies)
            return "inputs are on different frequency grids";
    }
    return {};
}

// Recomputes every output port from its contributing input ports. Passive noise follows the
// combiner rule: passed noise is sum(gain * input noise), absent inputs are 290 K
// terminations at their path gain, and kT * max(0, 1 - sum(gain)) absorbs the remaining loss.
template <int Ports>
void update(SignalNode &node, const std::array<const Spectrum *, Ports> &inputs,
            const std::array<std::array<double, Ports>, Ports> &gains, std::string &refusal) {
    refusal = refusalReason<Ports>(inputs);

    const Spectrum *metadata = nullptr;
    for (const Spectrum *input : inputs) {
        if (input && hasContent(*input)) {
            metadata = input;
            break;
        }
    }
    if (!metadata) {
        for (const Spectrum *input : inputs) {
            if (input) {
                metadata = input;
                break;
            }
        }
    }
    const Spectrum *grid = nullptr;
    for (const Spectrum *input : inputs) {
        if (input && !input->frequencies.empty()) {
            grid = input;
            break;
        }
    }

    constexpr double kT = k * T;
    const std::size_t output_count = std::min(node.outputs.size(), static_cast<std::size_t>(Ports));
    for (std::size_t out_index = 0; out_index < output_count; ++out_index) {
        auto &out = node.outputs[out_index];
        const auto &row = gains[out_index];

        if (grid)
            out.frequencies = grid->frequencies;
        else if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);

        const std::size_t bin_count = out.frequencies.size();
        out.is_complex_baseband = metadata ? metadata->is_complex_baseband : false;
        out.fs_Hz = metadata ? metadata->fs_Hz : 0.0;

        if (!refusal.empty()) {
            out.tones.clear();
            out.noise_W.assign(bin_count, 0.0);
            out.noise_added_W.assign(bin_count, 0.0);
            out.noise_total_W.assign(bin_count, 0.0);
            out.phase_deg.assign(bin_count, 0.0);
            out.out_of_band.clear();
            out.bumpGeneration();
            continue;
        }

        out.tones.clear();
        for (std::size_t in_index = 0; in_index < static_cast<std::size_t>(Ports); ++in_index) {
            const Spectrum *input = inputs[in_index];
            const double gain = row[in_index];
            if (!input || !(gain > 0.0))
                continue;
            const double gain_dB = gain == 1.0 ? 0.0 : 10.0 * std::log10(gain);
            for (const auto &tone : input->tones) {
                out.tones.push_back(tone);
                out.tones.back().power_dBm += gain_dB;
            }
        }

        out.out_of_band.clear();
        for (std::size_t in_index = 0; in_index < static_cast<std::size_t>(Ports); ++in_index) {
            const Spectrum *input = inputs[in_index];
            if (!input || input->out_of_band.size() != bin_count)
                continue;
            if (out.out_of_band.empty())
                out.out_of_band.assign(bin_count, false);
            for (std::size_t bin = 0; bin < bin_count; ++bin)
                out.out_of_band[bin] = out.out_of_band[bin] || input->out_of_band[bin];
        }

        const Spectrum *phase_source = nullptr;
        double strongest_gain = 0.0;
        for (std::size_t in_index = 0; in_index < static_cast<std::size_t>(Ports); ++in_index) {
            const Spectrum *input = inputs[in_index];
            if (input && row[in_index] > strongest_gain) {
                strongest_gain = row[in_index];
                phase_source = input;
            }
        }
        if (!phase_source) {
            for (const Spectrum *input : inputs) {
                if (input) {
                    phase_source = input;
                    break;
                }
            }
        }
        out.phase_deg.assign(bin_count, 0.0);
        if (phase_source && !phase_source->phase_deg.empty()) {
            const std::size_t count = std::min(bin_count, phase_source->phase_deg.size());
            std::copy_n(phase_source->phase_deg.begin(), count, out.phase_deg.begin());
        }

        if (bin_count < 2) {
            out.noise_W.assign(bin_count, 0.0);
            out.noise_added_W.assign(bin_count, 0.0);
            out.noise_total_W.assign(bin_count, 0.0);
            out.bumpGeneration();
            continue;
        }

        double sum_gain = 0.0;
        for (double gain : row)
            sum_gain += gain;
        const double passive_term = kT * std::max(0.0, 1.0 - sum_gain);
        out.noise_W.assign(bin_count, 0.0);
        out.noise_added_W.assign(bin_count, passive_term);
        out.noise_total_W.resize(bin_count);
        for (std::size_t bin = 0; bin < bin_count; ++bin) {
            double passed = 0.0;
            double added = passive_term;
            for (std::size_t in_index = 0; in_index < static_cast<std::size_t>(Ports); ++in_index) {
                const double gain = row[in_index];
                const Spectrum *input = inputs[in_index];
                if (!input) {
                    added += gain * kT;
                    continue;
                }
                if (bin < input->noise_total_W.size())
                    passed += gain * input->noise_total_W[bin];
            }
            out.noise_W[bin] = passed;
            out.noise_added_W[bin] = added;
            out.noise_total_W[bin] = passed + added;
        }
        out.bumpGeneration();
    }
}

} // namespace passive_port_network
