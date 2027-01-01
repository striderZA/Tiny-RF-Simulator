#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <vector>

// Shared frequency-domain ADC mapping math. The live AdcEngine and the RF Budget's ADC stage
// both use these functions so the budget's Nyquist zones, spectral inversion, decimation folds,
// and noise folding cannot drift from the circuit model.
namespace adc_zone {

// Fold a frequency into the half-open sampled band [-Fs/2, Fs/2).
inline double aliasFrequency(double f_RF, double Fs) {
    double f = std::fmod(f_RF, Fs);
    if (f >= Fs / 2.0)
        f -= Fs;
    if (f < -Fs / 2.0)
        f += Fs;
    return f;
}

// Decimation filter power response |H(g)|^2 on the pre-decimation axis (sampled band ±Fs/2),
// taken at signed g. The passband edge fp = Fs/(2D). Ideal: the half-open band [-fp, fp), the
// same band the base alias window kept, so a tone at +fp is dropped and cannot fold through
// k = 1 onto -fp. Finite: unity to |g| = fp, a raised-cosine amplitude transition over
// `transition_Hz` down to the stopband floor a = 10^(-A/20), held beyond fp + transition.
// Zero-phase magnitude only.
struct DecimatorResponse {
    double passband_edge_Hz = 0.0;
    double transition_Hz = 0.0;
    double stop_amplitude = 0.0;
    bool finite = false;

    double powerGain(double g_Hz) const {
        const double abs_g_Hz = std::abs(g_Hz);
        if (!finite)
            return (g_Hz >= -passband_edge_Hz && g_Hz < passband_edge_Hz) ? 1.0 : 0.0;
        if (abs_g_Hz <= passband_edge_Hz)
            return 1.0;
        if (abs_g_Hz >= passband_edge_Hz + transition_Hz)
            return stop_amplitude * stop_amplitude;
        const double x =
            0.5 *
            (1.0 + std::cos(std::numbers::pi * (abs_g_Hz - passband_edge_Hz) / transition_Hz));
        const double amp = stop_amplitude + (1.0 - stop_amplitude) * x;
        return amp * amp;
    }
};

inline DecimatorResponse makeDecimatorResponse(double fs_Hz, double decimation, bool finite,
                                               double stopband_dB, double transition_Hz) {
    DecimatorResponse response;
    response.passband_edge_Hz = fs_Hz / (2.0 * decimation);
    response.transition_Hz = transition_Hz;
    response.stop_amplitude = std::pow(10.0, -stopband_dB / 20.0);
    response.finite = finite;
    return response;
}

// 1-based Nyquist zone of |f|; negative frequencies carry a negative zone.
inline int nyquistZone(double f_Hz, double fs_Hz) {
    if (!(fs_Hz > 0.0) || !std::isfinite(f_Hz))
        return 0;
    const int n = static_cast<int>(std::floor(std::abs(f_Hz) / (fs_Hz / 2.0))) + 1;
    return f_Hz < 0.0 ? -n : n;
}

// Even Nyquist zones invert the sampled spectrum.
inline bool spectrallyInverted(double f_Hz, double fs_Hz) {
    const int zone = nyquistZone(f_Hz, fs_Hz);
    return zone != 0 && (std::abs(zone) % 2 == 0);
}

// Signed sampled-band frequency of one tone before the decimation filter and fold.
inline double sampledFrequency(double f_Hz, double fs_Hz, double nco_fs_fraction) {
    return aliasFrequency(f_Hz - nco_fs_fraction * fs_Hz, fs_Hz);
}

// One output image of a single signed input tone: its decimated output frequency and the
// decimator power gain applied to it. A fractional D can produce several folds.
struct ToneImage {
    double frequency_Hz = 0.0;
    double powerGain = 0.0; // |H(g)|^2
};

inline std::vector<ToneImage> mapTone(double f_Hz, double fs_Hz, double decimation,
                                      double nco_fs_fraction, const DecimatorResponse &response) {
    std::vector<ToneImage> images;
    if (!(fs_Hz > 0.0) || !(decimation > 0.0))
        return images;
    const double g_Hz = sampledFrequency(f_Hz, fs_Hz, nco_fs_fraction);
    const double gain = response.powerGain(g_Hz);
    if (!(gain > 0.0))
        return images;
    const double output_edge = fs_Hz / (2.0 * decimation);
    const double fold_Hz = fs_Hz / decimation;
    const int k_lo = static_cast<int>(std::floor((g_Hz - output_edge) / fold_Hz));
    const int k_hi = static_cast<int>(std::ceil((g_Hz + output_edge) / fold_Hz));
    for (int k = k_lo; k <= k_hi; ++k) {
        const double f_out = g_Hz - k * fold_Hz;
        if (f_out < -output_edge || f_out >= output_edge)
            continue;
        images.push_back({f_out, gain});
    }
    return images;
}

// Real-tone image mapping: a real tone at |f| expands to +|f| and -|f| (half power each; DC
// unchanged), and each image produces its decimated folds. `powerFraction` is the fraction of
// the real input tone's power in that output image (0.5 * filterGain per non-DC image).
struct RealToneImage {
    double frequency_Hz = 0.0;
    double powerFraction = 0.0;
    int sourceSign = 0; // +1 from +|f|, -1 from -|f|, 0 for DC
};

inline std::vector<RealToneImage> mapRealTone(double f_Hz, double fs_Hz, double decimation,
                                              double nco_fs_fraction,
                                              const DecimatorResponse &response) {
    std::vector<RealToneImage> out;
    const double magnitude = std::abs(f_Hz);
    if (!(magnitude > 0.0)) {
        for (const auto &image : mapTone(0.0, fs_Hz, decimation, nco_fs_fraction, response))
            out.push_back({image.frequency_Hz, image.powerGain, 0});
        return out;
    }
    for (const int sign : {1, -1}) {
        for (const auto &image :
             mapTone(sign * magnitude, fs_Hz, decimation, nco_fs_fraction, response))
            out.push_back({image.frequency_Hz, 0.5 * image.powerGain, sign});
    }
    return out;
}

// Sum of the decimator power gains at one output frequency across all surviving folds:
// the live ADC's added-noise weight for the output bin at `output_Hz`.
inline double outputNoiseWeight(double output_Hz, double fs_Hz, double decimation,
                                const DecimatorResponse &response) {
    if (!(fs_Hz > 0.0) || !(decimation > 0.0))
        return 0.0;
    const double half_fs = fs_Hz / 2.0;
    const double fold_Hz = fs_Hz / decimation;
    const int k_lo = static_cast<int>(std::floor((-half_fs - output_Hz) / fold_Hz));
    const int k_hi = static_cast<int>(std::ceil((half_fs - output_Hz) / fold_Hz));
    double sum = 0.0;
    for (int k = k_lo; k <= k_hi; ++k) {
        const double g = output_Hz + k * fold_Hz;
        if (g < -half_fs || g >= half_fs)
            continue;
        sum += response.powerGain(g);
    }
    return sum;
}

} // namespace adc_zone
