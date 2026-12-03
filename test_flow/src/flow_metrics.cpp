#include "flow_metrics.h"
#include "power_meter_engine.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr double kFrequencyTolerance = 1e-12;

double nan() { return std::numeric_limits<double>::quiet_NaN(); }

bool nearlyEqual(double left, double right) {
    const double scale = std::max({1.0, std::abs(left), std::abs(right)});
    return std::abs(left - right) <= kFrequencyTolerance * scale;
}

bool validFrequencyGrid(const std::vector<double> &frequencies) {
    if (frequencies.size() < 2)
        return false;
    const double bin_width = frequencies[1] - frequencies[0];
    if (!std::isfinite(bin_width) || bin_width <= 0.0)
        return false;
    for (size_t i = 0; i < frequencies.size(); ++i) {
        if (!std::isfinite(frequencies[i]) || (i > 0 && frequencies[i] <= frequencies[i - 1]))
            return false;
        if (i > 1 && !nearlyEqual(frequencies[i] - frequencies[i - 1], bin_width))
            return false;
    }
    return true;
}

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

// Inclusive band for the band-aware metrics; absent means the whole grid.
struct BandRange {
    bool has = false;
    double start_Hz = 0.0;
    double stop_Hz = 0.0;

    bool contains(double frequency_Hz) const {
        return !has || (frequency_Hz >= start_Hz && frequency_Hz <= stop_Hz);
    }
};

bool finiteTones(const Spectrum &spec) {
    for (const auto &tone : spec.tones) {
        if (!std::isfinite(tone.freq_Hz) || !std::isfinite(tone.power_dBm) ||
            !std::isfinite(tone.phase_deg))
            return false;
    }
    return true;
}

double toDbm(double watts) {
    if (watts == 0.0)
        return -std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(watts) + 30.0;
}

// Total noise power (W) over the bin centres inside `band`. A spectrum with no
// noise array is silent (0 W); malformed noise or a non-uniform grid is not
// computable (NaN).
double noiseWatts(const Spectrum &spec, const BandRange &band) {
    if (spec.noise_total_W.empty())
        return 0.0;
    if (!validFrequencyGrid(spec.frequencies))
        return nan();
    if (spec.noise_total_W.size() != spec.frequencies.size())
        return nan();
    const double bin_width = spec.frequencies[1] - spec.frequencies[0];
    double sum = 0.0;
    for (size_t i = 0; i < spec.noise_total_W.size(); ++i) {
        const double density = spec.noise_total_W[i];
        if (!std::isfinite(density) || density < 0.0)
            return nan();
        if (!band.contains(spec.frequencies[i]))
            continue;
        sum += density * bin_width;
        if (!std::isfinite(sum))
            return nan();
    }
    return sum;
}

// Coherent tone groups (W) whose frequency lies inside `band`. Returns false for
// malformed tone data.
bool toneGroupWatts(const Spectrum &spec, const BandRange &band,
                    std::vector<std::pair<double, double>> *out) {
    if (!finiteTones(spec))
        return false;
    out->clear();
    for (const auto &group : coherentToneWatts(spec.tones)) {
        if (band.contains(group.first))
            out->push_back(group);
    }
    return true;
}

double tonePowerWatts(const std::vector<std::pair<double, double>> &groups) {
    double sum = 0.0;
    for (const auto &group : groups) {
        sum += group.second;
        if (!std::isfinite(sum))
            return nan();
    }
    return sum;
}

double integratedPower_dBm(const Spectrum &spec, const BandRange &band) {
    std::vector<std::pair<double, double>> groups;
    if (!toneGroupWatts(spec, band, &groups))
        return nan();
    double watts = tonePowerWatts(groups);
    if (std::isnan(watts))
        return nan();
    const double noise = noiseWatts(spec, band);
    if (std::isnan(noise))
        return nan();
    watts += noise;
    if (!std::isfinite(watts))
        return nan();
    return toDbm(watts);
}

double inBandNoise_dBm(const Spectrum &spec, const BandRange &band) {
    const double noise = noiseWatts(spec, band);
    return std::isnan(noise) ? nan() : toDbm(noise);
}

double peakToNoise_dB(const Spectrum &spec, const BandRange &band) {
    std::vector<std::pair<double, double>> groups;
    if (!toneGroupWatts(spec, band, &groups) || groups.empty())
        return nan();
    double peak_watts = 0.0;
    for (const auto &group : groups)
        peak_watts = std::max(peak_watts, group.second);
    const double noise = noiseWatts(spec, band);
    if (std::isnan(noise))
        return nan();
    return toDbm(peak_watts) - toDbm(noise);
}

double snr_dB(const Spectrum &spec) {
    const Spectrum::Tone *tone = strongestTone(spec);
    if (!tone)
        return nan();
    const double noise = noiseWatts(spec, BandRange{});
    if (std::isnan(noise))
        return nan();
    return tone->power_dBm - toDbm(noise);
}

double integratedPower_whole_dBm(const Spectrum &spec) {
    return integratedPower_dBm(spec, BandRange{});
}

double integratedPower_band_dBm(const Spectrum &spec, double start_Hz, double stop_Hz) {
    return integratedPower_dBm(spec, BandRange{true, start_Hz, stop_Hz});
}

double inBandNoise_whole_dBm(const Spectrum &spec) { return inBandNoise_dBm(spec, BandRange{}); }

double inBandNoise_band_dBm(const Spectrum &spec, double start_Hz, double stop_Hz) {
    return inBandNoise_dBm(spec, BandRange{true, start_Hz, stop_Hz});
}

double peakToNoise_whole_dB(const Spectrum &spec) { return peakToNoise_dB(spec, BandRange{}); }

double peakToNoise_band_dB(const Spectrum &spec, double start_Hz, double stop_Hz) {
    return peakToNoise_dB(spec, BandRange{true, start_Hz, stop_Hz});
}

// noise_total_W is a per-Hz density (W/Hz) — PowerMeterEngine integrates it as
// density * bin_width — so the mean over the grid converts to dBm/Hz directly.
double noiseFloor_dBm_per_Hz(const Spectrum &spec) {
    if (!validFrequencyGrid(spec.frequencies))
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
    m_defs.emplace("snr_dB", MetricDefinition{"dB", snr_dB});
    m_defs.emplace("peak_to_noise_dB",
                   MetricDefinition{"dB", peakToNoise_whole_dB, peakToNoise_band_dB});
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
