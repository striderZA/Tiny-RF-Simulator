#pragma once

#include <string>
#include <vector>

// UI-free phase-noise calculator. A mask is a piecewise log-linear single-sideband (SSB)
// phase-noise profile L(f) in dBc/Hz at offsets from the carrier. The module integrates the
// mask to an RMS phase error and jitter, turns that into a phase-noise-limited SNR, and
// integrates the noise a list of blockers converts into a channel through reciprocal mixing.
//
// Conventions:
// - L(f) is single-sideband; both sidebands give `2 * integral(L)`, one blocker uses one side.
// - Spot noise interpolates linearly in dB against log(offset) between mask points and holds
//   the nearest endpoint outside the mask.
// - The integral extends the mask endpoints flat outside its offset range.
namespace phase_noise {

struct MaskPoint {
    double offset_Hz = 1.0;
    double level_dBcPerHz = -100.0;
};

struct Mask {
    std::vector<MaskPoint> points;

    // True when every point has a finite level and a positive, unique offset.
    bool valid(std::string *error = nullptr) const;
};

// L(f) at one offset, in dBc/Hz. Points may be unsorted.
double spotNoise_dBcPerHz(const Mask &mask, double offset_Hz);

// Integral of the SSB mask over [low_Hz, high_Hz], as a dBc power ratio.
double integratedNoisePower_dBc(const Mask &mask, double low_Hz, double high_Hz);

// Double-sideband mean-square phase error in radians^2: 2 * integral(L).
double integratedPhaseRad2(const Mask &mask, double low_Hz, double high_Hz);
double integratedPhaseDegrees(const Mask &mask, double low_Hz, double high_Hz);

// RMS timing jitter from the integrated phase error: sqrt(2 * integral(L)) / (2*pi*carrier).
double integratedJitter_s(const Mask &mask, double low_Hz, double high_Hz, double carrier_Hz);

// Carrier-to-phase-noise ratio over the band: -10 * log10(2 * integral(L)).
double phaseNoiseLimitedSnr_dB(const Mask &mask, double low_Hz, double high_Hz);

// Aperture-jitter SNR limit; a non-positive input or jitter has no limit (+infinity).
double jitterLimitedSnr_dB(double input_Hz, double rms_jitter_s);

} // namespace phase_noise
