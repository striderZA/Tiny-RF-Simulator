#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

#include "band_power.h"
#include "common.h"
#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "signal_node.h"

class AdcEngine : public ComponentEngineBase {
  public:
    AdcEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "adc"; }
    std::string hoverSummary() const override;

    void update(double dt) override;
    nlohmann::json serialize() const override;
    nlohmann::json conditionSnapshot() const override;
    void deserialize(const nlohmann::json &) override;

    double fs_Hz() const { return m_fs_Hz; }
    void setFs_Hz(double fs) {
        double clamped = std::max(fs, 1.0);
        if (clamped != m_fs_Hz) {
            m_fs_Hz = clamped;
            m_dirty = true;
        }
    }
    double nsd_dBm_per_Hz() const { return m_nsd_dBm_per_Hz; }
    void setNsd_dBm_per_Hz(double nsd) {
        if (nsd != m_nsd_dBm_per_Hz) {
            m_nsd_dBm_per_Hz = nsd;
            m_dirty = true;
        }
    }
    // Decimation ratio D, any real value in [1, 8]. The output rate is Fs/D and the output band
    // is ±Fs/(2D). Integers 1, 2, 4, 8 keep their previous meaning.
    double decimation() const { return m_decimation; }
    void setDecimation(double decimation) {
        const double clamped = std::clamp(decimation, 1.0, 8.0);
        if (clamped != m_decimation) {
            m_decimation = clamped;
            m_dirty = true;
        }
    }
    // Actual output sample rate Fs/D.
    double outputSampleRate_Hz() const { return m_fs_Hz / m_decimation; }
    // Opt-in finite decimation filter. Off (default) keeps the ideal brick-wall at ±Fs/(2D).
    bool decimationFilterEnabled() const { return m_decimation_filter; }
    void setDecimationFilterEnabled(bool enabled) {
        if (enabled != m_decimation_filter) {
            m_decimation_filter = enabled;
            m_dirty = true;
        }
    }
    // Stopband attenuation of the finite filter in dB (amplitude 20·log10 of the stopband floor).
    double decimationStopband_dB() const { return m_decimation_stopband_dB; }
    void setDecimationStopband_dB(double attenuation_dB) {
        const double clamped = std::clamp(attenuation_dB, 1.0, 200.0);
        if (clamped != m_decimation_stopband_dB) {
            m_decimation_stopband_dB = clamped;
            m_dirty = true;
        }
    }
    // Transition band width in Hz above the output band edge Fs/(2D).
    double decimationTransition_Hz() const { return m_decimation_transition_Hz; }
    void setDecimationTransition_Hz(double width_Hz) {
        const double clamped = std::clamp(width_Hz, 1.0, 1e12);
        if (clamped != m_decimation_transition_Hz) {
            m_decimation_transition_Hz = clamped;
            m_dirty = true;
        }
    }
    double ncoFsFraction() const { return m_nco_fs_fraction; }
    void setNcoFsFraction(double fraction) {
        double clamped = std::clamp(fraction, -0.5, 0.5);
        if (clamped != m_nco_fs_fraction) {
            m_nco_fs_fraction = clamped;
            m_dirty = true;
        }
    }

    // ---- Non-ideality parameters ----
    // Full-scale input sine power. Used as the quantization reference and, when clipping is
    // enabled, the level at which an input tone is clamped.
    double fullScale_dBm() const { return m_full_scale_dBm; }
    void setFullScale_dBm(double full_scale_dBm) {
        const double clamped = std::clamp(full_scale_dBm, -30.0, 60.0);
        if (clamped != m_full_scale_dBm) {
            m_full_scale_dBm = clamped;
            m_dirty = true;
        }
    }
    // Clipping is opt-in so an existing project's tones are never clamped by a new default.
    bool clippingEnabled() const { return m_enable_clipping; }
    void setClippingEnabled(bool enabled) {
        if (enabled != m_enable_clipping) {
            m_enable_clipping = enabled;
            m_dirty = true;
        }
    }
    // Resolution bits; 0 disables the derived quantization noise.
    int bits() const { return m_bits; }
    void setBits(int bits) {
        const int clamped = std::clamp(bits, 0, 32);
        if (clamped != m_bits) {
            m_bits = clamped;
            m_dirty = true;
        }
    }
    // Effective number of bits; positive overrides `bits` for the quantization noise.
    double enob() const { return m_enob; }
    void setEnob(double enob) {
        const double clamped = std::clamp(enob, 0.0, 32.0);
        if (clamped != m_enob) {
            m_enob = clamped;
            m_dirty = true;
        }
    }
    // RMS aperture jitter in femtoseconds; 0 disables the jitter noise.
    double apertureJitter_fs() const { return m_aperture_jitter_fs; }
    void setApertureJitter_fs(double jitter_fs) {
        const double clamped = std::clamp(jitter_fs, 0.0, 1e6);
        if (clamped != m_aperture_jitter_fs) {
            m_aperture_jitter_fs = clamped;
            m_dirty = true;
        }
    }
    // Worst harmonic spur level below the fundamental; 0 disables spur generation.
    double sfdr_dBc() const { return m_sfdr_dBc; }
    void setSfdr_dBc(double sfdr_dBc) {
        const double clamped = std::clamp(sfdr_dBc, 0.0, 200.0);
        if (clamped != m_sfdr_dBc) {
            m_sfdr_dBc = clamped;
            m_dirty = true;
        }
    }
    // Harmonic order of the SFDR spur: 2 (second), 3, 4 or 5.
    int spurOrder() const { return m_spur_order; }
    void setSpurOrder(int order) {
        const int clamped = std::clamp(order, 2, 5);
        if (clamped != m_spur_order) {
            m_spur_order = clamped;
            m_dirty = true;
        }
    }

    // ---- Derived readouts ----
    // Positive ENOB when set, otherwise the resolution bits; 0 means quantization is off.
    double effectiveBits() const { return m_enob > 0.0 ? m_enob : static_cast<double>(m_bits); }
    // Ideal quantization SNR, 6.02*ENOB + 1.76 dB; +infinity when quantization is off.
    double idealSnr_dB() const {
        const double effective = effectiveBits();
        if (!(effective > 0.0))
            return std::numeric_limits<double>::infinity();
        return 6.02 * effective + 1.76;
    }
    // Aperture-jitter SNR limit at one input frequency; +infinity without jitter.
    double jitterLimitedSnr_dB(double input_Hz) const {
        return apertureJitterSnr_dB(input_Hz, m_aperture_jitter_fs * 1e-15);
    }
    // Ideal quantization noise density over the real Nyquist band Fs/2: the full-scale sine
    // power reduced by 6.02*ENOB + 1.76 dB, spread across Fs/2. 0 when quantization is off.
    // Shared by update() and the RF budget's ADC stage; do not re-derive the formula.
    double quantizationNoiseNsd_W_per_Hz() const {
        const double effective_bits = effectiveBits();
        if (!(effective_bits > 0.0))
            return 0.0;
        const double fs_power_W = 0.001 * dbToLinear(m_full_scale_dBm);
        return fs_power_W * dbToLinear(-(6.02 * effective_bits + 1.76)) / (m_fs_Hz / 2.0);
    }
    // Aperture-jitter noise density over the real Nyquist band Fs/2 for a total jitter noise
    // power `jitter_noise_W` (0 when quantization is not limited by jitter).
    double jitterNoiseNsd_W_per_Hz(double jitter_noise_W) const {
        return jitter_noise_W / (m_fs_Hz / 2.0);
    }
    // True when the last update clamped an input tone above full scale.
    bool clipped() const { return m_last_clipped; }
    // Strongest input tone before clamping, and its full-scale backoff; NaN when no tone.
    double inputLevel_dBm() const { return m_last_input_dBm; }
    double inputFrequency_Hz() const { return m_last_input_Hz; }
    double inputBackoff_dB() const {
        if (!std::isfinite(m_last_input_dBm))
            return std::numeric_limits<double>::quiet_NaN();
        return m_full_scale_dBm - m_last_input_dBm;
    }

    // ---- Band readouts ----
    // The default readout band is the ADC's output band ±Fs/(2D), the band the output spectrum
    // occupies after decimation.
    rf_power::Band outputBand() const {
        const double edge_Hz = outputSampleRate_Hz() / 2.0;
        return {true, -edge_Hz, edge_Hz};
    }
    // True band power of the output spectrum inside `band` (coherent tones plus
    // noise_total_W × bin width), from the shared path in common/band_power.h.
    rf_power::BandPower outputBandPower(const rf_power::Band &band) const;
    // Full-scale dynamic range over `band`: the full-scale output power minus the integrated
    // output noise (quantization, NSD, aperture jitter, and any upstream noise folded through the
    // decimator), in dB. The full-scale power is the strongest in-band fundamental's output scaled
    // to full scale (so DR - SNR is that fundamental's backoff). With no in-band fundamental it is
    // the real full-scale sine reference, both images in band (see hasFundamentalInBand()); that
    // reference reads 3.01 dB above a full-scale tone's SNR whenever one image is outside the band
    // (e.g. D = 2 at NCO = Fs/4). NaN when the band is invalid; +infinity when the band holds no
    // noise.
    double dynamicRange_dB(const rf_power::Band &band) const;
    // True when a fundamental with in-band output power lies in `band`, i.e. dynamicRange_dB()
    // is tone-referenced rather than the real-sine reference.
    bool hasFundamentalInBand(const rf_power::Band &band) const;
    // Integrated output noise over `band` in dBm; NaN for an invalid band, -infinity for zero
    // noise.
    double bandNoise_dBm(const rf_power::Band &band) const;
    // Measured signal SNR over `band`: the strongest in-band input fundamental's output power over
    // the in-band noise, in dB. Its output power comes from the same mapping as the output (NCO and
    // decimation included), so a real tone whose second image falls outside the band reads its
    // true in-band SNR. Spurs and blockers are not signal. NaN when no fundamental lands in the
    // band; +infinity when the band holds no noise.
    double measuredSnr_dB(const rf_power::Band &band) const;

  private:
    double m_fs_Hz = 1e9;
    double m_nsd_dBm_per_Hz = -155.0;
    double m_decimation = 2.0;
    double m_nco_fs_fraction = 0.25;

    bool m_decimation_filter = false;
    double m_decimation_stopband_dB = 60.0;
    double m_decimation_transition_Hz = 50e6;

    double m_full_scale_dBm = 10.0;
    bool m_enable_clipping = false;
    int m_bits = 0;
    double m_enob = 0.0;
    double m_aperture_jitter_fs = 0.0;
    double m_sfdr_dBc = 0.0;
    int m_spur_order = 2;

    bool m_last_clipped = false;
    double m_last_input_dBm = std::numeric_limits<double>::quiet_NaN();
    double m_last_input_Hz = std::numeric_limits<double>::quiet_NaN();

    // One input fundamental (SFDR spurs excluded): its input power and the tones it maps to at the
    // output. Filled by update(); the band readouts pick the strongest in-band fundamental.
    struct FundamentalOutput {
        double input_dBm;
        std::vector<Spectrum::Tone> output;
    };
    std::vector<FundamentalOutput> m_fundamentals;
    // Strongest fundamental with in-band output power: its signal power S (W) and the same tone's
    // output power at full scale (W), S scaled by 10^((full scale - input)/10). False when none.
    bool strongestFundamental(const rf_power::Band &band, double &signal_W,
                              double &fullscale_W) const;
};
