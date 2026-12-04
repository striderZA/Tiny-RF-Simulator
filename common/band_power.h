#pragma once
#include "spectrum.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

// Shared true band power of a Spectrum: coherent tone groups plus integrated noise density.
// The analyzer's channel-power/ACLR and occupied-bandwidth measurements and the test-flow
// band metrics all use this path, so a band reading does not depend on the display's
// RBW/VBW normalization (an RBW-normalized trace has already scaled each noise bin to its
// ENBW, and summing those bins over a band overcounts by ENBW/bin width).
namespace rf_power {

// Inclusive band; `has == false` means the whole frequency grid.
struct Band {
    bool has = false;
    double start_Hz = 0.0;
    double stop_Hz = 0.0;

    bool contains(double frequency_Hz) const {
        return !has || (frequency_Hz >= start_Hz && frequency_Hz <= stop_Hz);
    }
};

struct BandPower {
    // Why a reading is invalid; `valid` is (error == None). Consumers that report a reason
    // (the Power Meter) map these; consumers that only need a value ignore them.
    enum class Error { None, InvalidGrid, InvalidNoise, InvalidTone };

    bool valid = false; // false for malformed spectrum data
    Error error = Error::None;
    double tone_W = 0.0;      // sum of coherent tone groups inside the band
    double noise_W = 0.0;     // integrated noise density inside the band
    double total_W = 0.0;     // tone_W + noise_W
    double peak_tone_W = 0.0; // strongest single coherent tone group inside the band
    bool has_tone = false;    // at least one coherent tone group lies inside the band
};

namespace detail {

inline bool nearlyEqual(double left, double right) {
    constexpr double kFrequencyTolerance = 1e-12;
    const double scale = std::max({1.0, std::abs(left), std::abs(right)});
    return std::abs(left - right) <= kFrequencyTolerance * scale;
}

inline bool finiteTones(const std::vector<Spectrum::Tone> &tones) {
    for (const auto &tone : tones) {
        if (!std::isfinite(tone.freq_Hz) || !std::isfinite(tone.power_dBm) ||
            !std::isfinite(tone.phase_deg))
            return false;
    }
    return true;
}

} // namespace detail

// True for a finite, strictly ascending, uniform grid with at least two bins.
inline bool validFrequencyGrid(const std::vector<double> &frequencies) {
    if (frequencies.size() < 2)
        return false;
    const double bin_width = frequencies[1] - frequencies[0];
    if (!std::isfinite(bin_width) || bin_width <= 0.0)
        return false;
    for (size_t i = 0; i < frequencies.size(); ++i) {
        if (!std::isfinite(frequencies[i]) || (i > 0 && frequencies[i] <= frequencies[i - 1]))
            return false;
        if (i > 1 && !detail::nearlyEqual(frequencies[i] - frequencies[i - 1], bin_width))
            return false;
    }
    return true;
}

// True power (W) of one spectrum inside `band`, from its stored tones and noise density:
// tones via coherentToneWatts() and noise as noise_total_W[i] * bin_width. A malformed
// grid, mismatched noise array, negative/non-finite density, or non-finite tone makes the
// result invalid; a well-formed but silent spectrum is valid with zero power.
inline BandPower bandPower(const Spectrum &spec, const Band &band) {
    BandPower power;
    if (!validFrequencyGrid(spec.frequencies)) {
        power.error = BandPower::Error::InvalidGrid;
        return power;
    }
    if (!detail::finiteTones(spec.tones)) {
        power.error = BandPower::Error::InvalidTone;
        return power;
    }

    const double bin_width = spec.frequencies[1] - spec.frequencies[0];

    for (const auto &[frequency_Hz, watts] : coherentToneWatts(spec.tones)) {
        if (!band.contains(frequency_Hz))
            continue;
        power.has_tone = true;
        power.tone_W += watts;
        power.peak_tone_W = std::max(power.peak_tone_W, watts);
        if (!std::isfinite(power.tone_W) || !std::isfinite(power.peak_tone_W)) {
            power.error = BandPower::Error::InvalidTone;
            return power;
        }
    }

    if (!spec.noise_total_W.empty() && spec.noise_total_W.size() != spec.frequencies.size()) {
        power.error = BandPower::Error::InvalidNoise;
        return power;
    }

    for (size_t i = 0; i < spec.noise_total_W.size(); ++i) {
        const double density = spec.noise_total_W[i];
        if (!std::isfinite(density) || density < 0.0) {
            power.error = BandPower::Error::InvalidNoise;
            return power;
        }
        if (!band.contains(spec.frequencies[i]))
            continue;
        power.noise_W += density * bin_width;
        if (!std::isfinite(power.noise_W)) {
            power.error = BandPower::Error::InvalidNoise;
            return power;
        }
    }

    power.total_W = power.tone_W + power.noise_W;
    if (!std::isfinite(power.total_W)) {
        power.error = BandPower::Error::InvalidNoise;
        return power;
    }
    power.valid = true;
    return power;
}

} // namespace rf_power
