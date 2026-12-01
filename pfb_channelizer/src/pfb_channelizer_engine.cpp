#define _USE_MATH_DEFINES
#include "pfb_channelizer_engine.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

PFBChannelizerEngine::PFBChannelizerEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "PFB", 1, 2) {}

void PFBChannelizerEngine::prepareToneIndex(size_t expected_tones) {
    constexpr size_t min_capacity = 8;
    if (expected_tones == 0)
        return;
    if (expected_tones > std::numeric_limits<size_t>::max() / 2)
        throw std::length_error("PFB tone index size overflow");

    const size_t required = std::max(min_capacity, expected_tones * 2);
    size_t capacity = min_capacity;
    while (capacity < required) {
        if (capacity > std::numeric_limits<size_t>::max() / 2)
            throw std::length_error("PFB tone index size overflow");
        capacity *= 2;
    }
    if (m_tone_index.size() >= capacity)
        return;

    m_tone_index.assign(capacity, {});
    m_tone_index_mask = capacity - 1;
    m_tone_index_generation = 0;
}

PFBChannelizerEngine::ToneIndexSlot &PFBChannelizerEngine::toneIndexSlot(double freq_Hz) {
    const size_t start = std::hash<double>{}(freq_Hz)&m_tone_index_mask;
    for (size_t offset = 0; offset < m_tone_index.size(); ++offset) {
        const size_t index = (start + offset) & m_tone_index_mask;
        auto &slot = m_tone_index[index];
        if (!slot.occupied || slot.generation != m_tone_index_generation)
            return slot;
        if (slot.freq_Hz == freq_Hz)
            return slot;
    }
    throw std::logic_error("PFB tone index is full");
}

int PFBChannelizerEngine::outputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (index < 0 || static_cast<size_t>(index) >= node.output_pin_ids.size())
                return -1;
            return node.output_pin_ids[index];
        }
    }
    return -1;
}

void PFBChannelizerEngine::setChannelCount(int M) {
    if (M < 2)
        M = 2;
    if (M > 2048)
        M = 2048;
    if (M != m_cfg.M) {
        m_cfg.M = M;
        m_dirty = true;
        if (m_active_channel >= M)
            m_active_channel = M - 1;
    }
}

void PFBChannelizerEngine::setTapsPerBranch(int K) {
    if (K < 1)
        K = 1;
    if (K > 64)
        K = 64;
    if (K != m_cfg.K) {
        m_cfg.K = K;
        m_dirty = true;
    }
}

void PFBChannelizerEngine::setKaiserBeta(double beta) {
    if (beta < 0.0)
        beta = 0.0;
    if (beta > 20.0)
        beta = 20.0;
    if (beta != m_cfg.beta) {
        m_cfg.beta = beta;
        m_dirty = true;
    }
}

void PFBChannelizerEngine::setSamplingRatio(int ratio) {
    ratio = std::clamp(ratio, 1, 2);
    if (ratio != m_cfg.sampling_ratio) {
        m_cfg.sampling_ratio = ratio;
        m_dirty = true;
    }
}

void PFBChannelizerEngine::setActiveChannel(int ch) {
    if (ch < 0)
        ch = 0;
    if (ch >= m_cfg.M)
        ch = m_cfg.M - 1;
    if (ch != m_active_channel) {
        m_active_channel = ch;
        m_dirty = true;
    }
}

void PFBChannelizerEngine::update(double) {
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!beginUpdate(in_ptr))
        return;

    if (in_ptr && in_ptr->fs_Hz > 0.0) {
        if (m_cfg.Fs_Hz != in_ptr->fs_Hz || !m_fs_from_input) {
            m_cfg.Fs_Hz = in_ptr->fs_Hz;
            m_fs_from_input = true;
            m_cached_freqs.clear();
            m_cached_Fs_Hz = 0.0;
            m_channels.clear();
        }
    } else if (m_fs_from_input) {
        m_cfg.Fs_Hz = 0.0;
        m_fs_from_input = false;
        m_cached_freqs.clear();
        m_cached_Fs_Hz = 0.0;
        m_channels.clear();
    }

    auto &out = m_node.outputs[0];

    if (!in_ptr || in_ptr->frequencies.size() < 2 || m_cfg.Fs_Hz <= 0.0) {
        out.frequencies.clear();
        out.tones.clear();
        out.noise_W.clear();
        out.noise_total_W.clear();
        out.noise_added_W.clear();
        out.phase_deg.clear();
        out.fs_Hz = outputFs_Hz();
        out.bumpGeneration();
        out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
        // Sever the full-band output too: it previously retained the last
        // computed spectrum, so consumers caching on (pointer, generation)
        // kept serving stale data after the input was cut.
        auto &out_full = m_node.outputs[1];
        out_full.frequencies.clear();
        out_full.tones.clear();
        out_full.noise_W.clear();
        out_full.noise_total_W.clear();
        out_full.noise_added_W.clear();
        out_full.phase_deg.clear();
        out_full.fs_Hz = m_cfg.Fs_Hz;
        out_full.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
        m_overlap_counts.clear();
        out_full.bumpGeneration();
        return;
    }

    // bin_weights depend on the shared prototype response, which is a function
    // of both K and beta — a stale guard here would leave the noise path using
    // filter weights from the last grid/Fs/M change while the tone path
    // evaluates the response live, producing an internally inconsistent
    // spectrum.
    // The sampling ratio changes only outputFs_Hz, so it must not rebuild the
    // channel table: geometry, weights, ENBW, and noise are ratio-independent.
    if (in_ptr->frequencies != m_cached_freqs || m_cfg.Fs_Hz != m_cached_Fs_Hz ||
        m_cfg.K != m_cached_K || m_cfg.beta != m_cached_beta ||
        m_channels.size() != static_cast<size_t>(m_cfg.M)) {
        recomputeChannels(in_ptr->frequencies);
        m_cached_freqs = in_ptr->frequencies;
        m_cached_Fs_Hz = m_cfg.Fs_Hz;
        m_cached_K = m_cfg.K;
        m_cached_beta = m_cfg.beta;
    }

    const double channel_spacing = m_cfg.Fs_Hz / m_cfg.M;

    for (auto &ch : m_channels) {
        // Channel noise = continuous ENBW x |H|^2-weighted mean input PSD over the
        // channel's grid support. A flat input gives kT*ENBW on any grid. A channel
        // with fewer than two bins has no usable estimate and reads NaN (unavailable).
        double weight_sum = 0.0;
        double weighted_psd_sum = 0.0;
        ch.tones.clear();
        ch.tone_weights.clear();

        for (size_t i = 0; i < ch.bin_indices.size(); ++i) {
            int idx = ch.bin_indices[i];
            double weight = ch.bin_weights[i];

            double psd = (idx < static_cast<int>(in_ptr->noise_total_W.size()))
                             ? in_ptr->noise_total_W[idx]
                             : 0.0;
            const double weight_sq = weight * weight;
            weight_sum += weight_sq;
            weighted_psd_sum += psd * weight_sq;
        }
        ch.noise_W = (ch.bin_indices.size() >= 2 && weight_sum > 0.0)
                         ? ch.enbw_Hz * (weighted_psd_sum / weight_sum)
                         : std::numeric_limits<double>::quiet_NaN();

        for (const auto &tone : in_ptr->tones) {
            double offset = tone.freq_Hz - ch.center_freq_Hz;
            if (std::abs(offset) <= ch.bandwidth_Hz) {
                Spectrum::Tone t = tone;
                double w = m_design.responseAt(offset / channel_spacing);
                double power_lin = std::pow(10.0, tone.power_dBm / 10.0) * w * w;
                t.power_dBm = 10.0 * std::log10(power_lin + 1e-300);
                ch.tones.push_back(t);
                ch.tone_weights.push_back(w);
            }
        }
    }

    // OUT1 is the active channel's own complex-baseband spectrum, not a slice
    // of the input grid. Its bins are centred on 0 Hz in ascending order and
    // span exactly outputFs_Hz = ratio*Fs/M. Input bins and tones fold into
    // [-outputFs/2, +outputFs/2) with their filter weights, so the output grid
    // is the decimated channel grid every consumer reads.
    const auto &active = m_channels[m_active_channel];
    const double output_fs = outputFs_Hz();
    const double channel_centre = active.center_freq_Hz;
    const double df_in = in_ptr->frequencies.size() >= 2
                             ? in_ptr->frequencies[1] - in_ptr->frequencies[0]
                             : output_fs;
    // The output grid keeps the channel's input-grid resolution and doubles its
    // bin count at 2x, so a ratio change never jitters the channel bin spacing.
    const double spacing = m_cfg.Fs_Hz / m_cfg.M;
    size_t n = 2;
    if (spacing > 0.0 && df_in > 0.0) {
        const long long bins_per_channel = std::max(2LL, std::llround(spacing / df_in));
        n = static_cast<size_t>(bins_per_channel) *
            static_cast<size_t>(std::max(1, m_cfg.sampling_ratio));
    }
    const double df_out = output_fs / static_cast<double>(n);

    out.frequencies.resize(n);
    out.noise_W.assign(n, 0.0);
    out.noise_total_W.assign(n, 0.0);
    out.noise_added_W.assign(n, 0.0);
    out.phase_deg.assign(n, 0.0);
    out.fs_Hz = output_fs;
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;

    const long long half = static_cast<long long>(n / 2);
    for (size_t i = 0; i < n; ++i)
        out.frequencies[i] = (static_cast<double>(i) - static_cast<double>(half)) * df_out;

    auto fold = [output_fs](double offset) {
        if (!(output_fs > 0.0))
            return offset;
        double folded = std::fmod(offset + output_fs / 2.0, output_fs);
        if (folded < 0.0)
            folded += output_fs;
        return folded - output_fs / 2.0;
    };

    // Each channel bin's filtered power psd*w^2*df_in moves to the output bin
    // that holds its folded offset. Accumulating power (then dividing by the
    // output bin width) makes sum(output PSD * df_out) equal the channel's
    // weighted input-bin power, and keeps a flat noise floor flat.
    std::vector<double> bin_power_W(n, 0.0);
    for (size_t i = 0; i < active.bin_indices.size(); ++i) {
        const int src_idx = active.bin_indices[i];
        const double weight = active.bin_weights[i];
        const double psd = (src_idx < static_cast<int>(in_ptr->noise_total_W.size()))
                               ? in_ptr->noise_total_W[src_idx]
                               : 0.0;
        const double folded = fold(in_ptr->frequencies[src_idx] - channel_centre);
        long long index =
            static_cast<long long>(std::llround((folded - out.frequencies.front()) / df_out));
        index = std::clamp(index, 0LL, static_cast<long long>(n) - 1);
        bin_power_W[static_cast<size_t>(index)] += psd * weight * weight * df_in;
    }
    for (size_t i = 0; i < n; ++i) {
        const double density = df_out > 0.0 ? bin_power_W[i] / df_out : 0.0;
        out.noise_W[i] = density;
        out.noise_total_W[i] = density;
    }
    // A channel with fewer than two input bins has no usable channel estimate
    // (ch.noise_W is NaN). Its output grid must read unavailable too, not a
    // finite density derived from the single bin, so PowerMeter rejects it.
    if (active.bin_indices.size() < 2 || !std::isfinite(m_channels[m_active_channel].noise_W)) {
        const double unavailable = std::numeric_limits<double>::quiet_NaN();
        std::fill(out.noise_W.begin(), out.noise_W.end(), unavailable);
        std::fill(out.noise_total_W.begin(), out.noise_total_W.end(), unavailable);
    }

    out.tones = active.tones;
    for (auto &tone : out.tones)
        tone.freq_Hz = fold(tone.freq_Hz - channel_centre);

    out.bumpGeneration();

    // Build full spectrum into outputs[1]
    // Each bin gets the average noise density across the channels that
    // cover it. The per-channel density is total channel noise power
    // divided by channel bandwidth, giving a noise reduction proportional
    // to the filter's effective bandwidth. Averaging by overlap count
    // removes ripple from overlapping channel contributions.
    auto &out_full = m_node.outputs[1];
    out_full.frequencies = in_ptr->frequencies;
    out_full.fs_Hz = m_cfg.Fs_Hz;

    size_t n_full = in_ptr->frequencies.size();
    out_full.noise_W.assign(n_full, 0.0);
    out_full.noise_total_W.assign(n_full, 0.0);
    out_full.noise_added_W.assign(n_full, 0.0);
    m_overlap_counts.assign(n_full, 0);
    m_covered_bins.assign(n_full, 0);
    // Accumulate PSD (W/Hz), not per-bin power. Each channel's noise density
    // is total channel noise power divided by the channel bandwidth, then
    // averaged across overlapping channels to produce a flat combined band.
    // A channel without a usable estimate (NaN) contributes nothing, but still
    // covers its bins; a bin left with no usable channel is unavailable (NaN),
    // not zero, so PowerMeter reports it as unavailable.
    for (const auto &ch : m_channels) {
        const bool usable = std::isfinite(ch.noise_W);
        const double density = usable ? ch.noise_W / channel_spacing : 0.0;
        for (int bin_idx : ch.bin_indices) {
            if (bin_idx >= 0 && bin_idx < static_cast<int>(n_full)) {
                m_covered_bins[bin_idx] = 1;
                if (usable) {
                    out_full.noise_W[bin_idx] += density;
                    out_full.noise_total_W[bin_idx] += density;
                    ++m_overlap_counts[bin_idx];
                }
            }
        }
    }
    for (size_t i = 0; i < n_full; ++i) {
        if (m_overlap_counts[i] > 1) {
            out_full.noise_W[i] /= static_cast<double>(m_overlap_counts[i]);
            out_full.noise_total_W[i] /= static_cast<double>(m_overlap_counts[i]);
        } else if (m_overlap_counts[i] == 0 && m_covered_bins[i]) {
            out_full.noise_W[i] = std::numeric_limits<double>::quiet_NaN();
            out_full.noise_total_W[i] = std::numeric_limits<double>::quiet_NaN();
        }
    }
    out_full.phase_deg = in_ptr->phase_deg;
    out_full.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    // Each input tone should appear once in the full-band output. Overlapping
    // channel filters produce multiple representations of the same tone; keep
    // the strongest filtered representation rather than exposing duplicates.
    // A reusable frequency index preserves first-appearance ordering while
    // avoiding a scan through all previously emitted tones.
    out_full.tones.clear();
    prepareToneIndex(in_ptr->tones.size());
    if (++m_tone_index_generation == 0) {
        for (auto &slot : m_tone_index)
            slot = {};
        m_tone_index_generation = 1;
    }
    for (const auto &ch : m_channels) {
        for (size_t i = 0; i < ch.tones.size(); ++i) {
            // OUT2 is input-referred: this copy's channel response is divided back out, so
            // every covering channel's copy of a tone reads the level it had at the input.
            Spectrum::Tone tone = ch.tones[i];
            const double weight = ch.tone_weights[i];
            if (!(weight > 0.0))
                continue;
            tone.power_dBm -= 20.0 * std::log10(weight);
            if (std::isnan(tone.freq_Hz)) {
                out_full.tones.push_back(tone);
                continue;
            }
            auto &slot = toneIndexSlot(tone.freq_Hz);
            if (!slot.occupied || slot.generation != m_tone_index_generation) {
                slot.freq_Hz = tone.freq_Hz;
                slot.output_index = out_full.tones.size();
                slot.generation = m_tone_index_generation;
                slot.occupied = true;
                out_full.tones.push_back(tone);
            } else if (tone.power_dBm > out_full.tones[slot.output_index].power_dBm) {
                out_full.tones[slot.output_index] = tone;
            }
        }
    }

    out_full.bumpGeneration();
}

void PFBChannelizerEngine::recomputeChannels(const std::vector<double> &freqs) {
    m_design = PfbFilterDesign(m_cfg.M, m_cfg.K, m_cfg.beta);
    const double channel_spacing = m_cfg.Fs_Hz / m_cfg.M;
    const double enbw_Hz = channel_spacing * m_design.normalizedNoiseBandwidth();
    const double bw3dB_Hz = channel_spacing * m_design.minus3dBWidth();
    double nyquist = m_cfg.Fs_Hz / 2.0;
    m_channels.resize(m_cfg.M);

    for (int k = 0; k < m_cfg.M; ++k) {
        auto &ch = m_channels[k];
        ch.channel_index = k;
        ch.center_freq_Hz = -nyquist + channel_spacing / 2.0 + k * channel_spacing;
        ch.bandwidth_Hz = channel_spacing;
        ch.bw3dB_Hz = bw3dB_Hz;
        ch.enbw_Hz = enbw_Hz;
        ch.bin_indices.clear();
        ch.bin_weights.clear();

        for (int i = 0; i < static_cast<int>(freqs.size()); ++i) {
            if (freqs[i] < -nyquist || freqs[i] > nyquist)
                continue;
            double offset = freqs[i] - ch.center_freq_Hz;
            if (std::abs(offset) <= channel_spacing) {
                ch.bin_indices.push_back(i);
                ch.bin_weights.push_back(m_design.responseAt(offset / channel_spacing));
            }
        }
    }
}

nlohmann::json PFBChannelizerEngine::serialize() const {
    return {{"channel_count", m_cfg.M},
            {"taps_per_branch", m_cfg.K},
            {"kaiser_beta", m_cfg.beta},
            {"sampling_ratio", m_cfg.sampling_ratio},
            {"active_channel", m_active_channel}};
}

void PFBChannelizerEngine::deserialize(const nlohmann::json &j) {
    m_cfg.M = j.value("channel_count", 32);
    if (m_cfg.M < 2)
        m_cfg.M = 2;
    if (m_cfg.M > 2048)
        m_cfg.M = 2048;
    m_cfg.K = std::clamp(j.value("taps_per_branch", 8), 1, 64);
    m_cfg.beta = std::clamp(j.value("kaiser_beta", 8.0), 0.0, 20.0);
    m_cfg.sampling_ratio = std::clamp(j.value("sampling_ratio", 1), 1, 2);
    m_active_channel = j.value("active_channel", 0);
    if (m_active_channel < 0)
        m_active_channel = 0;
    if (m_cfg.M > 0 && m_active_channel >= m_cfg.M)
        m_active_channel = m_cfg.M - 1;
    m_dirty = true;
}

std::optional<double> passbandSNRdB(const PFBChannel &channel) {
    if (!(channel.noise_W > 0.0) || !std::isfinite(channel.noise_W))
        return std::nullopt;

    // Passband tones only: |offset| <= Fs/(2M), the nominal half channel with its edges
    // included. A neighbour's stopband leak sits beyond it and is not signal here.
    const double half_passband_Hz = 0.5 * channel.bandwidth_Hz;
    double strongest_tone_dBm = -std::numeric_limits<double>::infinity();
    for (const auto &tone : channel.tones) {
        if (!std::isfinite(tone.power_dBm))
            continue;
        const double offset = std::abs(tone.freq_Hz - channel.center_freq_Hz);
        if (!(offset <= half_passband_Hz * (1.0 + 1e-9)))
            continue;
        strongest_tone_dBm = std::max(strongest_tone_dBm, tone.power_dBm);
    }
    if (!std::isfinite(strongest_tone_dBm))
        return std::nullopt;

    const double noise_dBm = 10.0 * std::log10(channel.noise_W) + 30.0;
    const double snr_dB = strongest_tone_dBm - noise_dBm;
    return std::isfinite(snr_dB) ? std::optional<double>(snr_dB) : std::nullopt;
}

std::optional<double> PFBChannelizerEngine::computeActiveChannelSNRdB() const {
    if (m_active_channel < 0 || m_active_channel >= static_cast<int>(m_channels.size()))
        return std::nullopt;
    return passbandSNRdB(m_channels[m_active_channel]);
}

std::string PFBChannelizerEngine::hoverSummary() const {
    return "PFB M=" + std::to_string(m_cfg.M) + " K=" + std::to_string(m_cfg.K) +
           " Ch=" + std::to_string(m_active_channel) +
           " OS=" + std::to_string(m_cfg.sampling_ratio) + "x";
}
