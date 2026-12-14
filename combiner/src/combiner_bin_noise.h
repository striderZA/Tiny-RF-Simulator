#pragma once

#include "common.h"
#include "spectrum.h"
#include <algorithm>

// Private to the passive combiners. Keep each engine's original evaluation order:
// 2:1 subtracts gains from unity and adds terminations after the passive term;
// 4:1 sums gains first and adds the passive term after the terminations.
template <size_t N>
void writeCombinerBinNoise(Spectrum &out, size_t bin, const Spectrum *const (&inputs)[N],
                           const double (&gains)[N]) {
    constexpr double kT = k * T;
    const auto through = [&](size_t i) {
        if (!inputs[i])
            return 0.0;
        const auto &noise = inputs[i]->noise_total_W;
        if (bin < noise.size())
            return gains[i] * noise[bin];
        if constexpr (N == 2)
            return gains[i] * 0.0; // 2:1 scales the zero-density fallback too.
        return 0.0;
    };
    const auto termination = [&](size_t i) { return gains[i] * kT; };
    const auto passive = [](double residual) { return kT * std::max(0.0, residual); };

    double passed;
    double added;
    if constexpr (N == 2) {
        passed = through(0) + through(1);
        added = passive(1.0 - gains[0] - gains[1]) + (inputs[0] ? 0.0 : termination(0)) +
                (inputs[1] ? 0.0 : termination(1));
    } else {
        passed = added = 0.0;
        double sum_gain = 0.0;
        for (size_t i = 0; i < N; ++i) {
            sum_gain += gains[i];
            if (inputs[i])
                passed += through(i);
            else
                added += termination(i);
        }
        added += passive(1.0 - sum_gain);
    }
    out.noise_W[bin] = passed;
    out.noise_added_W[bin] = added;
    out.noise_total_W[bin] = passed + added;
}
