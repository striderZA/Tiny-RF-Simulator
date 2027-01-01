#include "mixer_engine.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {

// Order 15 yields 208 spurious products besides the 1x1 primary pair; the cap keeps the list
// bounded even if a future order limit is raised. Total output tones are bounded separately.
constexpr std::size_t kMaxSpursPerTone = 256;
constexpr std::size_t kMaxSpurCacheEntries = 64;

} // namespace

MixerEngine::MixerEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Mixer", 1, 1) {}

void MixerEngine::setSpurOrderLimit(int order) {
    const int clamped = std::clamp(order, kMinSpurOrderLimit, kMaxSpurOrderLimit);
    if (clamped != m_spur_order_limit) {
        m_spur_order_limit = clamped;
        clearSpurCache();
        m_dirty = true;
    }
}

void MixerEngine::setImageRejection_dB(double irr) {
    const double clamped = std::isfinite(irr) ? std::clamp(irr, 0.0, 200.0) : 0.0;
    if (clamped != m_image_rejection_dB) {
        m_image_rejection_dB = clamped;
        m_dirty = true;
    }
}

void MixerEngine::setSideband(int sideband) {
    const int clamped = sideband <= 0 ? 0 : 1;
    if (clamped != m_sideband) {
        m_sideband = clamped;
        clearSpurCache();
        m_dirty = true;
    }
}

void MixerEngine::setLoIfIsolation_dB(double isolation) {
    const double clamped =
        std::isfinite(isolation) ? std::clamp(isolation, 0.0, kNoIsolation_dB) : kNoIsolation_dB;
    if (clamped != m_lo_if_isolation_dB) {
        m_lo_if_isolation_dB = clamped;
        m_dirty = true;
    }
}

void MixerEngine::setRfIfIsolation_dB(double isolation) {
    const double clamped =
        std::isfinite(isolation) ? std::clamp(isolation, 0.0, kNoIsolation_dB) : kNoIsolation_dB;
    if (clamped != m_rf_if_isolation_dB) {
        m_rf_if_isolation_dB = clamped;
        m_dirty = true;
    }
}

bool MixerEngine::setPhaseNoiseProfile(const phase_noise::Mask &mask, double low_Hz,
                                       double high_Hz) {
    if (!std::isfinite(low_Hz) || !(low_Hz > 0.0) || !std::isfinite(high_Hz) || !(high_Hz > low_Hz))
        return false;
    if (!mask.points.empty() && !mask.valid())
        return false;
    const auto same = [&] {
        if (mask.points.size() != m_phase_noise_mask.points.size() ||
            low_Hz != m_phase_noise_low_Hz || high_Hz != m_phase_noise_high_Hz)
            return false;
        for (std::size_t i = 0; i < mask.points.size(); ++i) {
            const auto &a = mask.points[i];
            const auto &b = m_phase_noise_mask.points[i];
            if (a.offset_Hz != b.offset_Hz || a.level_dBcPerHz != b.level_dBcPerHz)
                return false;
        }
        return true;
    };
    if (same())
        return true;
    m_phase_noise_mask = mask;
    m_phase_noise_low_Hz = low_Hz;
    m_phase_noise_high_Hz = high_Hz;
    m_dirty = true;
    return true;
}

void MixerEngine::clearPhaseNoiseProfile() { setPhaseNoiseProfile(phase_noise::Mask{}, 1e3, 1e6); }

const std::vector<frequency_plan::SpurResponse> &
MixerEngine::spurProducts(double rf_Hz, frequency_plan::ConversionSide side, int order) {
    for (const auto &entry : m_spur_cache) {
        if (entry.rf_Hz == rf_Hz)
            return entry.products;
    }
    if (m_spur_cache.size() >= kMaxSpurCacheEntries)
        m_spur_cache.clear();
    const double wanted_if_Hz = std::abs(rf_Hz - m_lo_freq_Hz);
    const frequency_plan::FrequencyBand if_band{wanted_if_Hz, wanted_if_Hz};
    const frequency_plan::FrequencyBand rf_band{rf_Hz, rf_Hz};
    m_spur_cache.push_back(
        {rf_Hz, frequency_plan::productsAt(rf_Hz, m_lo_freq_Hz, if_band, rf_band, side, order)});
    return m_spur_cache.back().products;
}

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

    // Frequency conversion: each real input tone produces the 1x1 difference and sum first, in
    // input order; spur mode appends the higher-order products and leakage after that prefix.
    out.tones.clear();
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;

    const double G = dbToLinear(m_conv_gain_dB);
    const double irr_scale =
        m_image_rejection_dB > 0.0 ? std::pow(10.0, -m_image_rejection_dB / 10.0) : 1.0;
    const bool real_lo = in_ptr && !in_ptr->is_complex_baseband && m_lo_freq_Hz > 0.0;
    const auto on_image_side = [&](double magnitude_Hz) {
        return m_sideband == 0 ? magnitude_Hz < m_lo_freq_Hz : magnitude_Hz > m_lo_freq_Hz;
    };

    struct EligibleTone {
        const Spectrum::Tone *tone = nullptr;
        double gain_dB = 0.0;
    };
    std::vector<EligibleTone> eligible;
    double strongest_converted_dBm = -std::numeric_limits<double>::infinity();

    if (in_ptr) {
        // Pass 1: the 1x1 difference and sum for input tones, in input order. Network Analyzer
        // Single Conversion indexes this fixed primary prefix. The whole output, including this
        // prefix, shares kMaxOutputTones, so a tone list longer than 2048 is truncated here and
        // its remaining tones produce no spurs or leakage.
        for (const auto &tone : in_ptr->tones) {
            if (out.tones.size() + 2 > kMaxOutputTones)
                break;
            double tone_gain_dB = m_conv_gain_dB;
            if (real_lo && tone.freq_Hz > 0.0 && irr_scale < 1.0 && on_image_side(tone.freq_Hz)) {
                tone_gain_dB = m_conv_gain_dB - m_image_rejection_dB;
            }

            Spectrum::Tone lower;
            lower.freq_Hz = in_ptr->is_complex_baseband ? (tone.freq_Hz - m_lo_freq_Hz)
                                                        : std::abs(tone.freq_Hz - m_lo_freq_Hz);
            lower.power_dBm = tone.power_dBm + tone_gain_dB;
            // Real A·cos(2πft+φ)·cos(2π·LO·t): the difference term cos(2π(f−LO)t+φ)
            // has phase −φ when f < LO. Complex input shifts without conjugation.
            const bool conjugates = !in_ptr->is_complex_baseband && tone.freq_Hz < m_lo_freq_Hz;
            lower.phase_deg = conjugates ? -tone.phase_deg : tone.phase_deg;
            lower.is_distortion = tone.is_distortion;
            out.tones.push_back(lower);

            Spectrum::Tone upper;
            upper.freq_Hz = tone.freq_Hz + m_lo_freq_Hz;
            upper.power_dBm = tone.power_dBm + tone_gain_dB;
            upper.phase_deg = tone.phase_deg;
            upper.is_distortion = tone.is_distortion;
            out.tones.push_back(upper);

            if (real_lo && tone.freq_Hz > 0.0) {
                eligible.push_back({&tone, tone_gain_dB});
                strongest_converted_dBm =
                    std::max(strongest_converted_dBm, tone.power_dBm + tone_gain_dB);
            }
        }

        // Pass 2: higher-order products (spur mode) and LO/RF-to-IF leakage, distortion-flagged.
        // The real-input model requires positive RF and LO; complex or non-positive input keeps
        // only the legacy signed primary shifts. Once the output reaches the cap no further input
        // tone consults the spur cache.
        if (!eligible.empty() && out.tones.size() < kMaxOutputTones) {
            const frequency_plan::ConversionSide side =
                m_sideband == 0 ? frequency_plan::ConversionSide::LowSide
                                : frequency_plan::ConversionSide::HighSide;
            for (const EligibleTone &entry : eligible) {
                if (out.tones.size() >= kMaxOutputTones)
                    break;
                const Spectrum::Tone &tone = *entry.tone;
                if (m_spur_mode) {
                    const auto &products = spurProducts(tone.freq_Hz, side, m_spur_order_limit);
                    std::size_t emitted_spurs = 0;
                    for (const auto &product : products) {
                        if (product.lo_multiple == 1 && product.rf_multiple == 1)
                            continue; // the primary pair is already emitted
                        if (emitted_spurs >= kMaxSpursPerTone ||
                            out.tones.size() >= kMaxOutputTones || !std::isfinite(product.if_Hz))
                            break;
                        Spectrum::Tone spur;
                        spur.freq_Hz = product.if_Hz;
                        spur.power_dBm = tone.power_dBm + entry.gain_dB;
                        const double phase_multiple = product.rf_multiple * tone.phase_deg;
                        if (product.difference) {
                            const double signed_difference = product.lo_multiple * m_lo_freq_Hz -
                                                             product.rf_multiple * tone.freq_Hz;
                            spur.phase_deg =
                                signed_difference >= 0.0 ? -phase_multiple : phase_multiple;
                        } else {
                            spur.phase_deg = phase_multiple;
                        }
                        spur.is_distortion = true;
                        out.tones.push_back(spur);
                        ++emitted_spurs;
                    }
                }
                if (m_rf_if_isolation_dB < kNoIsolation_dB && out.tones.size() < kMaxOutputTones) {
                    Spectrum::Tone leakage;
                    leakage.freq_Hz = tone.freq_Hz;
                    leakage.power_dBm = tone.power_dBm - m_rf_if_isolation_dB;
                    leakage.phase_deg = tone.phase_deg;
                    leakage.is_distortion = true;
                    out.tones.push_back(leakage);
                }
            }
            if (m_lo_if_isolation_dB < kNoIsolation_dB && out.tones.size() < kMaxOutputTones) {
                Spectrum::Tone leakage;
                leakage.freq_Hz = m_lo_freq_Hz;
                leakage.power_dBm = strongest_converted_dBm - m_lo_if_isolation_dB;
                leakage.phase_deg = 0.0;
                leakage.is_distortion = true;
                out.tones.push_back(leakage);
            }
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

    double added_density = addedNoiseDensity_W_per_Hz(m_nf_dB, G);
    const bool scale_image_noise = real_lo && irr_scale < 1.0;
    const auto noise_weight = [&](double frequency_Hz) {
        return scale_image_noise && on_image_side(std::abs(frequency_Hz)) ? irr_scale : 1.0;
    };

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
            const double density = G * noise_weight(freq[i]) * in_ptr->noise_total_W[i];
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
            const double density_W_per_Hz =
                G * noise_weight(in_ptr->frequencies[i]) * in_ptr->noise_total_W[i];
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
    nlohmann::json phase_noise_points = nlohmann::json::array();
    for (const auto &point : m_phase_noise_mask.points)
        phase_noise_points.push_back(
            {{"offset_Hz", point.offset_Hz}, {"level_dBcPerHz", point.level_dBcPerHz}});
    return {{"lo_freq_Hz", m_lo_freq_Hz},
            {"conv_gain_dB", m_conv_gain_dB},
            {"nf_dB", m_nf_dB},
            {"spur_mode", m_spur_mode},
            {"spur_order_limit", m_spur_order_limit},
            {"image_rejection_dB", m_image_rejection_dB},
            {"sideband", m_sideband},
            {"lo_if_isolation_dB", m_lo_if_isolation_dB},
            {"rf_if_isolation_dB", m_rf_if_isolation_dB},
            {"phase_noise_mask", std::move(phase_noise_points)},
            {"phase_noise_low_Hz", m_phase_noise_low_Hz},
            {"phase_noise_high_Hz", m_phase_noise_high_Hz}};
}

void MixerEngine::deserialize(const nlohmann::json &j) {
    const auto number = [&j](const char *key, double fallback) {
        const auto it = j.find(key);
        return it != j.end() && it->is_number() ? it->get<double>() : fallback;
    };

    // Validate the optional phase-noise profile before mutating anything, so a refused
    // profile leaves the engine unchanged.
    phase_noise::Mask profile;
    const auto mask_it = j.find("phase_noise_mask");
    if (mask_it != j.end()) {
        if (!mask_it->is_array())
            throw std::invalid_argument("phase_noise_mask must be a list.");
        for (const auto &entry : *mask_it) {
            if (!entry.is_object())
                throw std::invalid_argument("Every phase_noise_mask entry must be an object.");
            const auto offset_it = entry.find("offset_Hz");
            const auto level_it = entry.find("level_dBcPerHz");
            if (offset_it == entry.end() || !offset_it->is_number() || level_it == entry.end() ||
                !level_it->is_number())
                throw std::invalid_argument(
                    "Every phase_noise_mask entry needs numeric offset_Hz and level_dBcPerHz.");
            const double offset = offset_it->get<double>();
            const double level = level_it->get<double>();
            if (!std::isfinite(offset) || !(offset > 0.0))
                throw std::invalid_argument(
                    "Every phase-noise offset must be positive and finite.");
            if (!std::isfinite(level))
                throw std::invalid_argument("Every phase-noise level must be finite.");
            profile.points.push_back({offset, level});
        }
        if (!profile.points.empty()) {
            std::string error;
            if (!profile.valid(&error))
                throw std::invalid_argument(error);
        }
    }
    double phase_noise_low = 1e3;
    double phase_noise_high = 1e6;
    const auto read_phase_bound = [&](const char *key, double &out) {
        const auto it = j.find(key);
        if (it == j.end())
            return;
        if (!it->is_number())
            throw std::invalid_argument(std::string(key) + " must be a number.");
        out = it->get<double>();
        if (!std::isfinite(out))
            throw std::invalid_argument(std::string(key) + " must be finite.");
    };
    read_phase_bound("phase_noise_low_Hz", phase_noise_low);
    read_phase_bound("phase_noise_high_Hz", phase_noise_high);
    if (!(phase_noise_low > 0.0) || !(phase_noise_high > phase_noise_low))
        throw std::invalid_argument(
            "The phase-noise integration band must start above zero and end above its start.");

    setLoFreq_Hz(number("lo_freq_Hz", 1e9));
    if (j.contains("conv_gain_dB") && j["conv_gain_dB"].is_number())
        setConversionGain_dB(j["conv_gain_dB"].get<double>());
    else if (j.contains("conversion_gain_dB") && j["conversion_gain_dB"].is_number())
        setConversionGain_dB(j["conversion_gain_dB"].get<double>());
    else
        setConversionGain_dB(-6.0);
    setNF_dB(number("nf_dB", 0.0));

    bool spur_mode = false;
    const auto spur_it = j.find("spur_mode");
    if (spur_it != j.end() && spur_it->is_boolean())
        spur_mode = spur_it->get<bool>();
    setSpurMode(spur_mode);
    const auto order_it = j.find("spur_order_limit");
    setSpurOrderLimit(order_it != j.end() && order_it->is_number()
                          ? static_cast<int>(std::lround(order_it->get<double>()))
                          : 3);
    setImageRejection_dB(number("image_rejection_dB", 0.0));

    int side = 0;
    const auto side_it = j.find("sideband");
    if (side_it != j.end()) {
        if (side_it->is_string()) {
            const std::string text = side_it->get<std::string>();
            side = (text == "High side" || text == "high" || text == "High") ? 1 : 0;
        } else if (side_it->is_number()) {
            side = side_it->get<double>() >= 0.5 ? 1 : 0;
        }
    }
    setSideband(side);

    setLoIfIsolation_dB(number("lo_if_isolation_dB", kNoIsolation_dB));
    setRfIfIsolation_dB(number("rf_if_isolation_dB", kNoIsolation_dB));
    setPhaseNoiseProfile(profile, phase_noise_low, phase_noise_high);
    m_dirty = true;
}

std::string MixerEngine::hoverSummary() const {
    std::string summary = "LO: " + std::to_string(m_lo_freq_Hz / 1e6) +
                          " MHz | Conv Gain: " + std::to_string(m_conv_gain_dB) +
                          " dB | NF: " + std::to_string(m_nf_dB) + " dB";
    if (m_spur_mode)
        summary += " | Spurs: order " + std::to_string(m_spur_order_limit);
    if (m_image_rejection_dB > 0.0)
        summary += " | IRR: " + std::to_string(m_image_rejection_dB) + " dB";
    if (hasPhaseNoiseProfile())
        summary += " | Phase noise: " + std::to_string(m_phase_noise_mask.points.size()) + " pts";
    return summary;
}
