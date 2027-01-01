#pragma once

#include "component_params.h"
#include "phase_noise.h"
#include "rf_budget.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class ComponentLibrary;
struct Spectrum;

// Interned refusal sentences for one budget evaluation. Index 0 is the empty string, which marks
// an ordinary value in every series.
class RfBudgetReasonTable {
  public:
    std::uint16_t add(const std::string &reason);
    const std::string &at(std::uint16_t i) const;
    const std::vector<std::string> &all() const { return m_reasons; }

  private:
    std::vector<std::string> m_reasons{""};
};

struct RfBudgetSeries {
    std::vector<double> values;         // NaN: no value; +/-inf allowed
    std::vector<std::uint16_t> reasons; // 0: an ordinary value
};

// One stage's response on a frequency grid. `stage_reason` is non-zero when the stage was not
// built; then every series entry is NaN carrying that reason.
//
// The ADC settings the cascade needs to fold noise from the alias preimages of a point and to
// propagate noise through an ADC before a mixer. Filled from the built AdcEngine.
struct RfBudgetAdcModel {
    double fs_Hz = 0.0;
    double nco_fs_fraction = 0.0;
    double decimation = 1.0;
    bool decimation_filter = false;
    double decimation_stopband_dB = 60.0;
    double decimation_transition_Hz = 0.0;
    double nsd_W_per_Hz = 0.0;
    double quantization_nsd_W_per_Hz = 0.0;
    double full_scale_dBm = 0.0;
    double aperture_jitter_fs = 0.0;

    // One-sided internal added density at input frequency |f|: configured NSD, quantization NSD,
    // and the full-scale-referred aperture-jitter density. Matches AdcEngine's added noise.
    double internalNoiseDensity_W_per_Hz(double f_Hz) const;
};

struct RfBudgetStageResponse {
    std::string stage;
    std::uint16_t stage_reason = 0;
    std::vector<RfBudgetSeries> gain_dB, nf_dB; // per output port
    RfBudgetSeries oip3_dBm;
    RfBudgetSeries oip2_dBm;
    // True only for TX antenna stages; RX levels are circuit-side received power and never EIRP.
    bool is_antenna = false;
    int active_throw = -1;
    // A mixer reports flat conversion gain and NF; the cascade maps its input plane to the IF
    // plane and folds the image term using these settings. Non-mixers leave is_mixer false.
    bool is_mixer = false;
    double lo_freq_Hz = 0.0;
    double image_rejection_dB = 0.0;
    int sideband = 0; // 0: low side (RF above LO); 1: high side (RF below LO)
    bool spur_mode = false;
    int spur_order_limit = 0; // 0 off a mixer; a mixer's limit is 2..15
    double lo_if_isolation_dB = 0.0;
    double rf_if_isolation_dB = 0.0;
    // Optional analytic LO phase-noise profile (single-sideband dBc/Hz) and its integration
    // band. Non-mixers and an ideal LO leave has_phase_noise_profile false.
    bool has_phase_noise_profile = false;
    phase_noise::Mask phase_noise_mask;
    double phase_noise_low_Hz = 1e3;
    double phase_noise_high_Hz = 1e6;
    // An ADC maps each input frequency into Nyquist zones and the decimated output. Non-ADCs
    // leave is_adc false and every series below NaN.
    bool is_adc = false;
    RfBudgetAdcModel adc_model;
    // Per input-frequency mapping: signed 1-based Nyquist zone of |f|, the decimated output
    // frequency of the real tone's principal surviving image (NaN when the decimation filter
    // rejects it), 1 when the zone spectrally inverts, and 1 when another evaluated frequency
    // (or the tone's conjugate image) aliases to the same output frequency.
    RfBudgetSeries nyquist_zone;
    RfBudgetSeries adc_output_frequency_Hz;
    RfBudgetSeries spectral_inversion;
    RfBudgetSeries alias_collision;
    // S-parameter file band when an active data file drives this stage.
    bool has_sparam_band = false;
    double sparam_min_Hz = 0.0;
    double sparam_max_Hz = 0.0;
};

// Builds each stage as a real engine in a private scratch graph and drives it with the Network
// Analyzer's own comb (sweepStimulus at -30 dBm on one input port). Engines are cached by stage
// name and overrides, so one evaluator serves every mode and output of a budget.
class RfBudgetStageEvaluator {
  public:
    RfBudgetStageEvaluator(const ComponentLibrary &library, RfBudgetReasonTable &reasons);
    ~RfBudgetStageEvaluator();
    RfBudgetStageEvaluator(const RfBudgetStageEvaluator &) = delete;
    RfBudgetStageEvaluator &operator=(const RfBudgetStageEvaluator &) = delete;

    RfBudgetStageResponse evaluate(const RfBudgetStage &stage,
                                   const std::map<std::string, double> *overrides,
                                   const std::vector<double> &frequencies_Hz, int input_port);

    // Replay a selected same-plane stage. The result is valid until its scratch engine updates.
    const Spectrum &propagateImageNoise(const RfBudgetStage &stage,
                                        const std::map<std::string, double> *overrides,
                                        const Spectrum &input, int input_port, int output_port);

  private:
    struct CacheEntry;
    CacheEntry &entryFor(const RfBudgetStage &stage,
                         const std::map<std::string, double> *overrides);
    std::unique_ptr<CacheEntry> buildEntry(const RfBudgetStage &stage,
                                           const std::map<std::string, double> &overrides);
    const ComponentLibrary &m_library;
    RfBudgetReasonTable &m_reasons;
    std::vector<std::unique_ptr<CacheEntry>> m_cache;
};

struct RfBudgetParamIssue {
    std::string path; // JSON pointer
    ParamWriteResult result;
};

// The budget-only mixer settings, as editor/override field descriptors: iip3_dBm,
// image_rejection_dB, and sideband. The engine's own LO, conversion-gain, and NF fields come from
// the component type descriptor.
const std::vector<ParameterField> &rfBudgetMixerSettingFields();

// Idealized params, then each mode record's overrides, written to a scratch engine of the type
// through applyComponentParams; library-stage overrides use a default engine of the type. Returns
// the first refusal, or nullopt.
std::optional<RfBudgetParamIssue> checkRfBudgetParams(const RfBudget &budget);
