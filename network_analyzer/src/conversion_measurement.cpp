#include "network_analyzer_engine.h"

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

} // namespace

IsolatedChainRunner::ConversionRun IsolatedChainRunner::runConversion(const Spectrum &stimulus,
                                                                      std::size_t mixer_index,
                                                                      bool sum, double if_Hz) {
    for (const auto &[clone, input_port] : m_stimulus_inputs)
        m_clones[clone]->node().inputs[input_port] = &stimulus;
    for (std::size_t i = 1; i < m_clones.size(); ++i) {
        auto &clone = *m_clones[i];
        clone.update(0.0);
        if (i != mixer_index)
            continue;
        const Spectrum &input = *clone.node().inputs[0];
        if (input.is_complex_baseband)
            return {"The mixer input is complex baseband."};
        const double rf_Hz = stimulus.tones.front().freq_Hz;
        auto &output = clone.node().outputs[0];
        // Mixer emits [difference, sum] for each input tone, in input order. Keep only
        // the requested product of each copy of the stimulus, not converted harmonics.
        std::size_t kept = 0;
        for (std::size_t j = 0; j < input.tones.size(); ++j) {
            const auto &rf = input.tones[j];
            if (rf.is_distortion || rf.freq_Hz != rf_Hz)
                continue;
            if (rf.out_of_band)
                return {"RF tone is outside characterized coverage."};
            const auto index = 2 * j + (sum ? 1 : 0);
            if (index >= output.tones.size() || output.tones[index].freq_Hz != if_Hz)
                return {"The mixer did not emit the selected product."};
            output.tones[kept++] = output.tones[index];
        }
        if (kept == 0)
            return {"No RF tone reached the mixer."};
        output.tones.resize(kept);
    }
    const auto &output =
        m_clones.back()->node().outputs[static_cast<std::size_t>(m_point_b_output_port)];
    return output.is_complex_baseband ? ConversionRun{"No supported real IF output."}
                                      : ConversionRun{{}, &output};
}

std::optional<double> IsolatedChainRunner::conversionNoiseDensity(const MeasurementChainPath &path,
                                                                  const Spectrum &stimulus,
                                                                  std::size_t mixer_index,
                                                                  double lo_Hz,
                                                                  double if_Hz) const {
    const auto rf_covered = [&](const Spectrum &spectrum) {
        // On a signed grid the mixer deposits f ± LO; on a nonnegative grid it folds
        // the difference product. These are the two source bins that feed the positive IF.
        return spectrum.frequencies.size() >= 2 && coveredDensity(spectrum, if_Hz + lo_Hz) &&
               coveredDensity(spectrum, spectrum.frequencies.front() < 0.0
                                            ? if_Hz - lo_Hz
                                            : std::abs(if_Hz - lo_Hz));
    };
    if (!rf_covered(stimulus))
        return std::nullopt;
    // Some stages forward density without forwarding its coverage flags. Check each used
    // output directly, including leaking switch branches whose noise reaches Point B.
    for (const auto &edge : path.edges) {
        if (edge.from == 0)
            continue;
        const auto &output =
            m_clones[edge.from]->node().outputs[static_cast<std::size_t>(edge.output_port)];
        if (edge.from < mixer_index ? !rf_covered(output) : !coveredDensity(output, if_Hz))
            return std::nullopt;
    }
    return coveredDensity(
        m_clones.back()->node().outputs[static_cast<std::size_t>(m_point_b_output_port)], if_Hz);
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
    std::size_t mixer_index = 0;
    const MixerEngine *mixer = nullptr;
    for (std::size_t i = 1; i < path.components.size(); ++i) {
        if (const auto *stage = dynamic_cast<const MixerEngine *>(path.components[i])) {
            if (mixer) {
                m_conversion_path_issue = "The measurement path contains more than one mixer.";
                return;
            }
            mixer = stage;
            mixer_index = i;
        }
    }
    if (!mixer) {
        m_conversion_path_issue = "Single Conversion requires one mixer between Point A and B.";
        return;
    }
    std::vector<bool> bypass(path.components.size());
    bypass[0] = true;
    for (const auto &edge : path.edges)
        if (edge.to != mixer_index && bypass[edge.from])
            bypass[edge.to] = true;
    if (bypass.back() || source_grid.is_complex_baseband) {
        m_conversion_path_issue = bypass.back() ? "A branch bypasses the selected mixer."
                                                : "Single Conversion requires a real RF input.";
        return;
    }
    const double lo = mixer->loFreq_Hz();
    if (!std::isfinite(lo) || lo < 0.0) {
        m_conversion_path_issue = "The mixer LO must be finite and nonnegative.";
        return;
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
    m_converted_freqs.assign(n, std::numeric_limits<double>::quiet_NaN());
    m_conversion_gain_issues.resize(n);
    m_conversion_noise_issues.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double rf = m_stimulus_freqs[i];
        const double lower = std::abs(rf - lo);
        const double upper = rf + lo;
        auto &gain_issue = m_conversion_gain_issues[i];
        auto &noise_issue = m_conversion_noise_issues[i];
        noise_issue = "Requires a valid converted gain.";
        if (!std::isfinite(upper) || rf < 0.0) {
            gain_issue = "Use a finite, nonnegative RF frequency.";
            continue;
        }
        const double output_Hz = sum ? upper : lower;
        m_converted_freqs[i] = output_Hz;
        if (lower == upper) {
            gain_issue = "The two mixer products coincide.";
            continue;
        }
        stimulus.tones.front() = {rf, m_stimulus_power_dBm, 0.0};
        stimulus.bumpGeneration();
        const auto run = runner.runConversion(stimulus, mixer_index, sum, output_Hz);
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
        if (m_noise_figure_mode == NoiseFigureMode::YFactor) {
            noise_issue = "Y-factor is unavailable: the hot source also heats the mixer image.";
            continue;
        }
        const auto noise =
            runner.conversionNoiseDensity(path, stimulus, mixer_index, lo, output_Hz);
        if (!noise) {
            noise_issue = "IF or mixer input/image noise lacks a covered sample along the path.";
            continue;
        }
        m_nf_dB[i] = sweepNoiseFigure_dB(*noise, gain);
        noise_issue = std::isfinite(m_nf_dB[i]) ? "" : "IF noise does not yield a finite NF.";
    }
}
