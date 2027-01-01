#include "flow_metrics.h"
#include "band_power.h"
#include "flow_cascade_metrics.h"
#include "power_meter_engine.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

double nan() { return std::numeric_limits<double>::quiet_NaN(); }

// Total power in dBm — the same measurement the GUI power meter reports.
double totalPower_dBm(const Spectrum &spec) {
    const PowerMeasurement measurement = PowerMeterEngine{}.measure(&spec);
    return measurement.valid ? measurement.power_dBm : nan();
}

const Spectrum::Tone *strongestTone(const Spectrum &spec) {
    const Spectrum::Tone *best = nullptr;
    for (const auto &tone : spec.tones) {
        if (!std::isfinite(tone.freq_Hz) || !std::isfinite(tone.power_dBm) ||
            !std::isfinite(tone.phase_deg))
            return nullptr;
        if (!best || tone.power_dBm > best->power_dBm)
            best = &tone;
    }
    return best;
}

double peakPower_dBm(const Spectrum &spec) {
    const Spectrum::Tone *tone = strongestTone(spec);
    return tone ? tone->power_dBm : nan();
}

double peakFreq_Hz(const Spectrum &spec) {
    const Spectrum::Tone *tone = strongestTone(spec);
    return tone ? tone->freq_Hz : nan();
}

double toDbm(double watts) {
    if (watts == 0.0)
        return -std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(watts) + 30.0;
}

double integratedPower_dBm(const Spectrum &spec, const rf_power::Band &band) {
    const rf_power::BandPower power = rf_power::bandPower(spec, band);
    return power.valid ? toDbm(power.total_W) : nan();
}

double inBandNoise_dBm(const Spectrum &spec, const rf_power::Band &band) {
    const rf_power::BandPower power = rf_power::bandPower(spec, band);
    return power.valid ? toDbm(power.noise_W) : nan();
}

double peakToNoise_dB(const Spectrum &spec, const rf_power::Band &band) {
    const rf_power::BandPower power = rf_power::bandPower(spec, band);
    if (!power.valid || !power.has_tone)
        return nan();
    return toDbm(power.peak_tone_W) - toDbm(power.noise_W);
}

double snr_dB(const Spectrum &spec) {
    const Spectrum::Tone *tone = strongestTone(spec);
    if (!tone)
        return nan();
    const rf_power::BandPower power = rf_power::bandPower(spec, {});
    if (!power.valid)
        return nan();
    return tone->power_dBm - toDbm(power.noise_W);
}

double snrBandwidth_dB(const Spectrum &spec, double bandwidth_Hz) {
    const Spectrum::Tone *tone = strongestTone(spec);
    if (!tone || !std::isfinite(bandwidth_Hz) || !(bandwidth_Hz > 0.0))
        return nan();
    const double half_bandwidth_Hz = bandwidth_Hz / 2.0;
    const double band_start_Hz = tone->freq_Hz - half_bandwidth_Hz;
    const double band_stop_Hz = tone->freq_Hz + half_bandwidth_Hz;
    const rf_power::BandPower power =
        rf_power::bandPower(spec, rf_power::Band{true, band_start_Hz, band_stop_Hz});
    if (!power.valid || !power.has_tone || !std::isfinite(band_start_Hz) ||
        !std::isfinite(band_stop_Hz))
        return nan();

    // Noise samples are densities for their frequency cells, not point powers. A centered
    // bandwidth narrower than one cell (or between two cell centers) still overlaps those
    // cells, so integrate each density by its fractional overlap with the requested band.
    double noise_W = 0.0;
    if (!spec.noise_total_W.empty()) {
        const double bin_width = spec.frequencies[1] - spec.frequencies[0];
        const double half_bin_width = bin_width / 2.0;
        double covered_bandwidth_Hz = 0.0;
        for (size_t i = 0; i < spec.frequencies.size(); ++i) {
            const double bin_start_Hz = spec.frequencies[i] - half_bin_width;
            const double bin_stop_Hz = spec.frequencies[i] + half_bin_width;
            const double overlap_Hz = std::max(0.0, std::min(band_stop_Hz, bin_stop_Hz) -
                                                        std::max(band_start_Hz, bin_start_Hz));
            if (overlap_Hz == 0.0)
                continue;
            noise_W += spec.noise_total_W[i] * overlap_Hz;
            covered_bandwidth_Hz += overlap_Hz;
        }
        if (!(covered_bandwidth_Hz > 0.0) || !std::isfinite(noise_W))
            return nan();
        // Match the analyzer's effective RBW at sweep edges: normalize the available samples
        // to the requested bandwidth when part of the window lies outside the output grid.
        noise_W *= bandwidth_Hz / covered_bandwidth_Hz;
        if (!std::isfinite(noise_W))
            return nan();
    }
    return tone->power_dBm - toDbm(noise_W);
}

double integratedPower_whole_dBm(const Spectrum &spec) {
    return integratedPower_dBm(spec, rf_power::Band{});
}

double integratedPower_band_dBm(const Spectrum &spec, double start_Hz, double stop_Hz) {
    return integratedPower_dBm(spec, rf_power::Band{true, start_Hz, stop_Hz});
}

double inBandNoise_whole_dBm(const Spectrum &spec) {
    return inBandNoise_dBm(spec, rf_power::Band{});
}

double inBandNoise_band_dBm(const Spectrum &spec, double start_Hz, double stop_Hz) {
    return inBandNoise_dBm(spec, rf_power::Band{true, start_Hz, stop_Hz});
}

double peakToNoise_whole_dB(const Spectrum &spec) { return peakToNoise_dB(spec, rf_power::Band{}); }

double peakToNoise_band_dB(const Spectrum &spec, double start_Hz, double stop_Hz) {
    return peakToNoise_dB(spec, rf_power::Band{true, start_Hz, stop_Hz});
}

// noise_total_W is a per-Hz density (W/Hz) — PowerMeterEngine integrates it as
// density * bin_width — so the mean over the grid converts to dBm/Hz directly.
double noiseFloor_dBm_per_Hz(const Spectrum &spec) {
    if (!rf_power::validFrequencyGrid(spec.frequencies))
        return nan();
    if (!spec.noise_total_W.empty() && spec.noise_total_W.size() != spec.frequencies.size())
        return nan();

    double sum = 0.0;
    for (double density : spec.noise_total_W) {
        // Per-bin, not mean-based: PowerMeterEngine rejects any negative density, so a
        // mean test would let a negative bin cancel a positive one and disagree with
        // power_dBm about whether the input is measurable at all.
        if (!std::isfinite(density) || density < 0.0)
            return nan(); // malformed data
        sum += density;
        if (!std::isfinite(sum))
            return nan();
    }

    if (sum == 0.0)
        return -std::numeric_limits<double>::infinity(); // well-formed but silent
    const double mean_density = sum / static_cast<double>(spec.noise_total_W.size());
    if (!std::isfinite(mean_density))
        return nan();
    return 10.0 * (std::log10(mean_density) + 3.0); // W/Hz -> dBm/Hz
}

} // namespace

std::string validateMeasurementContext(const MetricDefinition &definition,
                                       const Measurement &measurement) {
    if (!measurement.settings.is_object() && !measurement.settings.is_null())
        return "'settings' must be an object";
    if (measurement.source_port < 0)
        return "'source_port' must not be negative";
    if (measurement.source_component < 0) {
        if (measurement.source_port != 0)
            return "'source_port' requires 'source_component'";
        if (definition.uses_source)
            return "metric '" + measurement.metric + "' requires 'source_component'";
    } else if (!definition.uses_source) {
        return "metric '" + measurement.metric + "' does not use 'source_component'";
    }
    const nlohmann::json settings =
        measurement.settings.is_null() ? nlohmann::json::object() : measurement.settings;
    if (!settings.empty() && !definition.validate)
        return "metric '" + measurement.metric + "' does not accept 'settings'";
    if (definition.validate) {
        std::string error = definition.validate(measurement);
        if (!error.empty())
            return error;
    }
    return {};
}

MetricRegistry &MetricRegistry::instance() {
    static MetricRegistry registry;
    return registry;
}

MetricRegistry::MetricRegistry() {
    m_defs.emplace("power_dBm", MetricDefinition{"dBm", totalPower_dBm});
    m_defs.emplace("peak_power_dBm", MetricDefinition{"dBm", peakPower_dBm});
    m_defs.emplace("peak_freq_Hz", MetricDefinition{"Hz", peakFreq_Hz});
    m_defs.emplace("noise_floor_dBm_per_Hz", MetricDefinition{"dBm/Hz", noiseFloor_dBm_per_Hz});
    m_defs.emplace("integrated_power_dBm",
                   MetricDefinition{"dBm", integratedPower_whole_dBm, integratedPower_band_dBm});
    m_defs.emplace("in_band_noise_dBm",
                   MetricDefinition{"dBm", inBandNoise_whole_dBm, inBandNoise_band_dBm});
    m_defs.emplace(
        "snr_dB", MetricDefinition{"dB", snr_dB, {}, [](const Spectrum &spec, double bandwidth_Hz) {
                                       return snrBandwidth_dB(spec, bandwidth_Hz);
                                   }});
    m_defs.emplace("peak_to_noise_dB",
                   MetricDefinition{"dB", peakToNoise_whole_dB, peakToNoise_band_dB});
    flow_cascade::registerMetrics(m_defs);
}

const MetricDefinition *MetricRegistry::find(const std::string &name) const {
    const auto it = m_defs.find(name);
    return it == m_defs.end() ? nullptr : &it->second;
}

std::vector<std::string> MetricRegistry::names() const {
    std::vector<std::string> out;
    out.reserve(m_defs.size());
    for (const auto &entry : m_defs)
        out.push_back(entry.first);
    std::sort(out.begin(), out.end());
    return out;
}
