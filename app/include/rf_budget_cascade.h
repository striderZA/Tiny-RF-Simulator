#pragma once

#include "receiver_requirements.h"
#include "rf_budget.h"
#include "rf_budget_stage.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class ComponentLibrary;

// One stage's contribution to one path, on one frequency grid. The first four series are the
// stage's own response; the rest are the cascade through it. NaN marks no value and carries the
// reason; +/-infinity is a real value (no transmission, linear OIP3, or infinite headroom).
struct RfBudgetStageResult {
    std::string stage;
    int input_port = 0;
    int output_port = 0;
    // The frequency plane this stage reads: 0 is RF, then IF1, IF2 after each mixer.
    int plane = 0;
    // Mixer identity and settings. A non-mixer leaves is_mixer false and the series below NaN.
    bool is_mixer = false;
    double lo_freq_Hz = 0.0;
    double image_rejection_dB = 0.0;
    int sideband = 0;
    // The frequency at this stage's input for each cascade point (the RF grid for a same-
    // frequency chain, the mapped IF after a mixer).
    RfBudgetSeries input_frequency_Hz;
    // The image frequency |2*LO - f_in|, and the image-noise contribution referred to the
    // budget input in dB above kT (cumulative NF before the mixer minus IRR). Both NaN off a
    // mixer.
    RfBudgetSeries image_frequency_Hz;
    RfBudgetSeries image_noise_dB;
    // Mixer spur settings (all default to 0/false off a mixer; a mixer's isolations default to
    // 200) and the in-band spur report over the mode's in-band points on this mixer's input
    // plane. The report comes from
    // frequency_plan::analyzeConversion with the mixer's LO side and order limit; it is empty
    // off a mixer or when spur mode is off. When the plan cannot be evaluated,
    // `spur_report_available` is false and `spur_summary` names the reason.
    bool spur_mode = false;
    int spur_order_limit = 0;
    double lo_if_isolation_dB = 0.0;
    double rf_if_isolation_dB = 0.0;
    bool spur_report_available = false;
    bool has_in_band_spur = false;
    int in_band_spur_count = 0;
    int first_spur_order = 0;
    int first_spur_lo_multiple = 0;
    int first_spur_rf_multiple = 0;
    double first_spur_rf_Hz = std::numeric_limits<double>::quiet_NaN();
    double first_spur_if_Hz = std::numeric_limits<double>::quiet_NaN();
    std::string first_spur_kind;
    std::string spur_summary;
    // ADC identity and alias mapping for each input frequency: signed Nyquist zone of |f|, the
    // decimated frequency of the tone's principal surviving image (NaN when rejected), 1 when
    // the zone inverts the spectrum, and 1 when another evaluated input or the tone's conjugate
    // image collide on the same output frequency. Non-ADC stages leave is_adc false and all
    // four series NaN.
    bool is_adc = false;
    RfBudgetSeries nyquist_zone;
    RfBudgetSeries adc_output_frequency_Hz;
    RfBudgetSeries spectral_inversion;
    RfBudgetSeries alias_collision;
    // The ADC's input-referred alias-fold noise contribution from all covered Nyquist-zone
    // preimages other than the tone's own images, in dB above kT. NaN off an ADC; -infinity when
    // no other covered preimage folds into the output bins.
    RfBudgetSeries fold_noise_dB;
    RfBudgetSeries gain_dB;
    RfBudgetSeries nf_dB;
    RfBudgetSeries oip3_dBm;
    RfBudgetSeries oip2_dBm;
    // TX antenna output level is EIRP. RX antenna output level is circuit-side received power,
    // so only TX sets this flag or populates eirp_dBm.
    bool is_antenna = false;
    RfBudgetSeries eirp_dBm;
    RfBudgetSeries cumulative_gain_dB;
    RfBudgetSeries cumulative_nf_dB;
    RfBudgetSeries cumulative_iip3_dBm; // input-referred
    RfBudgetSeries cumulative_iip2_dBm; // input-referred, reciprocal square-root sum
    RfBudgetSeries level_dBm;
    RfBudgetSeries nf_share_percent;
    RfBudgetSeries p1db_headroom_dB;
    // Analytic LO phase-noise figures: cumulative through this stage along the path. Phase noise
    // never enters the Spectrum bins. `phase_noise_snr_dB` is the carrier-to-phase-noise limit
    // from the profile integration band, combined over every phase-noise mixer on the path;
    // `reciprocal_mixing_floor_dBm` is output-referred at the mode's SNR bandwidth, combining
    // every blocker (at the budget input) and every phase-noise mixer on the path. NaN with a
    // reason when no profile, blocker, or bandwidth supplies the value.
    bool has_phase_noise_profile = false;
    RfBudgetSeries phase_noise_snr_dB;
    RfBudgetSeries reciprocal_mixing_floor_dBm;
    // Receiver figures of merit. `noise_floor_dBm` and `mds_dBm` are the same input-referred
    // integrated noise power at the mode's SNR bandwidth (MDS at a 0 dB detection threshold);
    // SFDR and DR3 read 2/3 (IIP3 - MDS), DR2 reads 1/2 (IIP2 - MDS). OIP3-out adds the
    // cumulative gain to IIP3, and P1dB-out is the engine's inverse-compression law at 1 dB on
    // that output intercept. NaN carries a reason, e.g. no SNR bandwidth or no nonlinear stage.
    RfBudgetSeries noise_floor_dBm;
    RfBudgetSeries mds_dBm;
    RfBudgetSeries sfdr_dB;
    RfBudgetSeries dr2_dB;
    RfBudgetSeries dr3_dB;
    RfBudgetSeries oip3_out_dBm;
    RfBudgetSeries p1db_out_dBm;
};

// One entered stage on a route: its evaluated response and the pins the signal uses.
struct RfBudgetPathHop {
    const RfBudgetStageResponse *response = nullptr;
    int input_port = 0;
    int output_port = 0;
    // One entry per cascade point: the frequency at this stage's input, and its plane index.
    std::vector<double> input_frequencies_Hz;
    int plane = 0;
    // Mixer image noise density delivered at the image input frequency (W/Hz). Filled by the
    // cascade route for every mixer hop, single or multi-conversion.
    const RfBudgetSeries *image_density_W_per_Hz = nullptr;
    // ADC alias-fold noise delivered at the ADC output by the other covered Nyquist-zone
    // preimages (W/Hz), and its per-point refusal reasons (0 = available).
    const RfBudgetSeries *fold_noise_output_W = nullptr;
    const std::vector<std::uint16_t> *fold_noise_reasons = nullptr;
};

// Friis, reciprocal IIP3, level, NF share, and headroom per point, in hop order. `mode_name`
// names the mode in the missing-input-level reason; `reasons` interns every refusal sentence.
std::vector<RfBudgetStageResult>
cascadeRfBudgetPath(const std::vector<RfBudgetPathHop> &hops, std::optional<double> input_level_dBm,
                    std::string_view mode_name, RfBudgetReasonTable &reasons,
                    std::optional<double> bandwidth_Hz = std::nullopt,
                    const std::vector<RfBudgetBlocker> &blockers = {});

// Blanks the readouts of each point whose finite cumulative gain is below the Network Analyzer's
// -100 dB floor: cumulative gain, cumulative NF, level, headroom, and every figure of merit. A
// value that is already blank keeps its reason. The running sums, IIP3, and IIP2 keep the true
// gain. Call it after the verdict, which judges the unfloored values.
void floorRfBudgetReadouts(std::vector<RfBudgetStageResult> &stages, RfBudgetReasonTable &reasons);

// Which bound a failure breaks: the output sits below a minimum or above a maximum.
enum class RfBudgetLimitSide { Minimum, Maximum };

// One limit a cascade fails. `worst_value` is the output's worst value on that side (OOB reports
// suppression, not gain). `stage` is the first stage in path order whose cumulative value breaks
// the limit at the worst point (a band metric's worst frequency; an OOB point's own frequency), and
// `stage_value` is that value. A band metric names its worst in-band frequency; an OOB point names
// its own frequency.
// `stage` is empty only if no stage breaks the limit, which a Fail verdict never leaves behind.
struct RfBudgetFailure {
    // The metric's name: "Gain", "Noise figure", "Output power", "IIP3", "SNR", or
    // "Out-of-band suppression".
    std::string metric;
    std::string unit; // "dB" or "dBm"
    RfBudgetLimitSide side = RfBudgetLimitSide::Minimum;
    double limit = 0.0;
    double worst_value = 0.0;
    double worst_frequency_Hz = 0.0;
    std::string stage;
    double stage_value = 0.0;
};

// The in-band minimum and maximum of one figure on the output's last stage. Absent when the
// figure has no finite in-band value.
struct RfBudgetFigureRange {
    std::optional<double> minimum;
    std::optional<double> maximum;
};

struct RfBudgetOutputFigures {
    RfBudgetFigureRange noise_floor_dBm;
    RfBudgetFigureRange mds_dBm;
    RfBudgetFigureRange sfdr_dB;
    RfBudgetFigureRange dr2_dB;
    RfBudgetFigureRange dr3_dB;
    RfBudgetFigureRange oip3_out_dBm;
    RfBudgetFigureRange p1db_out_dBm;
    // Analytic LO phase-noise figures over the in-band points when the path carries a profile.
    RfBudgetFigureRange phase_noise_snr_dB;
    RfBudgetFigureRange reciprocal_mixing_floor_dBm;
    // EIRP over the in-band points when the path's last stage is an antenna; absent otherwise.
    RfBudgetFigureRange eirp_dBm;
    // Flatness: the peak-to-peak of the last stage's cumulative gain over the in-band points
    // (max - min). Absent when fewer than two in-band points carry a value.
    std::optional<double> gain_ripple_dB;
};

// One output a mode reaches, and the requirements verdict for its cascade totals.
struct RfBudgetCascade {
    std::string output;
    std::vector<double> frequencies_Hz;
    std::vector<RfBudgetStageResult> stages;
    ReceiverRequirementsEvaluation verdict;
    // Each limit the verdict fails, in metric order (Gain, Noise figure, Output power, IIP3,
    // Input P1dB, SNR, then each failing OOB point). Judged on the unfloored cumulative values,
    // like the verdict.
    std::vector<RfBudgetFailure> failures;
    // Model limitations for this reached path, independent of its predicted verdict.
    std::vector<std::string> warnings;
};

// The output cascade's figures over the mode's in-band points, from the last stage's series.
// Out-of-band suppression samples and NaN points do not contribute.
RfBudgetOutputFigures summarizeRfBudgetFigures(const RfBudgetCascade &cascade,
                                               const ReceiverRequirementsConfig &config);

struct RfBudgetUnreachedOutput {
    std::string output;
    std::string reason;
};

enum class RfBudgetModeStatus { Budgeted, NotBudgeted, NotConfigured };

struct RfBudgetModeResult {
    std::uint32_t mode_id = 0;
    std::string mode_name;
    RfBudgetModeStatus status = RfBudgetModeStatus::NotBudgeted;
    std::vector<RfBudgetCascade> cascades;
    std::vector<RfBudgetUnreachedOutput> unreached;
};

struct RfBudgetEvaluation {
    std::string not_evaluated_reason;
    std::vector<RfBudgetModeResult> modes; // requirements order
    std::vector<std::uint32_t> orphaned_mode_ids;
    RfBudgetReasonTable reasons;
};

// Routes every requirements mode through its budget record's stage settings and evaluates the
// cascade and verdict of each reached output. One stage evaluator serves the whole call. With
// `only_mode_id`, only that mode is evaluated; orphans are always reported against the whole set.
RfBudgetEvaluation evaluateRfBudget(const RfBudget &budget,
                                    const ReceiverRequirementsSet &requirements,
                                    const ComponentLibrary &library,
                                    std::optional<std::uint32_t> only_mode_id = std::nullopt);

// The evaluated mode with `mode_id`, or nullptr when the evaluation does not contain it.
const RfBudgetModeResult *findRfBudgetModeResult(const RfBudgetEvaluation &evaluation,
                                                 std::uint32_t mode_id);

// One sentence for a failure, e.g. "Gain min 5.00 dB: worst 0.00 dB at 30 MHz, set by stage 'LNA'
// (0.00 dB)."
std::string rfBudgetFailureText(const RfBudgetFailure &failure);

// The mode's cascade conditions as one line: "Input level -30.00 dBm, SNR bandwidth 1 MHz.".
// The SNR bandwidth appears only when the mode has an SNR limit. Without an input level the line
// says so, and says that output power and SNR are not predicted.
std::string rfBudgetConditionsText(const ReceiverRequirementsConfig &config);
