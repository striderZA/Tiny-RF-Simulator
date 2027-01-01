#pragma once

#include "s_parameter_data.h"

#include <string>
#include <vector>

// Mismatch-aware 2-port S-parameter cascade analysis.
//
// Separate from the simulator's per-bin power Spectrum engines: this module reads complete
// 2-port S-parameter matrices (Touchstone files, or a component part JSON that names one),
// cascades them with standard power-wave scattering (Redheffer star product), and reports the
// 50-ohm termination conventions documented in docs/mismatch-analysis.md. Nothing here changes
// the existing power-budget or Network Analyzer results.
namespace mismatch_analysis {

// The reference impedance every S-parameter matrix is normalised to (SParameterData
// renormalises Touchstone files to it).
constexpr double kReferenceImpedanceOhm = 50.0;

// One row of a part definition's noise-parameter table. Gamma_opt is in the same 50-ohm
// reference plane as the part's S-parameters: noise factor for source reflection Gamma_S is
//   F(Gamma_S) = Fmin + (4 Rn / Z0) |Gamma_S - Gamma_opt|^2
//                  / ((1 - |Gamma_S|^2) |1 + Gamma_opt|^2).
struct NoiseParameterPoint {
    double frequency_Hz = 0.0;
    double fmin_dB = 0.0;
    double gamma_opt_magnitude = 0.0;
    double gamma_opt_angle_deg = 0.0;
    double rn_ohm = 0.0;
};

// One 2-port block in the chain. `has_s11`/`has_s22`/`has_s12` are false for a gain-only block
// (an idealized power model or S21 Profile): its missing reflection/feedback coefficients are
// treated as zero and every sweep point is flagged with missing_s11/missing_s22.
struct Block {
    std::string label;
    std::string source_path; // path the block was loaded from (part JSON or Touchstone file)
    std::string data_path;   // Touchstone file path when loaded through a part JSON
    bool from_part_json = false;
    SParameterData data;
    bool has_s11 = true;
    bool has_s22 = true;
    bool has_s12 = true;
    // Sorted by frequency. Empty when the source supplies no noise parameters.
    std::vector<NoiseParameterPoint> noise_parameters;
    std::vector<std::string> warnings;
    std::string error; // non-empty when the block cannot be used

    bool loaded() const { return error.empty() && data.loaded(); }
};

// Loads a Touchstone file (any path that is not .json) or a component part JSON (`.json`).
// A part JSON resolves its first `data_files[]` entry with `type == "s_parameters"` relative to
// the JSON folder (rejecting parent traversal or escapes), loads it through SParameterData, and
// reads the optional top-level `noise_parameters` array documented in docs/component-library.md.
// `label` defaults to the part number (part JSON) or the file stem.
Block loadBlock(const std::string &path, const std::string &label = {});

// Wraps already-loaded 2-port data. `has_reflection_data` is false for an in-memory gain-only
// response (SParameterData::gainProfile()). `label` defaults to the file stem of `source_path`.
Block makeBlock(const std::string &label, const std::string &source_path,
                const SParameterData &data, bool has_reflection_data = true,
                std::vector<NoiseParameterPoint> noise_parameters = {},
                std::vector<std::string> warnings = {});

// Builds a matched gain-only block from linear 20log10 gains on `frequencies_Hz` (positive,
// strictly ascending). Non-positive or non-finite gains become zero transmission. S11/S12/S22
// are zero placeholders and flagged missing.
Block makeGainBlock(const std::string &label, const std::string &source_path,
                    const std::vector<double> &frequencies_Hz,
                    const std::vector<double> &gains_linear);

// Evenly spaced analysis grid from start to stop inclusive, at least 2 points.
std::vector<double> linearGrid(double start_Hz, double stop_Hz, int points);

struct StageInfo {
    std::string label;
    std::string source_path;
    std::string data_path;
    bool from_part_json = false;
    bool has_s11 = false;
    bool has_s22 = false;
    bool has_noise_parameters = false;
    int num_ports = 0;
    double frequency_min_Hz = 0.0;
    double frequency_max_Hz = 0.0;
    double noise_min_Hz = 0.0;
    double noise_max_Hz = 0.0;
    std::vector<std::string> warnings;
    std::string error;
};

// Per-point flags. A flag is set whenever at least one block lacks the data, or its band does
// not cover the point. Out-of-band S-parameter and noise points still report edge-held values,
// matching SParameterData::interpolate(); missing reflection coefficients are treated as an
// ideal 50-ohm match for computation. Both cases are flagged, never silently applied.
struct PointFlags {
    bool missing_s11 = false;
    bool missing_s22 = false;
    bool out_of_band = false;
    bool noise_parameters_missing = false;
    bool noise_out_of_band = false;
    bool noise_unavailable = false; // zero transmission, singular noise chain, or bad source Z
    bool unstable = false;          // |S11| or |S22| >= 1 (VSWR/available gain undefined)
    bool cascade_singular = false;  // a star-product denominator vanished
};

// One frequency point's cascade metrics. All dB values are 10*log10 power ratios unless named
// return loss (which is -20*log10|Gamma|). NaN means unavailable; +/-infinity is a real limit
// (zero transmission, perfect match, or vanishing mismatch denominator).
struct PointResult {
    // Transducer power gain P_load/P_avail,source for 50-ohm source and 50-ohm load:
    // 10*log10(|S21_cascade|^2). This includes every interstage multiple reflection.
    double transducer_gain_dB = 0.0;
    // Available power gain for a 50-ohm source and a conjugate-matched output:
    // |S21|^2 / (1 - |S22|^2). NaN when |S22| >= 1 (unstable with conjugate match).
    double available_gain_dB = 0.0;
    // Available gain minus transducer gain: -10*log10(1 - |S22|^2), the output mismatch loss
    // against a 50-ohm load. 0 dB when the cascade output is matched.
    double mismatch_loss_dB = 0.0;
    // Sum of every block's own 10*log10(|S21_i|^2), the naive matched cascade gain.
    double forward_gain_sum_dB = 0.0;
    // Transducer gain minus forward_gain_sum_dB: negative is extra interstage mismatch loss,
    // positive is mismatch peaking. NaN when either term is not finite.
    double interstage_mismatch_dB = 0.0;
    // Input/output return loss at the cascade reference planes (Gamma_in = S11 with a 50-ohm
    // load, Gamma_out = S22 with a 50-ohm source).
    double input_return_loss_dB = 0.0;
    double output_return_loss_dB = 0.0;
    double input_vswr = 0.0;
    double output_vswr = 0.0;
    // Noise figure at the configured source impedance when every block supplies noise
    // parameters. NaN otherwise.
    double noise_figure_dB = 0.0;
    PointFlags flags;
};

struct Result {
    // False when at least one block failed to load, is not a 2-port, or no blocks were given;
    // then `points` is empty and `warnings` explains why.
    bool computable = false;
    std::vector<double> frequencies_Hz;
    std::vector<PointResult> points;
    std::vector<StageInfo> stages;
    std::vector<std::string> warnings;
};

// Cascades `blocks` in order on `frequencies_Hz` (positive, finite). Metrics use the 50-ohm
// reference conventions above; noise figure evaluates at the source impedance
// `source_resistance_ohm + j*source_reactance_ohm` (default 50 + j0 ohm).
Result cascade(const std::vector<Block> &blocks, const std::vector<double> &frequencies_Hz,
               double source_resistance_ohm = kReferenceImpedanceOhm,
               double source_reactance_ohm = 0.0);

} // namespace mismatch_analysis
