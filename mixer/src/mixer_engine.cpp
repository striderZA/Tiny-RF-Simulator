#include "mixer_engine.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>

MixerEngine::MixerEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Mixer", 1, 1) {}

void MixerEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!beginUpdate(in_ptr))
        return;

    auto &out = m_node.outputs[0];

    if (in_ptr && !in_ptr->frequencies.empty()) {
        out.frequencies = in_ptr->frequencies;
    } else if (out.frequencies.size() < 2) {
        buildDefaultFrequencyGrid(out.frequencies);
    }

    const size_t N = out.frequencies.size();

    // Frequency conversion: each input tone produces sum and difference
    out.tones.clear();
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    if (in_ptr) {
        for (const auto &tone : in_ptr->tones) {
            Spectrum::Tone lower;
            lower.freq_Hz = in_ptr->is_complex_baseband ? (tone.freq_Hz - m_lo_freq_Hz)
                                                        : std::abs(tone.freq_Hz - m_lo_freq_Hz);
            lower.power_dBm = tone.power_dBm + m_conv_gain_dB;
            // Real A·cos(2πft+φ)·cos(2π·LO·t): the difference term cos(2π(f−LO)t+φ)
            // has phase −φ when f < LO. Complex input shifts without conjugation.
            const bool conjugates = !in_ptr->is_complex_baseband && tone.freq_Hz < m_lo_freq_Hz;
            lower.phase_deg = conjugates ? -tone.phase_deg : tone.phase_deg;
            lower.is_distortion = tone.is_distortion;
            out.tones.push_back(lower);

            Spectrum::Tone upper;
            upper.freq_Hz = tone.freq_Hz + m_lo_freq_Hz;
            upper.power_dBm = tone.power_dBm + m_conv_gain_dB;
            upper.phase_deg = tone.phase_deg;
            upper.is_distortion = tone.is_distortion;
            out.tones.push_back(upper);
        }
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
        out.bumpGeneration();
        return;
    }

    double G = dbToLinear(m_conv_gain_dB);
    double added_density = addedNoiseDensity_W_per_Hz(m_nf_dB, G);

    out.noise_W.assign(N, 0.0);
    if (in_ptr && !in_ptr->is_complex_baseband && out.frequencies.front() < 0.0) {
        const auto &freq = out.frequencies;
        const double step = freq[1] - freq[0];
        bool uniform = true;
        for (size_t i = 2; i < N; ++i) {
            if (freq[i] - freq[i - 1] != step) {
                uniform = false;
                break;
            }
        }
        const auto width = [&](size_t i) {
            if (i == 0)
                return freq[1] - freq[0];
            if (i + 1 == N)
                return freq[N - 1] - freq[N - 2];
            return (freq[i + 1] - freq[i - 1]) * 0.5;
        };
        size_t lower_cursor = 0, upper_cursor = 0;
        const auto deposit = [&](double target, double density, size_t source, size_t &cursor) {
            if (target < freq.front() || target > freq.back())
                return;
            while (cursor < N && freq[cursor] < target)
                ++cursor;
            const double tolerance =
                8.0 * std::numeric_limits<double>::epsilon() *
                std::max({1.0, std::abs(freq[source]), std::abs(m_lo_freq_Hz), std::abs(target)});
            if (freq[cursor] == target) {
                out.noise_W[cursor] += uniform ? density : density * width(source) / width(cursor);
                return;
            }
            const double power = uniform ? density : density * width(source);
            const auto add = [&](size_t index, double fraction) {
                out.noise_W[index] += uniform ? power * fraction : power * fraction / width(index);
            };
            if (std::abs(target) <= tolerance && cursor > 0 && cursor < N &&
                freq[cursor - 1] < 0.0 && freq[cursor] > 0.0 &&
                std::abs(freq[cursor - 1] + freq[cursor]) <=
                    8.0 * std::numeric_limits<double>::epsilon() *
                        std::max(-freq[cursor - 1], freq[cursor])) {
                add(cursor - 1, 0.5);
                add(cursor, 0.5);
                return;
            }
            size_t index = cursor;
            if (index > 0) {
                const double left = target - freq[index - 1];
                const double right = freq[index] - target;
                const double tie_tolerance = std::min(tolerance, std::min(left, right) * 1e-9);
                if (left < right - tie_tolerance ||
                    (std::abs(left - right) <= tie_tolerance && target < 0.0))
                    --index;
            }
            add(index, 1.0);
        };
        for (size_t i = 0; i < N && i < in_ptr->noise_total_W.size(); ++i) {
            const double density = G * in_ptr->noise_total_W[i];
            deposit(freq[i] - m_lo_freq_Hz, density, i, lower_cursor);
            deposit(freq[i] + m_lo_freq_Hz, density, i, upper_cursor);
        }
    } else if (in_ptr && in_ptr->is_complex_baseband) {
        const auto &freq = out.frequencies;
        size_t lower_cursor = 0, upper_cursor = 0;
        const auto deposit = [&](double target, double density, size_t &cursor) {
            if (target < freq.front() || target > freq.back())
                return;
            while (cursor < N && freq[cursor] < target)
                ++cursor;
            size_t index = cursor;
            if (index > 0 && target - freq[index - 1] <= freq[index] - target)
                --index;
            out.noise_W[index] += density;
        };
        for (size_t i = 0; i < in_ptr->frequencies.size() && i < in_ptr->noise_total_W.size();
             ++i) {
            const double density = G * in_ptr->noise_total_W[i];
            deposit(freq[i] - m_lo_freq_Hz, density, lower_cursor);
            deposit(freq[i] + m_lo_freq_Hz, density, upper_cursor);
        }
    } else if (in_ptr) {
        const auto addTranslatedNoise = [&](double frequency_Hz, double density_W_per_Hz) {
            const auto bin =
                std::lower_bound(out.frequencies.begin(), out.frequencies.end(), frequency_Hz);
            if (bin == out.frequencies.end() || frequency_Hz < out.frequencies.front())
                return;

            size_t index = static_cast<size_t>(bin - out.frequencies.begin());
            if (index > 0 &&
                frequency_Hz - out.frequencies[index - 1] <= out.frequencies[index] - frequency_Hz)
                --index;
            out.noise_W[index] += density_W_per_Hz;
        };

        for (size_t i = 0; i < in_ptr->frequencies.size() && i < in_ptr->noise_total_W.size();
             ++i) {
            const double density_W_per_Hz = G * in_ptr->noise_total_W[i];
            const double input_frequency_Hz = in_ptr->frequencies[i];
            const double difference_frequency_Hz =
                in_ptr->is_complex_baseband ? input_frequency_Hz - m_lo_freq_Hz
                                            : std::abs(input_frequency_Hz - m_lo_freq_Hz);
            addTranslatedNoise(difference_frequency_Hz, density_W_per_Hz);
            addTranslatedNoise(input_frequency_Hz + m_lo_freq_Hz, density_W_per_Hz);
        }
    }

    out.noise_added_W.resize(N);
    if (added_density <= 0.0) {
        out.noise_added_W.assign(N, 0.0);
    } else {
        out.noise_added_W.assign(N, added_density);
    }
    out.noise_total_W.resize(N);
    for (size_t i = 0; i < N; ++i) {
        out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
    }

    out.bumpGeneration();
}

nlohmann::json MixerEngine::serialize() const {
    return {{"lo_freq_Hz", m_lo_freq_Hz}, {"conv_gain_dB", m_conv_gain_dB}, {"nf_dB", m_nf_dB}};
}

void MixerEngine::deserialize(const nlohmann::json &j) {
    m_lo_freq_Hz = j.value("lo_freq_Hz", 1e9);
    m_conv_gain_dB = j.contains("conv_gain_dB") ? j["conv_gain_dB"].get<double>()
                                                : j.value("conversion_gain_dB", -6.0);
    m_nf_dB = j.value("nf_dB", 0.0);
    m_dirty = true;
}

std::string MixerEngine::hoverSummary() const {
    return "LO: " + std::to_string(m_lo_freq_Hz / 1e6) +
           " MHz | Conv Gain: " + std::to_string(m_conv_gain_dB) +
           " dB | NF: " + std::to_string(m_nf_dB) + " dB";
}
