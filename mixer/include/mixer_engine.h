#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "component_engine_base.h"
#include "frequency_plan.h"
#include "phase_noise.h"
#include "signal_node.h"

// Mixer engine: conversion gain, two independent output sidebands, noise figure, plus an
// optional non-ideal model for image rejection, m*LO +/- n*RF spurs, and LO/RF-to-IF leakage.
//
// Real input tones (positive RF, positive LO):
//  - The two 1x1 products are emitted first for every input tone, in input order: the
//    difference |f - LO| and the sum f + LO, both at conversion gain. Network Analyzer Single
//    Conversion relies on this fixed primary prefix and excludes distortion-flagged tones.
//  - A tone on the image side of the LO (low side: f < LO; high side: f > LO) is attenuated by
//    image_rejection_dB on every product it generates. Real noise bins are scaled the same way
//    by |f| relative to the LO.
//  - Spur mode emits the frequency_plan m*LO +/- n*RF products with m + n <= spur_order_limit
//    (2..15) as distortion-flagged tones at conversion gain, ordered by the frequency_plan
//    product order. The 1x1 pair is not duplicated. Product count is bounded by the order limit
//    and kMaxOutputTones; products are cached per RF frequency and cleared when LO, side, or
//    spur settings change.
//  - LO-to-IF leakage is one distortion-flagged tone at the LO frequency, lo_if_isolation_dB
//    below the strongest converted input tone (the LO's own power is not modelled). RF-to-IF
//    leakage is one distortion-flagged tone per input tone at its RF frequency,
//    rf_if_isolation_dB below the input tone. Isolation at kNoIsolation_dB or more turns that
//    leakage path off.
//  - Complex-baseband input and non-positive RF/LO keep the legacy signed primary shifts only
//    and do not generate spurs or leakage.
//  - An optional LO phase-noise profile (`phase_noise::Mask`, single-sideband dBc/Hz over
//    offsets from the LO) is analytic data for the RF Budget and inspector. It never enters the
//    Spectrum noise bins: ideal LO mixing in update() is unchanged.
class MixerEngine : public ComponentEngineBase {
  public:
    static constexpr int kMinSpurOrderLimit = 2;
    static constexpr int kMaxSpurOrderLimit = 15;
    static constexpr double kNoIsolation_dB = 200.0;
    static constexpr std::size_t kMaxOutputTones = 4096;

    MixerEngine(int id, NodeGraphEngine &graph);
    std::string_view type_name() const override { return "mixer"; }
    std::string hoverSummary() const override;

    void setLoFreq_Hz(double f) {
        if (f != m_lo_freq_Hz) {
            m_lo_freq_Hz = f;
            clearSpurCache();
            m_dirty = true;
        }
    }
    void setConversionGain_dB(double g) {
        if (g != m_conv_gain_dB) {
            m_conv_gain_dB = g;
            m_dirty = true;
        }
    }
    void setNF_dB(double nf) {
        if (nf != m_nf_dB) {
            m_nf_dB = nf;
            m_dirty = true;
        }
    }
    void setSpurMode(bool enabled) {
        if (enabled != m_spur_mode) {
            m_spur_mode = enabled;
            clearSpurCache();
            m_dirty = true;
        }
    }
    void setSpurOrderLimit(int order);
    void setImageRejection_dB(double irr);
    // 0: low side (LO below the wanted RF); 1: high side (LO above the wanted RF).
    void setSideband(int sideband);
    void setLoIfIsolation_dB(double isolation);
    void setRfIfIsolation_dB(double isolation);
    // Replaces the optional LO phase-noise profile. An empty mask disables it. Returns false
    // and leaves the profile unchanged when the mask or integration band is invalid.
    bool setPhaseNoiseProfile(const phase_noise::Mask &mask, double low_Hz, double high_Hz);
    void clearPhaseNoiseProfile();

    double loFreq_Hz() const { return m_lo_freq_Hz; }
    double conversionGain_dB() const { return m_conv_gain_dB; }
    double nf_dB() const { return m_nf_dB; }
    bool spurMode() const { return m_spur_mode; }
    int spurOrderLimit() const { return m_spur_order_limit; }
    double imageRejection_dB() const { return m_image_rejection_dB; }
    int sideband() const { return m_sideband; }
    double loIfIsolation_dB() const { return m_lo_if_isolation_dB; }
    double rfIfIsolation_dB() const { return m_rf_if_isolation_dB; }
    bool hasPhaseNoiseProfile() const { return !m_phase_noise_mask.points.empty(); }
    const phase_noise::Mask &phaseNoiseMask() const { return m_phase_noise_mask; }
    double phaseNoiseLow_Hz() const { return m_phase_noise_low_Hz; }
    double phaseNoiseHigh_Hz() const { return m_phase_noise_high_Hz; }

    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;

  private:
    struct SpurCacheEntry {
        double rf_Hz = 0.0;
        std::vector<frequency_plan::SpurResponse> products;
    };

    void clearSpurCache() { m_spur_cache.clear(); }
    const std::vector<frequency_plan::SpurResponse> &
    spurProducts(double rf_Hz, frequency_plan::ConversionSide side, int order);

    double m_lo_freq_Hz = 1e9;
    double m_conv_gain_dB = -6.0;
    double m_nf_dB = 0.0;
    bool m_spur_mode = false;
    int m_spur_order_limit = 3;
    double m_image_rejection_dB = 0.0;
    int m_sideband = 0;
    double m_lo_if_isolation_dB = kNoIsolation_dB;
    double m_rf_if_isolation_dB = kNoIsolation_dB;
    phase_noise::Mask m_phase_noise_mask;
    double m_phase_noise_low_Hz = 1e3;
    double m_phase_noise_high_Hz = 1e6;

    // Bounded per-RF-frequency cache of frequency_plan products for the current LO and spur
    // settings. Cleared on any setting that changes the product list.
    std::vector<SpurCacheEntry> m_spur_cache;
};
