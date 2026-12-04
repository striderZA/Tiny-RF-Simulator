#include "phase_noise_mixing.h"

#include <cmath>
#include <limits>

namespace phase_noise {
namespace {

double linearFromDb(double dB) { return std::pow(10.0, dB / 10.0); }

} // namespace

ReciprocalMixingResult reciprocalMixing(const Mask &mask, const std::vector<Blocker> &blockers,
                                        double channel_bandwidth_Hz) {
    ReciprocalMixingResult result;
    if (blockers.empty() || !(channel_bandwidth_Hz > 0.0) || !std::isfinite(channel_bandwidth_Hz))
        return result;

    double total_linear = 0.0;
    for (const auto &blocker : blockers) {
        if (!(blocker.offset_Hz > 0.0) || !std::isfinite(blocker.offset_Hz) ||
            !std::isfinite(blocker.level_dBm))
            continue;
        ReciprocalMixingContribution contribution;
        contribution.offset_Hz = blocker.offset_Hz;
        contribution.level_dBm = blocker.level_dBm;
        contribution.phase_noise_dBcPerHz = spotNoise_dBcPerHz(mask, blocker.offset_Hz);
        contribution.noise_dBm = blocker.level_dBm + contribution.phase_noise_dBcPerHz +
                                 10.0 * std::log10(channel_bandwidth_Hz);
        total_linear += linearFromDb(contribution.noise_dBm);
        result.contributions.push_back(contribution);
    }
    result.has_blockers = !result.contributions.empty();
    if (result.has_blockers)
        result.noise_dBm = 10.0 * std::log10(total_linear);
    return result;
}

PhaseNoiseInputs defaultPhaseNoiseInputs() {
    PhaseNoiseInputs inputs;
    inputs.mask.points = {{10.0, -60.0}, {100.0, -80.0}, {1e3, -100.0}, {1e4, -110.0},
                          {1e5, -120.0}, {1e6, -140.0},  {1e7, -150.0}};
    return inputs;
}

PhaseNoiseResult evaluate(const PhaseNoiseInputs &inputs) {
    PhaseNoiseResult result;
    result.carrier_Hz = inputs.carrier_Hz;
    result.channel_bandwidth_Hz = inputs.channel_bandwidth_Hz;

    std::string error;
    if (!inputs.mask.valid(&error)) {
        result.error = error;
        return result;
    }
    const auto refuse = [&result](const char *message) {
        result.error = message;
        return result;
    };
    if (!(inputs.carrier_Hz > 0.0) || !std::isfinite(inputs.carrier_Hz))
        return refuse("The carrier must be positive.");
    if (!(inputs.channel_bandwidth_Hz > 0.0) || !std::isfinite(inputs.channel_bandwidth_Hz))
        return refuse("The channel bandwidth must be positive.");
    if (!(inputs.integration_low_Hz > 0.0) || !std::isfinite(inputs.integration_low_Hz))
        return refuse("The integration band must start above zero.");
    if (!(inputs.integration_high_Hz >= inputs.integration_low_Hz) ||
        !std::isfinite(inputs.integration_high_Hz))
        return refuse("The integration band must end at or above its start.");
    if (!(inputs.spot_offset_Hz > 0.0) || !std::isfinite(inputs.spot_offset_Hz))
        return refuse("The spot offset must be positive.");
    for (const auto &blocker : inputs.blockers) {
        if (!(blocker.offset_Hz > 0.0) || !std::isfinite(blocker.offset_Hz))
            return refuse("Every blocker offset must be positive.");
        if (!std::isfinite(blocker.level_dBm))
            return refuse("Every blocker level must be finite.");
    }

    result.valid = true;
    result.spot_dBcPerHz = spotNoise_dBcPerHz(inputs.mask, inputs.spot_offset_Hz);
    result.integrated_noise_dBc = integratedNoisePower_dBc(inputs.mask, inputs.integration_low_Hz,
                                                           inputs.integration_high_Hz);
    result.integrated_phase_deg =
        integratedPhaseDegrees(inputs.mask, inputs.integration_low_Hz, inputs.integration_high_Hz);
    result.jitter_s = integratedJitter_s(inputs.mask, inputs.integration_low_Hz,
                                         inputs.integration_high_Hz, inputs.carrier_Hz);
    result.snr_dB =
        phaseNoiseLimitedSnr_dB(inputs.mask, inputs.integration_low_Hz, inputs.integration_high_Hz);
    result.reciprocal = reciprocalMixing(inputs.mask, inputs.blockers, inputs.channel_bandwidth_Hz);
    return result;
}

} // namespace phase_noise
