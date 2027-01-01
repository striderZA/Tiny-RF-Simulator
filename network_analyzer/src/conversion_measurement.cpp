#include "network_analyzer_engine.h"

#include "group_delay.h"
#include "mixer_engine.h"
#include "sweep_response.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <optional>

namespace {

// Interpolation could hide holes in the mixer's noise deposition. Require an actual sample.
std::optional<double> coveredDensity(const Spectrum &spectrum, double frequency) {
    const auto it =
        std::lower_bound(spectrum.frequencies.begin(), spectrum.frequencies.end(), frequency);
    if (it == spectrum.frequencies.end() || *it != frequency)
        return std::nullopt;
    const auto i = static_cast<std::size_t>(it - spectrum.frequencies.begin());
    if (i >= spectrum.noise_total_W.size() ||
        (i < spectrum.out_of_band.size() && spectrum.out_of_band[i]))
        return std::nullopt;
    const double noise = spectrum.noise_total_W[i];
    return std::isfinite(noise) && noise >= 0.0 ? std::optional<double>{noise} : std::nullopt;
}

// Source bins that deposit noise at one target frequency through a mixer. Signed real grids use
// f - LO and f + LO; nonnegative real grids fold the difference product to |f - LO|.
std::vector<double> mixerInputPreimages(double output_Hz, double lo_Hz, bool signed_grid) {
    if (signed_grid)
        return {output_Hz + lo_Hz, output_Hz - lo_Hz};
    return {output_Hz + lo_Hz, std::abs(output_Hz - lo_Hz)};
}

} // namespace

IsolatedChainRunner::ConversionRun
IsolatedChainRunner::runConversion(const Spectrum &stimulus,
                                   const std::vector<ConversionStage> &stages) {
    if (stages.empty())
        return {"Single Conversion requires one mixer between Point A and B."};
    for (const auto &[clone, input_port] : m_stimulus_inputs)
        m_clones[clone]->node().inputs[input_port] = &stimulus;
    std::size_t stage_index = 0;
    for (std::size_t i = 1; i < m_clones.size(); ++i) {
        auto &clone = *m_clones[i];
        clone.update(0.0);
        if (stage_index >= stages.size() || stages[stage_index].mixer_index != i)
            continue;
        const auto &stage = stages[stage_index++];
        const Spectrum *input = clone.node().inputs.empty() ? nullptr : clone.node().inputs[0];
        if (!input)
            return {"No RF tone reached the mixer."};
        if (input->is_complex_baseband)
            return {"The mixer input is complex baseband."};
        auto &output = clone.node().outputs[0];
        // Mixer emits [difference, sum] for each input tone, in input order. Keep only
        // the requested product of the selected input-plane tone copies, not harmonics.
        std::size_t kept = 0;
        for (std::size_t j = 0; j < input->tones.size(); ++j) {
            const auto &rf = input->tones[j];
            if (rf.is_distortion || rf.freq_Hz != stage.input_Hz)
                continue;
            if (rf.out_of_band)
                return {"RF tone is outside characterized coverage."};
            const auto index = 2 * j + (stage.sum ? 1 : 0);
            if (index >= output.tones.size() || output.tones[index].freq_Hz != stage.output_Hz)
                return {"The mixer did not emit the selected product."};
            output.tones[kept++] = output.tones[index];
        }
        if (kept == 0)
            return {"No RF tone reached the mixer."};
        output.tones.resize(kept);
    }
    if (stage_index != stages.size())
        return {"A mixer stage was not reached."};
    const auto &output =
        m_clones.back()->node().outputs[static_cast<std::size_t>(m_point_b_output_port)];
    return output.is_complex_baseband ? ConversionRun{"No supported real IF output."}
                                      : ConversionRun{{}, &output};
}

std::optional<double>
IsolatedChainRunner::conversionNoiseDensity(const MeasurementChainPath &path,
                                            const Spectrum &stimulus,
                                            const std::vector<ConversionStage> &stages) const {
    if (stages.empty() || stimulus.frequencies.size() < 2)
        return std::nullopt;
    const bool signed_grid = stimulus.frequencies.front() < 0.0;
    // Trace every input-plane bin that can deposit noise at the final IF back through the
    // mixers, following the same planes as the forward conversion.
    std::vector<std::vector<double>> required(stages.size() + 1);
    required.back().push_back(stages.back().output_Hz);
    constexpr std::size_t kMaxRequiredSamples = 4096;
    for (std::size_t k = stages.size(); k-- > 0;) {
        auto &sources = required[k];
        for (double target : required[k + 1]) {
            for (double source : mixerInputPreimages(target, stages[k].lo_Hz, signed_grid))
                sources.push_back(source);
        }
        if (sources.size() > kMaxRequiredSamples)
            return std::nullopt;
        std::sort(sources.begin(), sources.end());
        sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
    }
    const auto covered_all = [&](const Spectrum &spectrum, const std::vector<double> &frequencies) {
        return std::all_of(frequencies.begin(), frequencies.end(), [&](double frequency) {
            return coveredDensity(spectrum, frequency).has_value();
        });
    };
    if (!covered_all(stimulus, required.front()))
        return std::nullopt;
    const auto plane_of_component = [&](std::size_t component_index) {
        return static_cast<std::size_t>(
            std::count_if(stages.begin(), stages.end(), [&](const ConversionStage &stage) {
                return stage.mixer_index <= component_index;
            }));
    };
    // Some stages forward density without forwarding its coverage flags. Check each used
    // output directly, including leaking switch branches whose noise reaches Point B.
    for (const auto &edge : path.edges) {
        if (edge.from == 0)
            continue;
        const std::size_t plane = plane_of_component(edge.from);
        if (plane >= required.size())
            return std::nullopt;
        const auto &output =
            m_clones[edge.from]->node().outputs[static_cast<std::size_t>(edge.output_port)];
        if (!covered_all(output, required[plane]))
            return std::nullopt;
    }
    return coveredDensity(
        m_clones.back()->node().outputs[static_cast<std::size_t>(m_point_b_output_port)],
        stages.back().output_Hz);
}

nlohmann::json NetworkAnalyzerEngine::conversionSettings() const {
    return {{"measurement_mode", m_measurement_mode == MeasurementMode::SingleConversion
                                     ? "single_conversion"
                                     : "same_plane"},
            {"conversion_product",
             m_conversion_product == ConversionProduct::Sum ? "sum" : "difference"}};
}

void NetworkAnalyzerEngine::restoreConversionSettings(const nlohmann::json &settings) {
    const auto matches = [&](const char *key, const char *value) {
        const auto it = settings.find(key);
        return it != settings.end() && *it == value;
    };
    setMeasurementMode(matches("measurement_mode", "single_conversion")
                           ? MeasurementMode::SingleConversion
                           : MeasurementMode::SamePlane);
    setConversionProduct(matches("conversion_product", "sum") ? ConversionProduct::Sum
                                                              : ConversionProduct::Difference);
}

void NetworkAnalyzerEngine::clearConversionResult() {
    m_converted_freqs.clear();
    m_conversion_gain_issues.clear();
    m_conversion_noise_issues.clear();
    m_conversion_path_issue = {};
}

std::string_view NetworkAnalyzerEngine::conversionGainIssue(std::size_t i) const {
    return i < m_conversion_gain_issues.size() ? m_conversion_gain_issues[i]
                                               : m_conversion_path_issue;
}

std::string_view NetworkAnalyzerEngine::conversionNoiseIssue(std::size_t i) const {
    return i < m_conversion_noise_issues.size() ? m_conversion_noise_issues[i]
                                                : m_conversion_path_issue;
}

void NetworkAnalyzerEngine::computeConversion(const MeasurementChainPath &path,
                                              const Spectrum &source_grid) {
    struct MixerStage {
        std::size_t component_index = 0;
        const MixerEngine *mixer = nullptr;
    };
    std::vector<MixerStage> mixers;
    for (std::size_t i = 1; i < path.components.size(); ++i) {
        if (const auto *stage = dynamic_cast<const MixerEngine *>(path.components[i]))
            mixers.push_back({i, stage});
    }
    if (mixers.empty()) {
        m_conversion_path_issue = "Single Conversion requires one mixer between Point A and B.";
        return;
    }

    // Every path from A to B must cross the same mixers in series: a branch that bypasses a
    // mixer reaches Point B on a different frequency plane and cannot be summed here.
    std::vector<std::vector<std::size_t>> next(path.components.size());
    for (const auto &edge : path.edges)
        next[edge.from].push_back(edge.to);
    for (const auto &mixer_stage : mixers) {
        std::vector<bool> reached(path.components.size(), false);
        reached[0] = true;
        for (std::size_t from = 0; from < path.components.size(); ++from) {
            if (!reached[from])
                continue;
            for (std::size_t to : next[from])
                if (to != mixer_stage.component_index)
                    reached[to] = true;
        }
        if (reached.back()) {
            m_conversion_path_issue = "A branch bypasses the selected mixer.";
            return;
        }
    }
    if (source_grid.is_complex_baseband) {
        m_conversion_path_issue = "Single Conversion requires a real RF input.";
        return;
    }
    for (const auto &mixer_stage : mixers) {
        const double lo = mixer_stage.mixer->loFreq_Hz();
        if (!std::isfinite(lo) || lo < 0.0) {
            m_conversion_path_issue = "The mixer LO must be finite and nonnegative.";
            return;
        }
    }
    IsolatedChainRunner runner(m_host);
    if (!runner.prepare(path)) {
        m_conversion_path_issue = "Could not prepare the isolated chain.";
        return;
    }

    Spectrum stimulus;
    stimulus.frequencies = source_grid.frequencies;
    stimulus.noise_W.assign(stimulus.frequencies.size(), k * T);
    stimulus.computeTotalNoise();
    stimulus.tones.resize(1);
    const bool sum = m_conversion_product == ConversionProduct::Sum;
    const auto n = m_stimulus_freqs.size();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    m_converted_freqs.assign(n, nan);
    m_conversion_gain_issues.resize(n);
    m_conversion_noise_issues.resize(n);
    std::vector<double> response_phase(n, nan);
    // A difference mixer conjugates its selected product below its LO, leaves it unconjugated
    // above, and has no defined converted-frequency slope at the LO itself. Group delay is
    // differentiated only within a contiguous run on one side of every difference LO, so a
    // fold at a sweep edge cannot leak its phase flip into the neighbouring stencil.
    std::vector<bool> fold_point(n, false);
    std::vector<std::vector<bool>> difference_sides(n);
    std::vector<IsolatedChainRunner::ConversionStage> stages(mixers.size());
    for (std::size_t i = 0; i < n; ++i) {
        const double rf = m_stimulus_freqs[i];
        auto &gain_issue = m_conversion_gain_issues[i];
        auto &noise_issue = m_conversion_noise_issues[i];
        noise_issue = "Requires a valid converted gain.";
        if (!std::isfinite(rf) || rf < 0.0) {
            gain_issue = "Use a finite, nonnegative RF frequency.";
            continue;
        }
        double frequency = rf;
        bool coincident = false;
        bool finite = true;
        for (std::size_t k = 0; k < mixers.size(); ++k) {
            const double lo = mixers[k].mixer->loFreq_Hz();
            const double lower = std::abs(frequency - lo);
            const double upper = frequency + lo;
            if (!std::isfinite(lower) || !std::isfinite(upper)) {
                finite = false;
                break;
            }
            if (lower == upper)
                coincident = true;
            const double output = sum ? upper : lower;
            stages[k].mixer_index = mixers[k].component_index;
            stages[k].sum = sum;
            stages[k].lo_Hz = lo;
            stages[k].input_Hz = frequency;
            stages[k].output_Hz = output;
            frequency = output;
        }
        if (!finite) {
            gain_issue = "Use a finite, nonnegative RF frequency.";
            continue;
        }
        difference_sides[i].reserve(mixers.size());
        for (const auto &stage : stages) {
            if (stage.sum)
                continue;
            if (stage.input_Hz == stage.lo_Hz)
                fold_point[i] = true;
            difference_sides[i].push_back(stage.input_Hz < stage.lo_Hz);
        }
        const double output_Hz = frequency;
        m_converted_freqs[i] = output_Hz;
        if (coincident) {
            gain_issue = "The two mixer products coincide.";
            continue;
        }
        stimulus.tones.front() = {rf, m_stimulus_power_dBm, 0.0};
        stimulus.bumpGeneration();
        const auto run = runner.runConversion(stimulus, stages);
        if (!run.output) {
            gain_issue = run.issue;
            continue;
        }
        const auto &tones = run.output->tones;
        const auto at_if = [output_Hz](const auto &tone) {
            return !tone.is_distortion && tone.freq_Hz == output_Hz;
        };
        const auto tone = std::find_if(tones.begin(), tones.end(), at_if);
        if (tone == tones.end()) {
            gain_issue = "No selected tone at Point B.";
            continue;
        }
        // Every retained IF copy originates from the one stimulus and selected product.
        // Sum complex amplitudes relative to stimulus, never powers or the first branch alone.
        std::complex<double> phasor{};
        double amplitudes = 0.0;
        for (auto it = tone; it != tones.end(); ++it) {
            if (!at_if(*it))
                continue;
            if (it->out_of_band) {
                gain_issue = "Selected IF tone is outside characterized coverage.";
                break;
            }
            const double amplitude = std::pow(10.0, (it->power_dBm - m_stimulus_power_dBm) / 20.0);
            const double phase = it->phase_deg * std::numbers::pi / 180.0;
            phasor += amplitude * std::complex<double>{std::cos(phase), std::sin(phase)};
            amplitudes += amplitude;
        }
        if (!gain_issue.empty())
            continue;
        const double resultant = std::abs(phasor);
        if (resultant <= kCoherentCancelRelTol * amplitudes) {
            gain_issue = "Selected IF tone cancels at Point B.";
            continue;
        }
        const double gain = 20.0 * std::log10(resultant);
        if (!std::isfinite(gain) || gain < -100.0) {
            gain_issue = "Converted gain is unavailable or below -100 dB.";
            continue;
        }
        m_gain_dB[i] = gain;
        response_phase[i] = std::atan2(phasor.imag(), phasor.real()) * 180.0 / std::numbers::pi;
        if (m_noise_figure_mode == NoiseFigureMode::YFactor) {
            noise_issue = "Y-factor is unavailable: the hot source also heats the mixer image.";
            continue;
        }
        const auto noise = runner.conversionNoiseDensity(path, stimulus, stages);
        if (!noise) {
            noise_issue = "IF or mixer input/image noise lacks a covered sample along the path.";
            continue;
        }
        m_nf_dB[i] = sweepNoiseFigure_dB(*noise, gain);
        noise_issue = std::isfinite(m_nf_dB[i]) ? "" : "IF noise does not yield a finite NF.";
    }

    // Converted group delay is the derivative of the coherent response phase against the
    // converted output frequency. Each contiguous run on one side of every difference LO is
    // differentiated on its own, with a point at the LO left NaN.
    m_group_delay_s.assign(n, nan);
    std::size_t segment_begin = 0;
    while (segment_begin < n) {
        if (fold_point[segment_begin]) {
            ++segment_begin;
            continue;
        }
        std::size_t segment_end = segment_begin + 1;
        while (segment_end < n && !fold_point[segment_end] &&
               difference_sides[segment_end] == difference_sides[segment_begin])
            ++segment_end;
        if (segment_end - segment_begin >= 2) {
            const std::vector<double> freqs(m_converted_freqs.begin() + segment_begin,
                                            m_converted_freqs.begin() + segment_end);
            const std::vector<double> phases(response_phase.begin() + segment_begin,
                                             response_phase.begin() + segment_end);
            const std::vector<double> delays = rf_dsp::groupDelaySeconds(freqs, phases);
            std::copy(delays.begin(), delays.end(),
                      m_group_delay_s.begin() + static_cast<std::ptrdiff_t>(segment_begin));
        }
        segment_begin = segment_end;
    }
}
