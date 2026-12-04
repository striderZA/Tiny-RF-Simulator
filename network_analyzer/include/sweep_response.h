#pragma once

#include "spectrum.h"

#include <optional>
#include <vector>

// Sweep helpers shared by the Network Analyzer and the RF budget: one grid, one stimulus, and one
// per-point tone and bin lookup. Each caller applies its own gain and noise rules.

// f_i = std::lerp(start_Hz, stop_Hz, i / (points - 1)); one point gives {start_Hz}; points <= 0
// gives an empty grid.
std::vector<double> linearSweepFrequencies(double start_Hz, double stop_Hz, int points);

// One tone per frequency at power_dBm and phase 0, and one thermal bin per frequency at
// noise_temperature_K with no added noise (default 290 K, i.e. kT). The stimulus is real, with
// fs 0.
Spectrum sweepStimulus(const std::vector<double> &frequencies_Hz, double power_dBm,
                       double noise_temperature_K = T);

struct SweepPointResponse {
    std::optional<double> tone_dBm;       // lowest-index tone within 1 Hz of the frequency
    std::optional<double> tone_phase_deg; // that tone's phase
    bool tone_out_of_band = false;        // that tone carries a held edge value
    std::optional<double> noise_total_W;  // lowest-index bin within 1 Hz of the frequency
    bool noise_out_of_band = false;       // that bin carries a held edge value
};

// One entry per frequency, in order.
std::vector<SweepPointResponse> readSweepResponse(const std::vector<double> &frequencies_Hz,
                                                  const Spectrum &response);

// 10*log10((noise_total_W / dbToLinear(gain_dB)) / (k*T)); NaN when that ratio is not positive.
double sweepNoiseFigure_dB(double noise_total_W, double gain_dB);

// Excess noise ratio of a source at noise_temperature_K over the 290 K reference:
// 10*log10(noise_temperature_K / T - 1). At or below T there is no excess noise, so it is -inf.
double noiseTemperatureEnrDb(double noise_temperature_K);

// Y-factor noise figure of a two-port measured with a source switched between a cold 290 K
// termination and a hot one of excess ratio enr_dB: ENR - 10*log10(Y - 1), Y = hot/cold.
// NaN when either power is not a positive finite value, when Y <= 1, or when ENR <= 0.
double yFactorNoiseFigure_dB(double noise_hot_W, double noise_cold_W, double enr_dB);
