#pragma once

#include "phase_noise.h"

#include <limits>
#include <string>
#include <vector>

namespace phase_noise {

// One blocker at `offset_Hz` from the wanted channel, at `level_dBm`.
struct Blocker {
    double offset_Hz = 1.0;
    double level_dBm = -100.0;
};

struct ReciprocalMixingContribution {
    double offset_Hz = 0.0;
    double level_dBm = 0.0;
    double phase_noise_dBcPerHz = 0.0;
    double noise_dBm = 0.0;
};

struct ReciprocalMixingResult {
    // False when the blocker list is empty; `noise_dBm` is then NaN, not zero.
    bool has_blockers = false;
    double noise_dBm = std::numeric_limits<double>::quiet_NaN();
    std::vector<ReciprocalMixingContribution> contributions;
};

// Noise a blocker list converts into a channel of `channel_bandwidth_Hz` through the SSB mask:
// each blocker contributes `level + L(offset) + 10*log10(B)`, and the contributions add in
// linear power. A non-positive channel bandwidth yields no contribution.
ReciprocalMixingResult reciprocalMixing(const Mask &mask, const std::vector<Blocker> &blockers,
                                        double channel_bandwidth_Hz);

// Everything the panel evaluates. The carrier sets the jitter seconds; the channel bandwidth
// sets the reciprocal-mixing bandwidth. The integration band and spot offset are explicit.
struct PhaseNoiseInputs {
    Mask mask;
    std::vector<Blocker> blockers;
    double carrier_Hz = 1e9;
    double channel_bandwidth_Hz = 1e6;
    double integration_low_Hz = 1e3;
    double integration_high_Hz = 1e6;
    double spot_offset_Hz = 1e6;
};

// A realistic starting mask and bands for the panel.
PhaseNoiseInputs defaultPhaseNoiseInputs();

struct PhaseNoiseResult {
    bool valid = false;
    std::string error;
    double carrier_Hz = 0.0;
    double channel_bandwidth_Hz = 0.0;
    double spot_dBcPerHz = 0.0;
    double integrated_noise_dBc = 0.0;
    double integrated_phase_deg = 0.0;
    double jitter_s = 0.0;
    double snr_dB = 0.0;
    ReciprocalMixingResult reciprocal;
};

PhaseNoiseResult evaluate(const PhaseNoiseInputs &inputs);

} // namespace phase_noise
