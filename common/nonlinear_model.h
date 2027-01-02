#pragma once

#include "spectrum.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <span>
#include <vector>

namespace detail {

inline double dbmToW(double dBm) { return std::pow(10.0, dBm / 10.0) * 0.001; }
inline double wToDbm(double W) { return 10.0 * std::log10(W / 0.001); }
inline double dbmToV(double dBm) { return std::sqrt(dbmToW(dBm) * 50.0); }
inline double vToDbm(double V) { return 10.0 * std::log10((V * V / 50.0) / 0.001); }

} // namespace detail

class NonlinearModel {
  public:
    using GainFn = std::function<double(double freq_Hz)>;
    // Output intercepts (dBm) at a frequency, for intercepts that vary with frequency.
    using Oip3Fn = std::function<double(double freq_Hz)>;
    using Oip2Fn = std::function<double(double freq_Hz)>;

    // While OIP3 is at its default, setting P1dB sets OIP3 this many dB above it.
    static constexpr double kOip3OverP1dB_dB = 9.6;

    // Largest magnitude accepted by the amplifier for AM-to-PM conversion (deg/dB).
    static constexpr double kMaxAbsAmPm_deg_per_dB = 180.0;

    // Output level (dBm) at which process() compresses a tone by compression_dB (positive): the
    // inverse of 20*log10(1 - 10^((P - OIP3)/10)). NaN outside 0 < compression_dB < 3.0103, the
    // range process() can represent before its -3.01 dB floor.
    static double outputLevelForCompression_dBm(double oip3_dBm, double compression_dB) {
        if (!(compression_dB > 0.0) || compression_dB >= 3.0103)
            return std::numeric_limits<double>::quiet_NaN();
        return oip3_dBm + 10.0 * std::log10(1.0 - std::pow(10.0, -compression_dB / 20.0));
    }

    // Optional AM-to-PM conversion in degrees per decibel of gain compression. Zero (the default)
    // disables it. A positive value advances the phase of a compressed fundamental by
    // -am_pm_deg_per_dB * tone_compression_dB degrees (tone_compression_dB is negative). The same
    // effective phase feeds the harmonic and intermodulation products, so their phase stays
    // coherent with the fundamentals. Input tone phases are preserved when the coefficient is 0.
    void setAmPm_deg_per_dB(double deg_per_dB) {
        if (deg_per_dB != m_am_pm_deg_per_dB)
            m_am_pm_deg_per_dB = deg_per_dB;
    }
    double am_pm_deg_per_dB() const { return m_am_pm_deg_per_dB; }

    void setOIP2_dBm(double oip2) {
        if (oip2 != m_oip2_dBm) {
            m_oip2_dBm = oip2;
            if (m_enabled)
                recomputeCoefficients();
        }
    }
    void setOIP3_dBm(double oip3) {
        if (oip3 != m_oip3_dBm) {
            m_oip3_dBm = oip3;
            if (m_enabled)
                recomputeCoefficients();
        }
    }
    bool enabled() const { return m_enabled; }
    void setEnabled(bool en) {
        if (en != m_enabled) {
            m_enabled = en;
            if (en)
                recomputeCoefficients();
        }
    }

    double oip2_dBm() const { return m_oip2_dBm; }
    double oip3_dBm() const { return m_oip3_dBm; }
    double p1db_dBm() const { return m_p1db_dBm; }
    void setP1dB_dBm(double p1db) {
        if (p1db != m_p1db_dBm) {
            m_p1db_dBm = p1db;
            // If OIP3 is default (100), derive from P1dB
            if (m_oip3_dBm >= 99.0 && m_p1db_dBm < 90.0) {
                m_oip3_dBm = m_p1db_dBm + kOip3OverP1dB_dB;
                if (m_enabled)
                    recomputeCoefficients();
            }
        }
    }

    struct Result {
        std::vector<Spectrum::Tone> extra_tones;
        // One compression (dB) per input tone, in input order: 20*log10(1 - Pout/OIP3) at that
        // tone's output power, against the OIP3 at its frequency with Oip3Fn. Floored at -3.01 dB.
        // Apply entry i to the fundamental of input tone i. Empty when nonlinearity is off.
        std::vector<double> tone_compression_dB;
        // One AM-PM phase shift (degrees) per input tone, in input order: the phase shift
        // applied to the fundamental of each input tone by the AM-PM coefficient. Zero when the
        // coefficient is zero. Empty when nonlinearity is off.
        std::vector<double> tone_phase_shift_deg;
    };

    // Products use the scalar intercepts unless functions are given. With oip3_at_freq, each
    // harmonic uses the OIP3 at the frequency of the tone it comes from, and each IM3 product
    // uses the OIP3 at the fundamental it squares: 2f1 +- f2 uses f1, 2f2 +- f1 uses f2. With
    // oip2_at_freq, each harmonic uses the OIP2 at its own tone, and each IM2 product uses the
    // lower of its two tones' OIP2, the larger second-order coefficient. A non-finite value from
    // either function is replaced by the scalar intercept.
    // tone_compression_dB and tone_phase_shift_deg have one value per input tone (see Result).
    // Each tone's compression is the closed-form cubic at that tone's own output power, so the
    // amplifier applies it to that tone. Distortion products carry the phase combination of the
    // input tones (including their AM-PM shifts): harmonic n has n*phi, sum IM2 has phi1+phi2,
    // difference IM2 has phi1-phi2 (negated when the difference is negative), and IM3 2f1+-f2
    // has 2*phi1+-phi2.
    Result process(const std::vector<Spectrum::Tone> &input_tones, GainFn gain_at_freq,
                   const Oip3Fn &oip3_at_freq = {}, const Oip2Fn &oip2_at_freq = {}) const {
        return processTones(input_tones, gain_at_freq, oip3_at_freq, oip2_at_freq, true);
    }

    // Passive stages have no second-order intercept. Their selected tones are already transferred.
    Result processThirdOrder(std::span<const Spectrum::Tone> output_tones) const {
        return processTones(output_tones, {}, {}, {}, false);
    }

  private:
    Result processTones(std::span<const Spectrum::Tone> input_tones, const GainFn &gain_at_freq,
                        const Oip3Fn &oip3_at_freq, const Oip2Fn &oip2_at_freq,
                        bool include_second_order) const {
        using detail::dbmToV;
        using detail::dbmToW;
        using detail::vToDbm;
        using detail::wToDbm;

        Result r;
        if (!m_enabled || input_tones.empty())
            return r;

        // Second-order coefficient for a fundamental at freq_Hz.
        const auto k1_at = [&](double freq_Hz) {
            if (!oip2_at_freq)
                return m_k1;
            const double k = k1ForOip2(oip2_at_freq(freq_Hz));
            return std::isfinite(k) ? k : m_k1;
        };
        // Output third-order intercept (dBm) for a fundamental at freq_Hz.
        const auto oip3_dBm_at = [&](double freq_Hz) {
            if (!oip3_at_freq)
                return m_oip3_dBm;
            const double oip3 = oip3_at_freq(freq_Hz);
            return std::isfinite(oip3) ? oip3 : m_oip3_dBm;
        };
        // Third-order coefficient for a fundamental at freq_Hz.
        const auto k2_at = [&](double freq_Hz) {
            if (!oip3_at_freq)
                return m_k2;
            const double k = k2ForOip3(oip3_dBm_at(freq_Hz));
            return std::isfinite(k) ? k : m_k2;
        };

        const auto outputPower = [&](const Spectrum::Tone &tone) {
            return gain_at_freq ? tone.power_dBm + 20.0 * std::log10(gain_at_freq(tone.freq_Hz))
                                : tone.power_dBm;
        };

        // Per-tone output power, compression, and the effective phase that feeds every product.
        std::vector<double> Pout_dBm(input_tones.size());
        std::vector<double> effective_phase_deg(input_tones.size());
        double Pfund_mW = 0.0;
        r.tone_compression_dB.assign(input_tones.size(), 0.0);
        r.tone_phase_shift_deg.assign(input_tones.size(), 0.0);
        for (size_t i = 0; i < input_tones.size(); ++i) {
            Pout_dBm[i] = outputPower(input_tones[i]);
            Pfund_mW += dbmToW(Pout_dBm[i]);
            const double ratio =
                std::pow(10.0, (Pout_dBm[i] - oip3_dBm_at(input_tones[i].freq_Hz)) / 10.0);
            // Closed-form cubic at its own output power and OIP3. The headroom is floored at
            // 1/sqrt(2), the -3.01 dB half-fundamental floor, so compression stays finite past
            // the 1 dB point.
            r.tone_compression_dB[i] = 20.0 * std::log10(std::max(1.0 - ratio, std::sqrt(0.5)));
            r.tone_phase_shift_deg[i] = -m_am_pm_deg_per_dB * r.tone_compression_dB[i];
            effective_phase_deg[i] = input_tones[i].phase_deg + r.tone_phase_shift_deg[i];
        }

        double total_distortion_mW = 0.0;
        const auto addProduct = [&](double frequency_Hz, double power_dBm, double phase_deg) {
            r.extra_tones.push_back({.freq_Hz = frequency_Hz,
                                     .power_dBm = power_dBm,
                                     .phase_deg = phase_deg,
                                     .is_distortion = true});
        };
        // A difference product evaluated at a negative frequency is the conjugate of the
        // positive-frequency tone, so its phase negates when the frequency is folded to |f|.
        const auto addDifference = [&](double signed_frequency_Hz, double power_dBm,
                                       double phase_deg) {
            if (signed_frequency_Hz < 0.0)
                addProduct(-signed_frequency_Hz, power_dBm, -phase_deg);
            else
                addProduct(signed_frequency_Hz, power_dBm, phase_deg);
        };
        const auto foldedPhase = [](double frequency_Hz, double phase_deg) {
            return frequency_Hz < 0.0 ? -phase_deg : phase_deg;
        };

        // Harmonics (from each input tone)
        for (size_t i = 0; i < input_tones.size(); ++i) {
            const auto &tone = input_tones[i];
            const double Vp1 = dbmToV(Pout_dBm[i]);
            const double phase = effective_phase_deg[i];

            if (include_second_order) {
                // H2: v_in^2 term -> RMS k1*A^2/(2*sqrt(2)) = k1*Vp1^2/sqrt(2).
                double V_h2 = k1_at(tone.freq_Hz) * Vp1 * Vp1 / std::sqrt(2.0);
                double H2_dBm = vToDbm(V_h2);
                const double f_h2 = tone.freq_Hz * 2.0;
                addProduct(f_h2, H2_dBm, foldedPhase(f_h2, 2.0 * phase));
                total_distortion_mW += dbmToW(H2_dBm);
            }

            // H3: one third the amplitude of equal-power IM3 for a cubic term.
            double V_h3 = k2_at(tone.freq_Hz) * Vp1 * Vp1 * Vp1 / 4.0;
            double H3_dBm = vToDbm(V_h3);
            const double f_h3 = tone.freq_Hz * 3.0;
            addProduct(f_h3, H3_dBm, foldedPhase(f_h3, 3.0 * phase));
            total_distortion_mW += dbmToW(H3_dBm);
        }

        // IMD (from unique tone pairs, cap at 3 tones)
        int n_tones = std::min(static_cast<int>(input_tones.size()), 3);
        for (int i = 0; i < n_tones; ++i) {
            for (int j = i + 1; j < n_tones; ++j) {
                double P1 = Pout_dBm[static_cast<size_t>(i)];
                double P2 = Pout_dBm[static_cast<size_t>(j)];
                double f1 = input_tones[static_cast<size_t>(i)].freq_Hz;
                double f2 = input_tones[static_cast<size_t>(j)].freq_Hz;
                double phi1 = effective_phase_deg[static_cast<size_t>(i)];
                double phi2 = effective_phase_deg[static_cast<size_t>(j)];
                double Vp1 = dbmToV(P1);
                double Vp2 = dbmToV(P2);

                if (include_second_order) {
                    // Use the larger second-order coefficient (lower intercept).
                    const double k1_im2 = std::max(k1_at(f1), k1_at(f2));
                    double V_im2 = k1_im2 * Vp1 * Vp2;
                    double IM2_dBm = vToDbm(V_im2);
                    addDifference(f1 - f2, IM2_dBm, phi1 - phi2);
                    const double f_sum = f1 + f2;
                    addProduct(f_sum, IM2_dBm, foldedPhase(f_sum, phi1 + phi2));
                    total_distortion_mW += 2.0 * dbmToW(IM2_dBm);
                }

                double V_im3_12 = (3.0 / 4.0) * k2_at(f1) * Vp1 * Vp1 * Vp2;
                double IM3_12_dBm = vToDbm(V_im3_12);
                const double f12_sum = 2.0 * f1 + f2;
                addProduct(f12_sum, IM3_12_dBm, foldedPhase(f12_sum, 2.0 * phi1 + phi2));
                addDifference(2.0 * f1 - f2, IM3_12_dBm, 2.0 * phi1 - phi2);
                total_distortion_mW += 2.0 * dbmToW(IM3_12_dBm);

                double V_im3_21 = (3.0 / 4.0) * k2_at(f2) * Vp1 * Vp2 * Vp2;
                double IM3_21_dBm = vToDbm(V_im3_21);
                const double f21_sum = 2.0 * f2 + f1;
                addProduct(f21_sum, IM3_21_dBm, foldedPhase(f21_sum, 2.0 * phi2 + phi1));
                addDifference(2.0 * f2 - f1, IM3_21_dBm, 2.0 * phi2 - phi1);
                total_distortion_mW += 2.0 * dbmToW(IM3_21_dBm);
            }
        }

        // Distortion is capped at half the fundamental: past that point every product is scaled
        // by one factor so total distortion is exactly half the fundamental. The cap keeps every
        // spur at or below the fundamental.
        if (Pfund_mW <= 0.0)
            return r; // no fundamental power, nothing to compress
        if (total_distortion_mW > 0.5 * Pfund_mW) {
            const double scale = 0.5 * Pfund_mW / total_distortion_mW;
            for (auto &product : r.extra_tones)
                product.power_dBm += 10.0 * std::log10(scale);
            total_distortion_mW *= scale;
        }

        return r;
    }

    bool m_enabled = false;
    double m_oip2_dBm = 100.0;
    double m_oip3_dBm = 100.0;
    double m_p1db_dBm = 100.0;
    double m_k1 = 0.0;
    double m_k2 = 0.0;
    double m_am_pm_deg_per_dB = 0.0;

    // Second-order coefficient for an output intercept (dBm).
    static double k1ForOip2(double oip2_dBm) { return 1.0 / detail::dbmToV(oip2_dBm); }

    // Third-order coefficient for an output intercept (dBm).
    static double k2ForOip3(double oip3_dBm) {
        const double V_oip3 = detail::dbmToV(oip3_dBm);
        return 4.0 / (3.0 * V_oip3 * V_oip3);
    }

    void recomputeCoefficients() {
        m_k1 = k1ForOip2(m_oip2_dBm);
        m_k2 = k2ForOip3(m_oip3_dBm);
    }
};

// Shared output-referred settings for switches and digital step attenuators.
class PassiveNonlinearity {
  public:
    static constexpr double MIN_NONLINEAR_DBM = -30.0;
    static constexpr double MAX_NONLINEAR_DBM = 200.0;
    static constexpr double DEFAULT_NONLINEAR_DBM = 100.0;

    bool enabled() const { return m_model.enabled(); }
    void setEnabled(bool enabled) { m_model.setEnabled(enabled); }
    double oip3_dBm() const { return m_oip3_dBm; }
    double p1db_dBm() const { return m_p1db_dBm; }
    double effectiveOip3_dBm() const { return m_model.oip3_dBm(); }

    void setOIP3_dBm(double dBm) {
        m_oip3_dBm = std::clamp(dBm, MIN_NONLINEAR_DBM, MAX_NONLINEAR_DBM);
        updateIntercept();
    }
    void setP1dB_dBm(double dBm) {
        m_p1db_dBm = std::clamp(dBm, MIN_NONLINEAR_DBM, MAX_NONLINEAR_DBM);
        updateIntercept();
    }

    // Compress the already-transferred fundamentals and append products after all routed tones.
    // Tones beyond selected_count (switch leakage) neither drive the model nor get compressed.
    void apply(std::vector<Spectrum::Tone> &tones, size_t selected_count) const {
        if (!enabled() || selected_count == 0)
            return;
        const auto result = m_model.processThirdOrder(std::span(tones).first(selected_count));
        for (size_t i = 0; i < selected_count; ++i)
            tones[i].power_dBm += result.tone_compression_dB[i];
        tones.insert(tones.end(), result.extra_tones.begin(), result.extra_tones.end());
    }

  private:
    void updateIntercept() {
        m_model.setOIP3_dBm(m_oip3_dBm == DEFAULT_NONLINEAR_DBM &&
                                    m_p1db_dBm != DEFAULT_NONLINEAR_DBM
                                ? m_p1db_dBm + NonlinearModel::kOip3OverP1dB_dB
                                : m_oip3_dBm);
    }

    NonlinearModel m_model;
    double m_oip3_dBm = DEFAULT_NONLINEAR_DBM;
    double m_p1db_dBm = DEFAULT_NONLINEAR_DBM;
};
