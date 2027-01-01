#include "rf_budget_cascade.h"

#include "adc_zone_model.h"
#include "common.h"
#include "frequency_plan.h"
#include "group_delay.h"
#include "nonlinear_model.h"
#include "sweep_response.h"
#include "touchstone_parser.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
// Below this cumulative gain a readout has no value (the Network Analyzer's floor).
constexpr double kGainFloor_dB = -100.0;

std::string formatFrequency(double hz);

RfBudgetSeries makeSeries(std::size_t count) {
    RfBudgetSeries series;
    series.values.assign(count, kNaN);
    series.reasons.assign(count, 0);
    return series;
}

RfBudgetSeries normalized(const RfBudgetSeries &source, std::size_t count) {
    RfBudgetSeries series = makeSeries(count);
    const std::size_t shared = std::min(count, source.values.size());
    for (std::size_t i = 0; i < shared; ++i) {
        series.values[i] = source.values[i];
        series.reasons[i] = i < source.reasons.size() ? source.reasons[i] : 0;
    }
    return series;
}

bool isSwitchType(std::string_view type) {
    return type == "rf_switch_spdt" || type == "rf_switch_spdt_2to1" ||
           type == "rf_switch_sp3t_1to3" || type == "rf_switch_sp3t_3to1" ||
           type == "rf_switch_sp4t_1to4" || type == "rf_switch_sp4t_4to1";
}

int declaredOutputCount(std::string_view type) {
    for (const auto &entry : rfBudgetStageTypes()) {
        if (entry.type == type)
            return entry.outputs;
    }
    return 1;
}

// Per-hop analytic phase-noise terms, constant across the sweep. `l_linear_by_blocker` is
// 10^(L(offset)/10) for one blocker; `phase_rad2` is the double-sideband mean-square phase
// error over that mixer's integration band.
struct HopPhaseNoise {
    bool has_profile = false;
    double phase_rad2 = 0.0;
    std::vector<double> l_linear_by_blocker;
};

// Friis and the reciprocal intercept sum for each point. The state that survives from one stage
// to the next carries the infinite no-transmission and the first missing-input reasons.
void fillPoint(std::vector<RfBudgetStageResult> &results, const std::vector<RfBudgetPathHop> &hops,
               std::size_t point, std::optional<double> input_level_dBm,
               std::uint16_t no_level_reason, std::optional<double> bandwidth_Hz,
               std::uint16_t no_bandwidth_reason, RfBudgetReasonTable &reasons,
               const std::vector<RfBudgetBlocker> &blockers,
               const std::vector<HopPhaseNoise> &hop_phase_noise,
               std::uint16_t no_phase_noise_reason, std::uint16_t no_blockers_reason,
               std::uint16_t no_reciprocal_bandwidth_reason) {
    double gain_before = 1.0; // product of the gains before the current stage
    double gain_sum_dB = 0.0;
    double f_previous = 1.0; // F_c of the previous stage
    double iip3_inv_mW = 0.0;
    double iip2_inv_sqrt = 0.0;
    bool gain_missing_before = false;
    std::uint16_t gain_missing_reason = 0;
    bool transmission = false;
    std::uint16_t transmission_reason = 0;
    std::uint16_t iip3_missing_reason = 0;
    std::uint16_t iip2_missing_reason = 0;
    const bool has_bandwidth = bandwidth_Hz && *bandwidth_Hz > 0.0;
    const double bandwidth_dB = has_bandwidth ? 10.0 * std::log10(*bandwidth_Hz) : 0.0;
    const double kT_dBm = 10.0 * std::log10(k * T) + 30.0; // -174 dBm/Hz at 290 K
    double phase_rad2_sum = 0.0;
    int phase_profile_count = 0;
    std::vector<double> blocker_l_linear_sum(blockers.size(), 0.0);

    for (std::size_t index = 0; index < results.size(); ++index) {
        RfBudgetStageResult &out = results[index];
        const double g = out.gain_dB.values[point];
        const std::uint16_t g_reason = out.gain_dB.reasons[point];
        const double nf = out.nf_dB.values[point];
        const std::uint16_t nf_reason = out.nf_dB.reasons[point];
        const double oip3 = out.oip3_dBm.values[point];
        const std::uint16_t oip3_reason = out.oip3_dBm.reasons[point];
        const double oip2 = out.oip2_dBm.values[point];
        const std::uint16_t oip2_reason = out.oip2_dBm.reasons[point];

        const bool g_missing = std::isnan(g);
        const bool g_stops = std::isinf(g) && g < 0.0;
        const bool nf_missing = std::isnan(nf);
        const bool oip3_missing = std::isnan(oip3);
        const bool oip3_linear = std::isinf(oip3) && oip3 > 0.0;
        const bool oip2_missing = std::isnan(oip2);
        const bool oip2_linear = std::isinf(oip2) && oip2 > 0.0;
        const bool now_transmission = transmission || g_stops;
        const std::uint16_t stop_reason = transmission ? transmission_reason : g_reason;

        // Cumulative gain: the dB sum; a missing gain stops every later sum at NaN; once a stage
        // passes no signal, the sum stays -inf for good.
        double cumulative_gain = kNaN;
        std::uint16_t cumulative_gain_reason = 0;
        if (now_transmission) {
            cumulative_gain = -kInf;
            cumulative_gain_reason = stop_reason;
        } else if (gain_missing_before || g_missing) {
            cumulative_gain = kNaN;
            cumulative_gain_reason = gain_missing_before ? gain_missing_reason : g_reason;
        } else {
            cumulative_gain = gain_sum_dB + g;
        }

        // Refer the delivered image density through the wanted pre-mixer gain.
        double image_term = 0.0;
        std::uint16_t image_reason = 0;
        double image_noise = kNaN;
        double image_frequency = kNaN;
        if (out.is_mixer) {
            const auto *image = hops[index].image_density_W_per_Hz;
            if (image)
                image_reason = image->reasons[point];
            if (!now_transmission && !gain_missing_before && std::isfinite(f_previous) &&
                std::isfinite(gain_before) && !image_reason) {
                const double scale = std::pow(10.0, -out.image_rejection_dB / 10.0);
                image_term = image ? image->values[point] / (k * T) / gain_before * scale
                                   : f_previous * scale;
                image_noise = 10.0 * std::log10(image_term);
            }
            const double f_in = out.input_frequency_Hz.values[point];
            if (std::isfinite(f_in))
                image_frequency = std::abs(2.0 * out.lo_freq_Hz - f_in);
        }

        // ADC alias-fold noise: the other covered Nyquist-zone preimages of the tone's output
        // bins, delivered as an output density (W/Hz) by the cascade route. Referred through
        // the stage gain and wanted prefix gain into the Friis noise factor.
        double fold_term = 0.0;
        std::uint16_t fold_reason = 0;
        double fold_noise = kNaN;
        if (out.is_adc && !now_transmission && !gain_missing_before && !g_missing &&
            std::isfinite(f_previous) && std::isfinite(gain_before)) {
            if (hops[index].fold_noise_reasons && point < hops[index].fold_noise_reasons->size())
                fold_reason = (*hops[index].fold_noise_reasons)[point];
            const auto *fold_series = hops[index].fold_noise_output_W;
            const double numerator = fold_series && point < fold_series->values.size()
                                         ? fold_series->values[point]
                                         : 0.0;
            if (!fold_reason && !(std::isfinite(numerator) && numerator >= 0.0))
                fold_reason = reasons.add("ADC fold noise is unavailable.");
            if (!fold_reason) {
                const double gain_linear = dbToLinear(g);
                if (gain_linear > 0.0) {
                    fold_term = numerator / (gain_linear * gain_before * k * T);
                    fold_noise = fold_term > 0.0 ? 10.0 * std::log10(fold_term) : -kInf;
                } else if (numerator > 0.0) {
                    fold_reason = g_reason;
                } else {
                    fold_noise = -kInf;
                }
            }
        }

        // Cumulative NF (Friis). The current stage's own gain is not an input, so a missing gain
        // here leaves this point's NF intact and only empties later stages.
        double cumulative_nf = kNaN;
        std::uint16_t cumulative_nf_reason = 0;
        double f_through = kNaN;
        if (now_transmission) {
            cumulative_nf = kInf;
            cumulative_nf_reason = stop_reason;
            f_through = kInf;
        } else if (gain_missing_before) {
            cumulative_nf = kNaN;
            cumulative_nf_reason = gain_missing_reason;
        } else if (nf_missing) {
            cumulative_nf = kNaN;
            cumulative_nf_reason = nf_reason;
        } else if (std::isnan(f_previous)) {
            cumulative_nf_reason = results[index - 1].cumulative_nf_dB.reasons[point];
        } else if (image_reason) {
            cumulative_nf_reason = image_reason;
        } else if (fold_reason) {
            cumulative_nf_reason = fold_reason;
        } else {
            const double f_stage = std::pow(10.0, nf / 10.0);
            const double f_total =
                f_previous + (f_stage - 1.0) / gain_before + image_term + fold_term;
            if (f_total > 0.0 && !std::isnan(f_total)) {
                f_through = f_total;
                cumulative_nf = 10.0 * std::log10(f_total);
            } else {
                cumulative_nf_reason = nf_reason;
            }
        }

        // Input-referred IIP3: 1/IIP3 = sum of G_through/OIP3 over nonlinear stages. Linear
        // stages contribute nothing and leave the total at +inf with a stated reason.
        double cumulative_iip3 = kNaN;
        std::uint16_t cumulative_iip3_reason = 0;
        if (std::isnan(iip3_inv_mW)) {
            cumulative_iip3_reason = iip3_missing_reason;
        } else if (oip3_missing) {
            iip3_inv_mW = kNaN;
            iip3_missing_reason = oip3_reason;
            cumulative_iip3_reason = iip3_missing_reason;
        } else if (oip3_linear) {
            const std::uint16_t reason =
                reasons.add("No nonlinear stage up to '" + out.stage + "'.");
            cumulative_iip3 = iip3_inv_mW > 0.0 ? 10.0 * std::log10(1.0 / iip3_inv_mW) : kInf;
            cumulative_iip3_reason = iip3_inv_mW > 0.0 ? 0 : reason;
        } else if (!now_transmission && (gain_missing_before || g_missing)) {
            iip3_inv_mW = kNaN;
            iip3_missing_reason = gain_missing_before ? gain_missing_reason : g_reason;
            cumulative_iip3_reason = iip3_missing_reason;
        } else {
            if (!now_transmission) {
                const double gain_through = gain_before * std::pow(10.0, g / 10.0);
                const double oip3_mW = std::pow(10.0, oip3 / 10.0);
                iip3_inv_mW += gain_through / oip3_mW;
            }
            const std::uint16_t reason =
                reasons.add("No nonlinear stage up to '" + out.stage + "'.");
            cumulative_iip3 = iip3_inv_mW > 0.0 ? 10.0 * std::log10(1.0 / iip3_inv_mW) : kInf;
            cumulative_iip3_reason = iip3_inv_mW > 0.0 ? 0 : reason;
        }

        // Input-referred IIP2: 1/sqrt(IIP2) = sum of sqrt(G_through/OIP2). G_through includes the
        // current stage's gain, matching the intercept the stage reports at its own output.
        double cumulative_iip2 = kNaN;
        std::uint16_t cumulative_iip2_reason = 0;
        if (std::isnan(iip2_inv_sqrt)) {
            cumulative_iip2_reason = iip2_missing_reason;
        } else if (oip2_missing) {
            iip2_inv_sqrt = kNaN;
            iip2_missing_reason = oip2_reason;
            cumulative_iip2_reason = iip2_missing_reason;
        } else if (oip2_linear) {
            const std::uint16_t reason =
                reasons.add("No nonlinear stage up to '" + out.stage + "'.");
            cumulative_iip2 = iip2_inv_sqrt > 0.0 ? -20.0 * std::log10(iip2_inv_sqrt) : kInf;
            cumulative_iip2_reason = iip2_inv_sqrt > 0.0 ? 0 : reason;
        } else if (!now_transmission && (gain_missing_before || g_missing)) {
            iip2_inv_sqrt = kNaN;
            iip2_missing_reason = gain_missing_before ? gain_missing_reason : g_reason;
            cumulative_iip2_reason = iip2_missing_reason;
        } else {
            if (!now_transmission) {
                const double gain_through = gain_before * std::pow(10.0, g / 10.0);
                const double oip2_mW = std::pow(10.0, oip2 / 10.0);
                iip2_inv_sqrt += std::sqrt(gain_through / oip2_mW);
            }
            const std::uint16_t reason =
                reasons.add("No nonlinear stage up to '" + out.stage + "'.");
            cumulative_iip2 = iip2_inv_sqrt > 0.0 ? -20.0 * std::log10(iip2_inv_sqrt) : kInf;
            cumulative_iip2_reason = iip2_inv_sqrt > 0.0 ? 0 : reason;
        }

        // Signal level at this stage's output.
        double level = kNaN;
        std::uint16_t level_reason = 0;
        if (!input_level_dBm) {
            level_reason = no_level_reason;
        } else if (now_transmission) {
            level = -kInf;
            level_reason = stop_reason;
        } else if (std::isnan(cumulative_gain)) {
            level_reason = cumulative_gain_reason;
        } else {
            level = *input_level_dBm + cumulative_gain;
        }

        // Only a TX antenna radiates the stage output. RX antenna levels remain ordinary
        // circuit-side received power and are never reported as EIRP.
        double eirp = kNaN;
        std::uint16_t eirp_reason = 0;
        if (out.is_antenna) {
            eirp = level;
            eirp_reason = level_reason;
        }
        // This stage's share of the path noise is filled after the whole path is known: its
        // denominator is the finished total, not the running cumulative NF.
        const double share = kNaN;
        const std::uint16_t share_reason = 0;

        // Headroom to this stage's 1 dB compression point; the law is the engine's own.
        double headroom = kNaN;
        std::uint16_t headroom_reason = 0;
        if (!input_level_dBm) {
            headroom_reason = no_level_reason;
        } else if (now_transmission) {
            headroom = kInf;
            headroom_reason = stop_reason;
        } else if (std::isnan(level)) {
            headroom_reason = level_reason;
        } else if (oip3_missing || oip3_linear) {
            headroom_reason = oip3_reason;
        } else {
            headroom = NonlinearModel::outputLevelForCompression_dBm(oip3, 1.0) - level;
            if (std::isnan(headroom))
                headroom_reason = oip3_reason;
        }

        // Receiver figures of merit. The bandwidth is the mode's SNR bandwidth; without one the
        // noise floor and every figure derived from it have no value and carry that reason.
        double noise_floor = kNaN;
        std::uint16_t noise_floor_reason = 0;
        if (!has_bandwidth) {
            noise_floor_reason = no_bandwidth_reason;
        } else if (std::isnan(cumulative_nf)) {
            noise_floor_reason = cumulative_nf_reason;
        } else {
            noise_floor = kT_dBm + bandwidth_dB + cumulative_nf;
        }
        const double mds = noise_floor;
        const std::uint16_t mds_reason = noise_floor_reason;

        double oip3_out = kNaN;
        std::uint16_t oip3_out_reason = 0;
        if (now_transmission) {
            oip3_out = -kInf;
            oip3_out_reason = stop_reason;
        } else if (std::isnan(cumulative_iip3)) {
            oip3_out_reason = cumulative_iip3_reason;
        } else if (std::isnan(cumulative_gain)) {
            oip3_out_reason = cumulative_gain_reason;
        } else {
            oip3_out = cumulative_iip3 + cumulative_gain;
            if (std::isinf(oip3_out) && oip3_out > 0.0)
                oip3_out_reason = cumulative_iip3_reason;
        }

        double p1db_out = kNaN;
        std::uint16_t p1db_out_reason = 0;
        if (std::isnan(oip3_out)) {
            p1db_out_reason = oip3_out_reason;
        } else if (std::isinf(oip3_out) && oip3_out > 0.0) {
            p1db_out = kInf;
            p1db_out_reason = oip3_out_reason;
        } else {
            p1db_out = NonlinearModel::outputLevelForCompression_dBm(oip3_out, 1.0);
            if (std::isnan(p1db_out))
                p1db_out_reason = oip3_out_reason;
        }

        double sfdr = kNaN;
        double dr3 = kNaN;
        std::uint16_t dynamic_range_reason = 0;
        if (!has_bandwidth) {
            dynamic_range_reason = no_bandwidth_reason;
        } else if (std::isnan(noise_floor)) {
            dynamic_range_reason = noise_floor_reason;
        } else if (std::isnan(cumulative_iip3)) {
            dynamic_range_reason = cumulative_iip3_reason;
        } else if (std::isinf(cumulative_iip3) && cumulative_iip3 > 0.0) {
            dynamic_range_reason = cumulative_iip3_reason;
        } else {
            sfdr = (2.0 / 3.0) * (cumulative_iip3 - noise_floor);
            dr3 = sfdr;
        }

        double dr2 = kNaN;
        std::uint16_t dr2_reason = 0;
        if (!has_bandwidth) {
            dr2_reason = no_bandwidth_reason;
        } else if (std::isnan(noise_floor)) {
            dr2_reason = noise_floor_reason;
        } else if (std::isnan(cumulative_iip2)) {
            dr2_reason = cumulative_iip2_reason;
        } else if (std::isinf(cumulative_iip2) && cumulative_iip2 > 0.0) {
            dr2_reason = cumulative_iip2_reason;
        } else {
            dr2 = 0.5 * (cumulative_iip2 - noise_floor);
        }

        // Analytic LO phase noise: phase errors from every phase-noise mixer add in mean
        // square, and reciprocal mixing contributions from every blocker and mixer add in
        // linear power. The floor is referred to this stage's output through its cumulative
        // gain; blockers are budget-input tones and follow the wanted-channel gain.
        if (index < hop_phase_noise.size() && hop_phase_noise[index].has_profile) {
            ++phase_profile_count;
            phase_rad2_sum += hop_phase_noise[index].phase_rad2;
            for (std::size_t blocker = 0;
                 blocker < blockers.size() && blocker < blocker_l_linear_sum.size(); ++blocker) {
                if (blocker < hop_phase_noise[index].l_linear_by_blocker.size())
                    blocker_l_linear_sum[blocker] +=
                        hop_phase_noise[index].l_linear_by_blocker[blocker];
            }
        }
        double phase_noise_snr = kNaN;
        std::uint16_t phase_noise_snr_reason = 0;
        if (phase_profile_count == 0) {
            phase_noise_snr_reason = no_phase_noise_reason;
        } else if (phase_rad2_sum > 0.0) {
            phase_noise_snr = -10.0 * std::log10(phase_rad2_sum);
        } else {
            phase_noise_snr = kInf;
        }

        double reciprocal_floor = kNaN;
        std::uint16_t reciprocal_floor_reason = 0;
        if (phase_profile_count == 0) {
            reciprocal_floor_reason = no_phase_noise_reason;
        } else if (blockers.empty()) {
            reciprocal_floor_reason = no_blockers_reason;
        } else if (!has_bandwidth) {
            reciprocal_floor_reason = no_reciprocal_bandwidth_reason;
        } else if (std::isnan(cumulative_gain)) {
            reciprocal_floor_reason = cumulative_gain_reason;
        } else {
            double mixing_linear = 0.0;
            for (std::size_t blocker = 0;
                 blocker < blockers.size() && blocker < blocker_l_linear_sum.size(); ++blocker) {
                mixing_linear += std::pow(10.0, blockers[blocker].level_dBm / 10.0) *
                                 blocker_l_linear_sum[blocker];
            }
            if (mixing_linear > 0.0 && std::isfinite(mixing_linear)) {
                reciprocal_floor =
                    10.0 * std::log10(mixing_linear) + cumulative_gain + bandwidth_dB;
            } else {
                reciprocal_floor_reason = no_blockers_reason;
            }
        }

        out.cumulative_gain_dB.values[point] = cumulative_gain;
        out.cumulative_gain_dB.reasons[point] = cumulative_gain_reason;
        out.cumulative_nf_dB.values[point] = cumulative_nf;
        out.cumulative_nf_dB.reasons[point] = cumulative_nf_reason;
        out.cumulative_iip3_dBm.values[point] = cumulative_iip3;
        out.cumulative_iip3_dBm.reasons[point] = cumulative_iip3_reason;
        out.cumulative_iip2_dBm.values[point] = cumulative_iip2;
        out.cumulative_iip2_dBm.reasons[point] = cumulative_iip2_reason;
        out.level_dBm.values[point] = level;
        out.level_dBm.reasons[point] = level_reason;
        out.eirp_dBm.values[point] = eirp;
        out.eirp_dBm.reasons[point] = eirp_reason;
        out.nf_share_percent.values[point] = share;
        out.nf_share_percent.reasons[point] = share_reason;
        out.p1db_headroom_dB.values[point] = headroom;
        out.p1db_headroom_dB.reasons[point] = headroom_reason;
        out.noise_floor_dBm.values[point] = noise_floor;
        out.noise_floor_dBm.reasons[point] = noise_floor_reason;
        out.mds_dBm.values[point] = mds;
        out.mds_dBm.reasons[point] = mds_reason;
        out.sfdr_dB.values[point] = sfdr;
        out.sfdr_dB.reasons[point] = dynamic_range_reason;
        out.dr2_dB.values[point] = dr2;
        out.dr2_dB.reasons[point] = dr2_reason;
        out.dr3_dB.values[point] = dr3;
        out.dr3_dB.reasons[point] = dynamic_range_reason;
        out.oip3_out_dBm.values[point] = oip3_out;
        out.oip3_out_dBm.reasons[point] = oip3_out_reason;
        out.p1db_out_dBm.values[point] = p1db_out;
        out.p1db_out_dBm.reasons[point] = p1db_out_reason;
        out.image_frequency_Hz.values[point] = image_frequency;
        out.image_noise_dB.values[point] = image_noise;
        out.image_noise_dB.reasons[point] = image_reason;
        out.fold_noise_dB.values[point] = fold_noise;
        out.fold_noise_dB.reasons[point] = fold_reason;
        out.phase_noise_snr_dB.values[point] = phase_noise_snr;
        out.phase_noise_snr_dB.reasons[point] = phase_noise_snr_reason;
        out.reciprocal_mixing_floor_dBm.values[point] = reciprocal_floor;
        out.reciprocal_mixing_floor_dBm.reasons[point] = reciprocal_floor_reason;

        // Advance the cascade state.
        if (now_transmission) {
            if (!transmission) {
                transmission = true;
                transmission_reason = g_reason;
            }
            gain_before = 0.0;
            gain_sum_dB = -kInf;
            f_previous = kInf;
        } else {
            if (g_missing && !gain_missing_before) {
                gain_missing_before = true;
                gain_missing_reason = g_reason;
            }
            gain_before = gain_missing_before ? kNaN : gain_before * std::pow(10.0, g / 10.0);
            gain_sum_dB = cumulative_gain;
            f_previous = f_through;
        }
    }

    // NF share against the finished path total. A path that adds no noise, a missing total, or a
    // stage that already lost the signal carries a reason instead of a bare NaN.
    const double total_nf_dB = results.back().cumulative_nf_dB.values[point];
    const std::uint16_t total_nf_reason = results.back().cumulative_nf_dB.reasons[point];
    gain_before = 1.0;
    gain_missing_before = false;
    gain_missing_reason = 0;
    transmission = false;
    transmission_reason = 0;
    for (std::size_t index = 0; index < results.size(); ++index) {
        RfBudgetStageResult &out = results[index];
        const double g = out.gain_dB.values[point];
        const std::uint16_t g_reason = out.gain_dB.reasons[point];
        const double nf = out.nf_dB.values[point];
        const std::uint16_t nf_reason = out.nf_dB.reasons[point];
        const bool g_missing = std::isnan(g);
        const bool g_stops = std::isinf(g) && g < 0.0;
        const bool now_transmission = transmission || g_stops;
        const std::uint16_t stop_reason = transmission ? transmission_reason : g_reason;

        double share = kNaN;
        std::uint16_t share_reason = 0;
        if (std::isnan(total_nf_dB) || std::isinf(total_nf_dB)) {
            share_reason = total_nf_reason;
        } else if (total_nf_dB == 0.0) {
            share_reason = reasons.add("The path adds no noise.");
        } else if (now_transmission) {
            share_reason = stop_reason;
        } else if (gain_missing_before) {
            share_reason = gain_missing_reason;
        } else if (std::isnan(nf)) {
            share_reason = nf_reason;
        } else {
            const double f_stage = std::pow(10.0, nf / 10.0);
            const double image_dB = out.image_noise_dB.values[point];
            const double image = std::isnan(image_dB) ? 0.0 : std::pow(10.0, image_dB / 10.0);
            const double fold_dB = out.fold_noise_dB.values[point];
            const double fold = std::isnan(fold_dB) ? 0.0 : std::pow(10.0, fold_dB / 10.0);
            const double denominator = std::pow(10.0, total_nf_dB / 10.0) - 1.0;
            const double numerator = (f_stage - 1.0) / gain_before + image + fold;
            if (denominator > 0.0 && std::isfinite(numerator))
                share = 100.0 * numerator / denominator;
            else
                share_reason = reasons.add("The path adds no noise.");
        }
        out.nf_share_percent.values[point] = share;
        out.nf_share_percent.reasons[point] = share_reason;

        if (now_transmission) {
            if (!transmission) {
                transmission = true;
                transmission_reason = g_reason;
            }
            gain_before = 0.0;
        } else {
            if (g_missing && !gain_missing_before) {
                gain_missing_before = true;
                gain_missing_reason = g_reason;
            }
            gain_before = gain_missing_before ? kNaN : gain_before * std::pow(10.0, g / 10.0);
        }
    }
}

} // namespace

std::vector<RfBudgetStageResult> cascadeRfBudgetPath(const std::vector<RfBudgetPathHop> &hops,
                                                     std::optional<double> input_level_dBm,
                                                     std::string_view mode_name,
                                                     RfBudgetReasonTable &reasons,
                                                     std::optional<double> bandwidth_Hz,
                                                     const std::vector<RfBudgetBlocker> &blockers) {
    std::vector<RfBudgetStageResult> results;
    if (hops.empty())
        return results;

    std::size_t point_count = 0;
    for (const auto &hop : hops) {
        if (!hop.response)
            continue;
        if (hop.output_port >= 0 &&
            static_cast<std::size_t>(hop.output_port) < hop.response->gain_dB.size()) {
            point_count = std::max(
                point_count,
                hop.response->gain_dB[static_cast<std::size_t>(hop.output_port)].values.size());
        }
    }

    results.reserve(hops.size());
    for (const auto &hop : hops) {
        RfBudgetStageResult result;
        result.input_port = hop.input_port;
        result.output_port = hop.output_port;
        result.plane = hop.plane;
        result.gain_dB = makeSeries(point_count);
        result.nf_dB = makeSeries(point_count);
        result.input_frequency_Hz = makeSeries(point_count);
        result.image_frequency_Hz = makeSeries(point_count);
        result.image_noise_dB = makeSeries(point_count);
        result.nyquist_zone = makeSeries(point_count);
        result.adc_output_frequency_Hz = makeSeries(point_count);
        result.spectral_inversion = makeSeries(point_count);
        result.alias_collision = makeSeries(point_count);
        result.fold_noise_dB = makeSeries(point_count);
        result.oip3_dBm = makeSeries(point_count);
        result.oip2_dBm = makeSeries(point_count);
        result.eirp_dBm = makeSeries(point_count);
        result.cumulative_gain_dB = makeSeries(point_count);
        result.cumulative_nf_dB = makeSeries(point_count);
        result.cumulative_iip3_dBm = makeSeries(point_count);
        result.cumulative_iip2_dBm = makeSeries(point_count);
        result.level_dBm = makeSeries(point_count);
        result.nf_share_percent = makeSeries(point_count);
        result.p1db_headroom_dB = makeSeries(point_count);
        result.noise_floor_dBm = makeSeries(point_count);
        result.mds_dBm = makeSeries(point_count);
        result.sfdr_dB = makeSeries(point_count);
        result.dr2_dB = makeSeries(point_count);
        result.dr3_dB = makeSeries(point_count);
        result.oip3_out_dBm = makeSeries(point_count);
        result.p1db_out_dBm = makeSeries(point_count);
        result.phase_noise_snr_dB = makeSeries(point_count);
        result.reciprocal_mixing_floor_dBm = makeSeries(point_count);
        if (hop.response) {
            result.stage = hop.response->stage;
            result.is_mixer = hop.response->is_mixer;
            result.lo_freq_Hz = hop.response->lo_freq_Hz;
            result.image_rejection_dB = hop.response->image_rejection_dB;
            result.sideband = hop.response->sideband;
            result.spur_mode = hop.response->spur_mode;
            result.spur_order_limit = hop.response->spur_order_limit;
            result.lo_if_isolation_dB = hop.response->lo_if_isolation_dB;
            result.rf_if_isolation_dB = hop.response->rf_if_isolation_dB;
            result.has_phase_noise_profile = hop.response->has_phase_noise_profile;
            const std::size_t port = static_cast<std::size_t>(hop.output_port);
            if (hop.output_port >= 0 && port < hop.response->gain_dB.size())
                result.gain_dB = normalized(hop.response->gain_dB[port], point_count);
            if (hop.output_port >= 0 && port < hop.response->nf_dB.size())
                result.nf_dB = normalized(hop.response->nf_dB[port], point_count);
            result.oip3_dBm = normalized(hop.response->oip3_dBm, point_count);
            result.oip2_dBm = normalized(hop.response->oip2_dBm, point_count);
            result.is_antenna = hop.response->is_antenna;
            result.is_adc = hop.response->is_adc;
            if (result.is_adc) {
                result.nyquist_zone = normalized(hop.response->nyquist_zone, point_count);
                result.adc_output_frequency_Hz =
                    normalized(hop.response->adc_output_frequency_Hz, point_count);
                result.spectral_inversion =
                    normalized(hop.response->spectral_inversion, point_count);
                result.alias_collision = normalized(hop.response->alias_collision, point_count);
            }
        }
        const std::size_t frequency_count = std::min(point_count, hop.input_frequencies_Hz.size());
        for (std::size_t i = 0; i < frequency_count; ++i) {
            result.input_frequency_Hz.values[i] = hop.input_frequencies_Hz[i];
            result.input_frequency_Hz.reasons[i] = 0;
        }
        results.push_back(std::move(result));
    }

    const std::uint16_t no_level_reason =
        input_level_dBm ? 0
                        : reasons.add("Mode '" + std::string(mode_name) + "' has no input level.");
    const std::uint16_t no_bandwidth_reason =
        bandwidth_Hz
            ? 0
            : reasons.add("Mode '" + std::string(mode_name) +
                          "' has no SNR bandwidth; MDS and dynamic range are not predicted.");
    const std::uint16_t no_phase_noise_reason =
        reasons.add("No mixer on this path has an LO phase-noise profile.");
    const std::uint16_t no_blockers_reason = reasons.add("The budget has no phase-noise blockers.");
    const std::uint16_t no_reciprocal_bandwidth_reason =
        reasons.add("Mode '" + std::string(mode_name) +
                    "' has no SNR bandwidth; reciprocal mixing is not predicted.");

    std::vector<RfBudgetBlocker> valid_blockers;
    for (const RfBudgetBlocker &blocker : blockers) {
        if (std::isfinite(blocker.offset_Hz) && blocker.offset_Hz > 0.0 &&
            std::isfinite(blocker.level_dBm))
            valid_blockers.push_back(blocker);
    }
    std::vector<HopPhaseNoise> hop_phase_noise(hops.size());
    for (std::size_t index = 0; index < hops.size(); ++index) {
        const RfBudgetStageResponse *response = hops[index].response;
        if (!response || !response->is_mixer || !response->has_phase_noise_profile)
            continue;
        const auto &mask = response->phase_noise_mask;
        if (mask.points.empty() || !mask.valid())
            continue;
        const double low_Hz = response->phase_noise_low_Hz;
        const double high_Hz = response->phase_noise_high_Hz;
        if (!std::isfinite(low_Hz) || !(low_Hz > 0.0) || !std::isfinite(high_Hz) ||
            !(high_Hz > low_Hz))
            continue;
        HopPhaseNoise &info = hop_phase_noise[index];
        info.has_profile = true;
        info.phase_rad2 = phase_noise::integratedPhaseRad2(mask, low_Hz, high_Hz);
        for (const RfBudgetBlocker &blocker : valid_blockers) {
            const double level = phase_noise::spotNoise_dBcPerHz(mask, blocker.offset_Hz);
            info.l_linear_by_blocker.push_back(std::pow(10.0, level / 10.0));
        }
    }

    for (std::size_t point = 0; point < point_count; ++point)
        fillPoint(results, hops, point, input_level_dBm, no_level_reason, bandwidth_Hz,
                  no_bandwidth_reason, reasons, valid_blockers, hop_phase_noise,
                  no_phase_noise_reason, no_blockers_reason, no_reciprocal_bandwidth_reason);
    return results;
}

void floorRfBudgetReadouts(std::vector<RfBudgetStageResult> &stages, RfBudgetReasonTable &reasons) {
    for (RfBudgetStageResult &out : stages) {
        for (std::size_t point = 0; point < out.cumulative_gain_dB.values.size(); ++point) {
            const double gain = out.cumulative_gain_dB.values[point];
            if (!std::isfinite(gain) || gain >= kGainFloor_dB)
                continue;
            const std::uint16_t reason =
                reasons.add("Output of '" + out.stage + "' is below -100 dB here.");
            // A value that is already blank keeps the reason it has.
            const auto blank = [point, reason](RfBudgetSeries &series) {
                if (!std::isfinite(series.values[point]))
                    return;
                series.values[point] = kNaN;
                series.reasons[point] = reason;
            };
            blank(out.cumulative_gain_dB);
            blank(out.cumulative_nf_dB);
            blank(out.level_dBm);
            blank(out.p1db_headroom_dB);
            blank(out.noise_floor_dBm);
            blank(out.mds_dBm);
            blank(out.sfdr_dB);
            blank(out.dr2_dB);
            blank(out.dr3_dB);
            blank(out.oip3_out_dBm);
            blank(out.p1db_out_dBm);
            blank(out.image_noise_dB);
            blank(out.fold_noise_dB);
            blank(out.phase_noise_snr_dB);
            blank(out.reciprocal_mixing_floor_dBm);
            blank(out.eirp_dBm);
        }
    }
}

RfBudgetOutputFigures summarizeRfBudgetFigures(const RfBudgetCascade &cascade,
                                               const ReceiverRequirementsConfig &config) {
    RfBudgetOutputFigures figures;
    if (cascade.stages.empty())
        return figures;
    const RfBudgetStageResult &last = cascade.stages.back();
    const auto scan = [&](const RfBudgetSeries &series, RfBudgetFigureRange &range) {
        const std::size_t count = std::min({series.values.size(), cascade.frequencies_Hz.size()});
        for (std::size_t i = 0; i < count; ++i) {
            const double frequency = cascade.frequencies_Hz[i];
            const double value = series.values[i];
            if (!std::isfinite(frequency) || frequency < config.band_start_Hz ||
                frequency > config.band_stop_Hz || !std::isfinite(value))
                continue;
            if (!range.minimum || value < *range.minimum)
                range.minimum = value;
            if (!range.maximum || value > *range.maximum)
                range.maximum = value;
        }
    };
    scan(last.noise_floor_dBm, figures.noise_floor_dBm);
    scan(last.mds_dBm, figures.mds_dBm);
    scan(last.sfdr_dB, figures.sfdr_dB);
    scan(last.dr2_dB, figures.dr2_dB);
    scan(last.dr3_dB, figures.dr3_dB);
    scan(last.oip3_out_dBm, figures.oip3_out_dBm);
    scan(last.p1db_out_dBm, figures.p1db_out_dBm);
    scan(last.phase_noise_snr_dB, figures.phase_noise_snr_dB);
    scan(last.reciprocal_mixing_floor_dBm, figures.reciprocal_mixing_floor_dBm);
    scan(last.eirp_dBm, figures.eirp_dBm);
    const double ripple =
        rf_dsp::bandRippleDb(last.cumulative_gain_dB.values, cascade.frequencies_Hz,
                             config.band_start_Hz, config.band_stop_Hz);
    if (std::isfinite(ripple))
        figures.gain_ripple_dB = ripple;
    return figures;
}

namespace {

// A stage response depends on the plane frequencies it is evaluated on, not only its port: the
// same stage could be reached through two different conversions in one mode.
using RfBudgetResponseKey = std::tuple<std::size_t, int, std::vector<double>>;

struct RouteState {
    const RfBudget &budget;
    const std::map<std::string, std::map<std::string, double>> &overrides;
    RfBudgetStageEvaluator &evaluator;
    const std::vector<double> &grid;
    const ReceiverRequirementsConfig &config;
    std::optional<double> input_level_dBm;
    std::string_view mode_name;
    RfBudgetReasonTable &reasons;
    std::map<RfBudgetResponseKey, RfBudgetStageResponse> responses;
    std::vector<char> done;
    std::vector<std::uint16_t> blocked_reason; // first blocked reason per output; 0 if none
    std::vector<RfBudgetCascade> cascades;
    std::vector<RfBudgetUnreachedOutput> unreached;
    // Conversion-noise series keyed by the target stage's response. Within a mode a reached
    // stage has one selected input prefix, so every output downstream shares them.
    struct ConversionNoise {
        RfBudgetSeries image_density_W_per_Hz; // mixer target
        RfBudgetSeries fold_noise_output_W;    // ADC target
        std::vector<std::uint16_t> fold_noise_reasons;
    };
    std::map<const RfBudgetStageResponse *, ConversionNoise> conversion_noise;
};

struct PrefixNoiseValue {
    double density_W_per_Hz = 0.0;
    std::uint16_t reason = 0;
};

const RfBudgetStage *budgetStageFor(const RouteState &state, const std::string &name) {
    for (const RfBudgetStage &stage : state.budget.stages) {
        if (stage.name == name)
            return &stage;
    }
    return nullptr;
}

const std::map<std::string, double> *overridesFor(const RouteState &state,
                                                  const std::string &name) {
    const auto it = state.overrides.find(name);
    return it == state.overrides.end() ? nullptr : &it->second;
}

double frequencyTolerance(double a, double b) {
    return 64.0 * std::numeric_limits<double>::epsilon() *
           std::max({1.0, std::abs(a), std::abs(b)});
}

std::vector<double> uniqueSortedFrequencies(std::vector<double> values) {
    std::vector<double> finite;
    finite.reserve(values.size());
    for (const double f : values)
        if (std::isfinite(f))
            finite.push_back(f);
    std::sort(finite.begin(), finite.end());
    std::vector<double> unique;
    unique.reserve(finite.size());
    for (const double f : finite) {
        if (!unique.empty() && std::abs(f - unique.back()) <= frequencyTolerance(f, unique.back()))
            continue;
        unique.push_back(f);
    }
    return unique;
}

std::ptrdiff_t findFrequencyIndex(const std::vector<double> &frequencies, double f) {
    if (!std::isfinite(f))
        return -1;
    auto it = std::lower_bound(frequencies.begin(), frequencies.end(), f);
    const auto check = [&](std::vector<double>::const_iterator candidate) -> std::ptrdiff_t {
        if (candidate == frequencies.end())
            return -1;
        if (std::abs(*candidate - f) > frequencyTolerance(*candidate, f))
            return -1;
        return static_cast<std::ptrdiff_t>(candidate - frequencies.begin());
    };
    if (it != frequencies.end()) {
        const auto at = check(it);
        if (at >= 0)
            return at;
    }
    if (it != frequencies.begin())
        return check(it - 1);
    return -1;
}

// The simulator's default source grid spans [MIN_FREQ, MAX_FREQ], and the live ADC folds
// every Nyquist-zone preimage inside that span. The budget uses the same full coverage so a
// band inside one zone still folds the mirror zones, widened to the budget grid when larger.
double adcCoverageLimit(const RfBudgetPathHop &hop) {
    double limit = std::max(std::abs(MIN_FREQ), std::abs(MAX_FREQ));
    for (const double f : hop.input_frequencies_Hz)
        if (std::isfinite(f))
            limit = std::max(limit, std::abs(f));
    return limit;
}

// The ADC output band is the half-open decimated band [-Fs/(2D), Fs/(2D)). A frequency
// outside it has no ADC output bin: the inverse map has no preimage and the forward noise
// density there is zero (an ideal band-limited output), never a wrapped in-band bin.
bool adcOutputInBand(const RfBudgetAdcModel &model, double f_Hz) {
    if (!(model.fs_Hz > 0.0) || !(model.decimation > 0.0) || !std::isfinite(f_Hz))
        return false;
    const double output_edge = model.fs_Hz / (2.0 * model.decimation);
    const double tol = std::max(model.fs_Hz * 1e-12, 1e-6);
    return f_Hz >= -output_edge - tol && f_Hz < output_edge - tol;
}

double seriesValueAt(const RfBudgetSeries &series, std::size_t point) {
    if (point < series.values.size() && std::isfinite(series.values[point]))
        return series.values[point];
    for (const double value : series.values)
        if (std::isfinite(value))
            return value;
    return kNaN;
}

// Backward alias/image preimages of `output` through one hop's frequency conversion.
std::vector<double> inverseHopFrequencies(const RfBudgetPathHop &hop, std::vector<double> output) {
    const RfBudgetStageResponse &response = *hop.response;
    if (response.is_mixer) {
        const double lo = response.lo_freq_Hz;
        std::vector<double> preimages;
        preimages.reserve(output.size() * 2);
        for (const double f_out : output) {
            if (!std::isfinite(f_out))
                continue;
            const double magnitude = std::abs(f_out);
            const double lower = std::abs(lo - magnitude);
            const double upper = lo + magnitude;
            preimages.push_back(lower);
            if (std::abs(upper - lower) > frequencyTolerance(lower, upper))
                preimages.push_back(upper);
        }
        return preimages;
    }
    if (response.is_adc) {
        const RfBudgetAdcModel &model = response.adc_model;
        if (!(model.fs_Hz > 0.0) || !(model.decimation > 0.0))
            return {};
        const adc_zone::DecimatorResponse decimator = adc_zone::makeDecimatorResponse(
            model.fs_Hz, model.decimation, model.decimation_filter, model.decimation_stopband_dB,
            model.decimation_transition_Hz);
        const double coverage = adcCoverageLimit(hop);
        const double half_fs = model.fs_Hz / 2.0;
        const double fold_Hz = model.fs_Hz / model.decimation;
        const double nco_Hz = model.nco_fs_fraction * model.fs_Hz;
        std::vector<double> preimages;
        for (const double f_out : output) {
            if (!adcOutputInBand(model, f_out))
                continue;
            const int k_lo = static_cast<int>(std::floor((-half_fs - f_out) / fold_Hz));
            const int k_hi = static_cast<int>(std::ceil((half_fs - f_out) / fold_Hz));
            for (int k = k_lo; k <= k_hi; ++k) {
                const double g = f_out + k * fold_Hz;
                if (g < -half_fs || g >= half_fs)
                    continue;
                if (!(decimator.powerGain(g) > 0.0))
                    continue;
                const double f_base = g + nco_Hz;
                const int m_max =
                    static_cast<int>(std::ceil((coverage + std::abs(f_base)) / model.fs_Hz));
                for (int m = -m_max; m <= m_max; ++m) {
                    const double f_pre = f_base + m * model.fs_Hz;
                    if (std::abs(f_pre) > coverage)
                        continue;
                    preimages.push_back(std::abs(f_pre));
                }
            }
        }
        return preimages;
    }
    return output;
}

// The noise density delivered at the input of the stage at hops[cut] for one budget point's
// target frequencies, from the 290 K source and every stage-added noise of the prefix hops
// [0, cut). Mixers convert both sidebands with their image rejection on the side opposite the
// point's wanted sideband; ADCs fold every covered Nyquist-zone preimage of each output
// frequency and add their internal noise. Returns one value per target frequency.
std::vector<PrefixNoiseValue> prefixNoiseBatch(RouteState &state,
                                               const std::vector<RfBudgetPathHop> &hops,
                                               std::size_t cut, std::size_t point,
                                               const std::vector<double> &target_frequencies) {
    std::vector<PrefixNoiseValue> result(target_frequencies.size());
    if (target_frequencies.empty())
        return result;
    if (cut == 0) {
        for (auto &value : result)
            value.density_W_per_Hz = k * T;
        return result;
    }

    std::vector<std::vector<double>> required(cut + 1);
    required[cut] = uniqueSortedFrequencies(target_frequencies);
    for (std::size_t j = cut; j-- > 0;)
        required[j] = uniqueSortedFrequencies(inverseHopFrequencies(hops[j], required[j + 1]));

    std::vector<PrefixNoiseValue> current(required[0].size());
    for (auto &value : current)
        value.density_W_per_Hz = k * T;

    for (std::size_t j = 0; j < cut; ++j) {
        const RfBudgetPathHop &hop = hops[j];
        const RfBudgetStageResponse &response = *hop.response;
        const std::vector<double> &in_freqs = required[j];
        const std::vector<double> &out_freqs = required[j + 1];
        std::vector<PrefixNoiseValue> next(out_freqs.size());

        if (response.is_mixer) {
            const std::size_t port = static_cast<std::size_t>(std::max(hop.output_port, 0));
            double gain_dB = kNaN;
            double nf_dB = kNaN;
            if (port < response.gain_dB.size() && port < response.nf_dB.size()) {
                gain_dB = seriesValueAt(response.gain_dB[port], point);
                nf_dB = seriesValueAt(response.nf_dB[port], point);
            }
            const std::uint16_t unavailable =
                response.stage_reason != 0
                    ? response.stage_reason
                    : state.reasons.add("Stage '" + response.stage +
                                        "': image-frequency noise is unavailable.");
            if (!std::isfinite(gain_dB) || !std::isfinite(nf_dB) || !(gain_dB > -kInf)) {
                for (auto &value : next)
                    value.reason = unavailable;
                current = std::move(next);
                continue;
            }
            const double gain = dbToLinear(gain_dB);
            const double factor = dbToLinear(nf_dB);
            const double added = gain * k * T * (factor - 1.0);
            const double irr_scale = std::pow(10.0, -response.image_rejection_dB / 10.0);
            const double lo = response.lo_freq_Hz;
            const double wanted =
                point < hop.input_frequencies_Hz.size() ? hop.input_frequencies_Hz[point] : kNaN;
            const int wanted_side =
                !std::isfinite(wanted) ? 0 : (wanted > lo ? 1 : (wanted < lo ? -1 : 0));
            for (std::size_t o = 0; o < out_freqs.size(); ++o) {
                next[o].density_W_per_Hz = added;
                const double target = std::abs(out_freqs[o]);
                for (std::size_t i = 0; i < in_freqs.size(); ++i) {
                    // A real tone at f_in produces difference |f_in - LO| and sum f_in + LO;
                    // the inverse preimages are LO + target and |LO - target|. For a target
                    // above LO the low preimage contributes through the sum product.
                    const double difference = std::abs(in_freqs[i] - lo);
                    const double sum = in_freqs[i] + lo;
                    const bool matches =
                        std::abs(difference - target) <= frequencyTolerance(difference, target) ||
                        std::abs(sum - target) <= frequencyTolerance(sum, target);
                    if (!matches)
                        continue;
                    // The upper preimage LO + target is the wanted-side preimage when the point's
                    // wanted input is above LO; |LO - target| is the opposite (image) side. When
                    // the two preimages coincide at LO = 0, keep one full-weight contribution.
                    const double upper_preimage = lo + target;
                    const double lower_preimage = std::abs(lo - target);
                    const bool coincident_preimages =
                        std::abs(upper_preimage - lower_preimage) <=
                        frequencyTolerance(upper_preimage, lower_preimage);
                    const bool on_upper = std::abs(in_freqs[i] - upper_preimage) <=
                                          frequencyTolerance(in_freqs[i], upper_preimage);
                    const bool wanted_side_input = wanted_side == 0 || coincident_preimages ||
                                                   (on_upper ? 1 : -1) == wanted_side;
                    const double weight = gain * (wanted_side_input ? 1.0 : irr_scale);
                    if (current[i].reason != 0) {
                        if (next[o].reason == 0)
                            next[o].reason = current[i].reason;
                        continue;
                    }
                    next[o].density_W_per_Hz += weight * current[i].density_W_per_Hz;
                }
            }
        } else if (response.is_adc) {
            const RfBudgetAdcModel &model = response.adc_model;
            const std::uint16_t unavailable =
                response.stage_reason != 0
                    ? response.stage_reason
                    : state.reasons.add("Stage '" + response.stage +
                                        "': image-frequency noise is unavailable.");
            if (!(model.fs_Hz > 0.0) || !(model.decimation > 0.0)) {
                for (auto &value : next)
                    value.reason = unavailable;
                current = std::move(next);
                continue;
            }
            const adc_zone::DecimatorResponse decimator = adc_zone::makeDecimatorResponse(
                model.fs_Hz, model.decimation, model.decimation_filter,
                model.decimation_stopband_dB, model.decimation_transition_Hz);
            const double coverage = adcCoverageLimit(hop);
            const double wanted_input = point < hop.input_frequencies_Hz.size() &&
                                                std::isfinite(hop.input_frequencies_Hz[point])
                                            ? std::abs(hop.input_frequencies_Hz[point])
                                            : 0.0;
            const double n_add = model.internalNoiseDensity_W_per_Hz(wanted_input);
            const double half_fs = model.fs_Hz / 2.0;
            const double fold_Hz = model.fs_Hz / model.decimation;
            const double nco_Hz = model.nco_fs_fraction * model.fs_Hz;
            for (std::size_t o = 0; o < out_freqs.size(); ++o) {
                const double f_out = out_freqs[o];
                if (!adcOutputInBand(model, f_out)) {
                    // An ideal band-limited ADC output has no bins outside its decimated band.
                    next[o].density_W_per_Hz = 0.0;
                    next[o].reason = 0;
                    continue;
                }
                double sum = 0.0;
                double weight_sum = 0.0;
                std::uint16_t reason = 0;
                const int k_lo = static_cast<int>(std::floor((-half_fs - f_out) / fold_Hz));
                const int k_hi = static_cast<int>(std::ceil((half_fs - f_out) / fold_Hz));
                for (int k = k_lo; k <= k_hi; ++k) {
                    const double g = f_out + k * fold_Hz;
                    if (g < -half_fs || g >= half_fs)
                        continue;
                    const double weight = decimator.powerGain(g);
                    if (!(weight > 0.0))
                        continue;
                    weight_sum += weight;
                    const double f_base = g + nco_Hz;
                    const int m_max =
                        static_cast<int>(std::ceil((coverage + std::abs(f_base)) / model.fs_Hz));
                    for (int m = -m_max; m <= m_max; ++m) {
                        const double f_pre = f_base + m * model.fs_Hz;
                        if (std::abs(f_pre) > coverage)
                            continue;
                        const double key = std::abs(f_pre);
                        const std::ptrdiff_t index = findFrequencyIndex(in_freqs, key);
                        if (index < 0) {
                            if (reason == 0)
                                reason = unavailable;
                            continue;
                        }
                        const std::size_t i = static_cast<std::size_t>(index);
                        if (current[i].reason != 0) {
                            if (reason == 0)
                                reason = current[i].reason;
                            continue;
                        }
                        sum += 0.5 * weight * current[i].density_W_per_Hz;
                    }
                }
                next[o].density_W_per_Hz = sum + 0.5 * n_add * weight_sum;
                next[o].reason = reason;
            }
        } else {
            // An analog (same-plane) stage propagates the required frequencies through its real
            // engine, which carries the stage's frequency-dependent gain and added noise.
            const RfBudgetStage *stage = budgetStageFor(state, response.stage);
            const std::uint16_t unavailable = state.reasons.add(
                "Stage '" + response.stage + "': image-frequency noise is unavailable.");
            if (!stage || in_freqs.empty() || out_freqs.empty()) {
                for (auto &value : next)
                    value.reason = unavailable;
                current = std::move(next);
                continue;
            }
            std::vector<double> grid = in_freqs;
            std::vector<double> densities(in_freqs.size(), 0.0);
            for (std::size_t i = 0; i < in_freqs.size(); ++i)
                if (current[i].reason == 0)
                    densities[i] = current[i].density_W_per_Hz;
            if (grid.size() == 1) {
                // Some engines need two bins to process noise. Pad a singleton without sampling
                // the pad as a required output frequency.
                grid.insert(grid.begin(), std::nextafter(grid.front(), 0.0));
                densities.insert(densities.begin(), densities.front());
            }
            Spectrum source;
            source.frequencies = grid;
            source.noise_W = densities;
            source.noise_added_W.assign(grid.size(), 0.0);
            source.noise_total_W = densities;
            source.phase_deg.assign(grid.size(), 0.0);
            source.bumpGeneration();
            const Spectrum &output = state.evaluator.propagateImageNoise(
                *stage, overridesFor(state, stage->name), source, hop.input_port, hop.output_port);
            const bool same_grid =
                output.frequencies == grid && output.noise_total_W.size() == grid.size();
            for (std::size_t o = 0; o < out_freqs.size(); ++o) {
                const std::ptrdiff_t in_index = findFrequencyIndex(in_freqs, out_freqs[o]);
                if (in_index < 0) {
                    next[o].reason = unavailable;
                    continue;
                }
                const std::size_t input_index = static_cast<std::size_t>(in_index);
                if (current[input_index].reason != 0) {
                    next[o].reason = current[input_index].reason;
                    continue;
                }
                if (!same_grid) {
                    next[o].reason = unavailable;
                    continue;
                }
                const std::ptrdiff_t out_index = findFrequencyIndex(grid, out_freqs[o]);
                if (out_index < 0) {
                    next[o].reason = unavailable;
                    continue;
                }
                const std::size_t index = static_cast<std::size_t>(out_index);
                if ((index < output.out_of_band.size() && output.out_of_band[index]) ||
                    !std::isfinite(output.noise_total_W[index]) ||
                    output.noise_total_W[index] < 0.0) {
                    next[o].reason = unavailable;
                } else {
                    next[o].density_W_per_Hz = output.noise_total_W[index];
                }
            }
        }
        current = std::move(next);
    }

    for (std::size_t t = 0; t < target_frequencies.size(); ++t) {
        const std::ptrdiff_t index = findFrequencyIndex(required[cut], target_frequencies[t]);
        if (index < 0)
            result[t].reason = state.reasons.add("A conversion noise frequency is unavailable.");
        else
            result[t] = current[static_cast<std::size_t>(index)];
    }
    return result;
}

void computeConversionNoise(RouteState &state, const std::vector<RfBudgetPathHop> &hops,
                            std::size_t cut, RouteState::ConversionNoise &entry) {
    const std::size_t point_count = state.grid.size();
    const RfBudgetStageResponse &response = *hops[cut].response;
    if (response.is_mixer) {
        entry.image_density_W_per_Hz = makeSeries(point_count);
        const double lo = response.lo_freq_Hz;
        for (std::size_t point = 0; point < point_count; ++point) {
            if (point >= hops[cut].input_frequencies_Hz.size())
                continue;
            const double f_in = hops[cut].input_frequencies_Hz[point];
            const double paired = 2.0 * lo - f_in;
            const double image_magnitude = std::abs(paired);
            const double wanted_magnitude = std::abs(f_in);
            if (!std::isfinite(paired) || wanted_magnitude == 0.0 || image_magnitude == 0.0 ||
                image_magnitude == wanted_magnitude) {
                entry.image_density_W_per_Hz.reasons[point] = state.reasons.add(
                    "Mixer '" + response.stage + "': image is not a distinct non-DC frequency.");
                continue;
            }
            const std::vector<PrefixNoiseValue> noise =
                prefixNoiseBatch(state, hops, cut, point, {image_magnitude});
            if (noise.empty())
                continue;
            if (noise[0].reason != 0)
                entry.image_density_W_per_Hz.reasons[point] = noise[0].reason;
            else
                entry.image_density_W_per_Hz.values[point] = noise[0].density_W_per_Hz;
        }
        return;
    }

    // ADC target: fold the prefix noise from every covered Nyquist-zone preimage of the tone's
    // surviving output bins except the tone's own images (which the Friis wanted path carries).
    entry.fold_noise_output_W = makeSeries(point_count);
    entry.fold_noise_reasons.assign(point_count, 0);
    if (!response.is_adc)
        return;
    const RfBudgetAdcModel &model = response.adc_model;
    if (!(model.fs_Hz > 0.0) || !(model.decimation > 0.0))
        return;
    const adc_zone::DecimatorResponse decimator = adc_zone::makeDecimatorResponse(
        model.fs_Hz, model.decimation, model.decimation_filter, model.decimation_stopband_dB,
        model.decimation_transition_Hz);
    const double merge_tol_Hz = std::max(model.fs_Hz * 1e-12, 1e-6);
    const double coverage = adcCoverageLimit(hops[cut]);
    const double half_fs = model.fs_Hz / 2.0;
    const double fold_Hz = model.fs_Hz / model.decimation;
    const double nco_Hz = model.nco_fs_fraction * model.fs_Hz;
    for (std::size_t point = 0; point < point_count; ++point) {
        if (point >= hops[cut].input_frequencies_Hz.size())
            continue;
        const double f_in = hops[cut].input_frequencies_Hz[point];
        if (!std::isfinite(f_in))
            continue;
        const auto images = adc_zone::mapRealTone(f_in, model.fs_Hz, model.decimation,
                                                  model.nco_fs_fraction, decimator);
        if (images.empty()) {
            entry.fold_noise_output_W.values[point] = 0.0;
            continue;
        }
        std::vector<double> bins;
        for (const auto &image : images) {
            bool merged = false;
            for (const double existing : bins) {
                if (std::abs(existing - image.frequency_Hz) <= merge_tol_Hz) {
                    merged = true;
                    break;
                }
            }
            if (!merged)
                bins.push_back(image.frequency_Hz);
        }
        const double wanted_magnitude = std::abs(f_in);
        std::vector<double> target_frequencies;
        std::vector<double> target_weights;
        for (const double b : bins) {
            const int k_lo = static_cast<int>(std::floor((-half_fs - b) / fold_Hz));
            const int k_hi = static_cast<int>(std::ceil((half_fs - b) / fold_Hz));
            for (int k = k_lo; k <= k_hi; ++k) {
                const double g = b + k * fold_Hz;
                if (g < -half_fs || g >= half_fs)
                    continue;
                const double weight = decimator.powerGain(g);
                if (!(weight > 0.0))
                    continue;
                const double f_base = g + nco_Hz;
                const int m_max =
                    static_cast<int>(std::ceil((coverage + std::abs(f_base)) / model.fs_Hz));
                for (int m = -m_max; m <= m_max; ++m) {
                    const double f_pre = f_base + m * model.fs_Hz;
                    if (std::abs(f_pre) > coverage)
                        continue;
                    const double magnitude = std::abs(f_pre);
                    if (std::abs(magnitude - wanted_magnitude) <= merge_tol_Hz)
                        continue; // the tone's own images: accounted by the Friis wanted path
                    target_frequencies.push_back(magnitude);
                    target_weights.push_back(0.5 * weight);
                }
            }
        }
        if (target_frequencies.empty()) {
            entry.fold_noise_output_W.values[point] = 0.0;
            continue;
        }
        const std::vector<PrefixNoiseValue> noise =
            prefixNoiseBatch(state, hops, cut, point, target_frequencies);
        double total = 0.0;
        std::uint16_t reason = 0;
        for (std::size_t t = 0; t < noise.size(); ++t) {
            if (noise[t].reason != 0) {
                if (reason == 0)
                    reason = noise[t].reason;
                continue;
            }
            total += target_weights[t] * noise[t].density_W_per_Hz;
        }
        if (reason != 0)
            entry.fold_noise_reasons[point] = reason;
        else
            entry.fold_noise_output_W.values[point] = total;
    }
}

void prepareConversionNoise(RouteState &state, std::vector<RfBudgetPathHop> &hops) {
    for (std::size_t index = 0; index < hops.size(); ++index) {
        RfBudgetPathHop &hop = hops[index];
        if (!hop.response || (!hop.response->is_mixer && !hop.response->is_adc))
            continue;
        auto it = state.conversion_noise.find(hop.response);
        if (it == state.conversion_noise.end()) {
            RouteState::ConversionNoise entry;
            computeConversionNoise(state, hops, index, entry);
            it = state.conversion_noise.emplace(hop.response, std::move(entry)).first;
        }
        if (hop.response->is_mixer)
            hop.image_density_W_per_Hz = &it->second.image_density_W_per_Hz;
        else {
            hop.fold_noise_output_W = &it->second.fold_noise_output_W;
            hop.fold_noise_reasons = &it->second.fold_noise_reasons;
        }
    }
}

// Gain cancels from output SNR. Subtract cumulative NF from the input SNR at each point.
double inputSnrDb(const ReceiverRequirementsConfig &config) {
    const auto input_level = config.measurement_conditions.input_level_dBm;
    if (!config.snr || !input_level)
        return kNaN;
    const double kTB_dBm =
        10.0 * std::log10(k * T) + 30.0 + 10.0 * std::log10(config.snr->bandwidth_Hz);
    return *input_level - kTB_dBm;
}

// The worst in-band value on a side, its frequency, and its grid index. NaN is no value.
struct BandWorst {
    double value;
    double frequency_Hz;
    std::size_t index;
};

std::optional<BandWorst> bandWorst(const std::vector<double> &frequencies,
                                   const std::vector<double> &values, double band_start_Hz,
                                   double band_stop_Hz, RfBudgetLimitSide side) {
    std::optional<BandWorst> worst;
    const std::size_t count = std::min(frequencies.size(), values.size());
    for (std::size_t i = 0; i < count; ++i) {
        const double frequency = frequencies[i];
        const double value = values[i];
        if (!std::isfinite(frequency) || frequency < band_start_Hz || frequency > band_stop_Hz ||
            std::isnan(value))
            continue;
        if (!worst ||
            (side == RfBudgetLimitSide::Minimum ? value < worst->value : value > worst->value))
            worst = BandWorst{value, frequency, i};
    }
    return worst;
}

// True when `value` is on the wrong side of `limit`: below a minimum or above a maximum.
bool breaksLimit(double value, RfBudgetLimitSide side, double limit) {
    return side == RfBudgetLimitSide::Minimum ? value < limit : value > limit;
}

double pointValue(const RfBudgetSeries &series, std::size_t index) {
    return index < series.values.size() ? series.values[index] : kNaN;
}

// Records a band metric's failure on one side. The output's worst in-band value breaks `limit`.
// The setting stage is the first whose cumulative value at that same frequency breaks it, so the
// stage value and the worst value describe one point.
template <typename PointValue>
void explainBandLimit(const RfBudgetCascade &cascade, std::vector<RfBudgetFailure> &failures,
                      const ReceiverRequirementsConfig &config, const char *metric,
                      const char *unit, RfBudgetLimitSide side, double limit,
                      const std::vector<double> &final_values, PointValue valueAt) {
    const auto worst = bandWorst(cascade.frequencies_Hz, final_values, config.band_start_Hz,
                                 config.band_stop_Hz, side);
    if (!worst || !breaksLimit(worst->value, side, limit))
        return;
    RfBudgetFailure failure;
    failure.metric = metric;
    failure.unit = unit;
    failure.side = side;
    failure.limit = limit;
    failure.worst_value = worst->value;
    failure.worst_frequency_Hz = worst->frequency_Hz;
    for (const RfBudgetStageResult &stage : cascade.stages) {
        const double value = valueAt(stage, worst->index);
        if (!breaksLimit(value, side, limit))
            continue;
        failure.stage = stage.stage;
        failure.stage_value = value;
        break;
    }
    failures.push_back(std::move(failure));
}

// Records each failing OOB point. The verdict's sample is the nearest grid point within 1 Hz. A
// stage breaks the point when its cumulative gain exceeds gain_min - min_dB, the verdict's test.
void explainOOBPoints(std::vector<RfBudgetFailure> &failures, const RfBudgetCascade &cascade,
                      const ReceiverRequirementsConfig &config) {
    if (!config.gain)
        return;
    for (const ReceiverOOBSuppressionEvaluation &point : cascade.verdict.oob_points) {
        if (point.status != ReceiverRequirementStatus::Fail || !point.suppression_dB)
            continue;
        std::optional<std::size_t> index;
        double nearest_Hz = kInf;
        for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
            const double frequency = cascade.frequencies_Hz[i];
            const double distance_Hz = std::abs(frequency - point.frequency_Hz);
            if (!std::isfinite(frequency) || distance_Hz > 1.0 || distance_Hz >= nearest_Hz)
                continue;
            nearest_Hz = distance_Hz;
            index = i;
        }
        if (!index)
            continue;
        RfBudgetFailure failure;
        failure.metric = "Out-of-band suppression";
        failure.unit = "dB";
        failure.side = RfBudgetLimitSide::Minimum;
        failure.limit = point.min_dB;
        failure.worst_value = *point.suppression_dB;
        failure.worst_frequency_Hz = point.frequency_Hz;
        const double gain_min_dB = config.gain->minimum_dB;
        for (const RfBudgetStageResult &stage : cascade.stages) {
            const auto &gains = stage.cumulative_gain_dB.values;
            if (*index >= gains.size() || !(gains[*index] > gain_min_dB - point.min_dB))
                continue;
            failure.stage = stage.stage;
            failure.stage_value = gain_min_dB - gains[*index];
            break;
        }
        failures.push_back(std::move(failure));
    }
}

// Explains every failed limit of the cascade, judged on the unfloored cumulative values.
void explainFailures(RfBudgetCascade &cascade, const ReceiverRequirementsConfig &config,
                     double input_snr_dB, const std::vector<double> &output_snr_dB) {
    auto &failures = cascade.failures;
    failures.clear();
    const auto explainStored = [&](const char *metric, const char *unit, RfBudgetLimitSide side,
                                   double limit, RfBudgetSeries RfBudgetStageResult::*series) {
        explainBandLimit(cascade, failures, config, metric, unit, side, limit,
                         (cascade.stages.back().*series).values,
                         [series](const RfBudgetStageResult &stage, std::size_t index) {
                             return pointValue(stage.*series, index);
                         });
    };
    if (config.gain) {
        explainStored("Gain", "dB", RfBudgetLimitSide::Minimum, config.gain->minimum_dB,
                      &RfBudgetStageResult::cumulative_gain_dB);
        explainStored("Gain", "dB", RfBudgetLimitSide::Maximum, config.gain->maximum_dB,
                      &RfBudgetStageResult::cumulative_gain_dB);
    }
    if (config.nf_max_dB)
        explainStored("Noise figure", "dB", RfBudgetLimitSide::Maximum, *config.nf_max_dB,
                      &RfBudgetStageResult::cumulative_nf_dB);
    if (config.output_power) {
        explainStored("Output power", "dBm", RfBudgetLimitSide::Minimum,
                      config.output_power->minimum_dBm, &RfBudgetStageResult::level_dBm);
        explainStored("Output power", "dBm", RfBudgetLimitSide::Maximum,
                      config.output_power->maximum_dBm, &RfBudgetStageResult::level_dBm);
    }
    if (config.iip3_min_dBm)
        explainStored("IIP3", "dBm", RfBudgetLimitSide::Minimum, *config.iip3_min_dBm,
                      &RfBudgetStageResult::cumulative_iip3_dBm);
    if (config.input_p1db_min_dBm) {
        const auto &p1db_out = cascade.stages.back().p1db_out_dBm.values;
        const auto &gain = cascade.stages.back().cumulative_gain_dB.values;
        std::vector<double> input_p1db_dBm(p1db_out.size(), kNaN);
        for (std::size_t i = 0; i < p1db_out.size() && i < gain.size(); ++i) {
            if (std::isfinite(p1db_out[i]) && std::isfinite(gain[i]))
                input_p1db_dBm[i] = p1db_out[i] - gain[i];
        }
        explainBandLimit(cascade, failures, config, "Input P1dB", "dBm", RfBudgetLimitSide::Minimum,
                         *config.input_p1db_min_dBm, input_p1db_dBm,
                         [](const RfBudgetStageResult &stage, std::size_t index) {
                             const double p1db = pointValue(stage.p1db_out_dBm, index);
                             const double stage_gain = pointValue(stage.cumulative_gain_dB, index);
                             return std::isfinite(p1db) && std::isfinite(stage_gain)
                                        ? p1db - stage_gain
                                        : kNaN;
                         });
    }
    if (config.snr)
        explainBandLimit(cascade, failures, config, "SNR", "dB", RfBudgetLimitSide::Minimum,
                         config.snr->minimum_dB, output_snr_dB,
                         [input_snr_dB](const RfBudgetStageResult &stage, std::size_t index) {
                             return input_snr_dB - pointValue(stage.cumulative_nf_dB, index);
                         });
    explainOOBPoints(failures, cascade, config);
}

// Warn when any stage's active S-parameter file does not cover the frequencies reaching it.
void appendSparamBandWarnings(RfBudgetCascade &cascade, const std::vector<RfBudgetPathHop> &hops) {
    for (const RfBudgetPathHop &hop : hops) {
        if (!hop.response || !hop.response->has_sparam_band || hop.input_frequencies_Hz.empty())
            continue;
        double sweep_min_Hz = std::numeric_limits<double>::infinity();
        double sweep_max_Hz = 0.0;
        for (double frequency : hop.input_frequencies_Hz) {
            const double magnitude = std::abs(frequency);
            sweep_min_Hz = std::min(sweep_min_Hz, magnitude);
            sweep_max_Hz = std::max(sweep_max_Hz, magnitude);
        }
        const double band_min_Hz = hop.response->sparam_min_Hz;
        const double band_max_Hz = hop.response->sparam_max_Hz;
        if (sweep_min_Hz >= band_min_Hz && sweep_max_Hz <= band_max_Hz)
            continue;
        cascade.warnings.push_back("Stage '" + hop.response->stage + "': S-parameter data covers " +
                                   touchstoneBandText(band_min_Hz, band_max_Hz) +
                                   ", but the sweep " +
                                   touchstoneBandText(sweep_min_Hz, sweep_max_Hz) +
                                   " extends outside it. Out-of-band points have no value.");
    }
}

// Warn when an ADC's evaluated points collide on one output frequency, either across points
// or between the two real images of one tone. Points are grouped by shared output so a warning
// names an example pair that really aliases to the output it prints.
void appendAdcAliasWarnings(RfBudgetCascade &cascade, const std::vector<RfBudgetPathHop> &hops) {
    for (const RfBudgetPathHop &hop : hops) {
        const RfBudgetStageResponse *response = hop.response;
        if (!response || !response->is_adc || hop.input_frequencies_Hz.empty())
            continue;
        const std::size_t count =
            std::min({response->alias_collision.values.size(), hop.input_frequencies_Hz.size()});
        std::vector<std::size_t> collided;
        for (std::size_t i = 0; i < count; ++i) {
            if (response->alias_collision.values[i] > 0.5)
                collided.push_back(i);
        }
        if (collided.empty())
            continue;
        const RfBudgetAdcModel &model = response->adc_model;
        const adc_zone::DecimatorResponse decimator = adc_zone::makeDecimatorResponse(
            model.fs_Hz, model.decimation, model.decimation_filter, model.decimation_stopband_dB,
            model.decimation_transition_Hz);
        const double merge_tol_Hz = std::max(model.fs_Hz * 1e-12, 1e-6);
        std::map<std::size_t, std::vector<double>> outputs;
        for (const std::size_t index : collided) {
            const auto images =
                adc_zone::mapRealTone(hop.input_frequencies_Hz[index], model.fs_Hz,
                                      model.decimation, model.nco_fs_fraction, decimator);
            for (const auto &image : images) {
                auto &list = outputs[index];
                const bool exists = std::any_of(list.begin(), list.end(), [&](double existing) {
                    return std::abs(existing - image.frequency_Hz) <= merge_tol_Hz;
                });
                if (!exists)
                    list.push_back(image.frequency_Hz);
            }
        }
        const auto sharesOutput = [&](std::size_t a, std::size_t b, double *shared) {
            for (const double fa : outputs[a]) {
                for (const double fb : outputs[b]) {
                    if (std::abs(fa - fb) <= merge_tol_Hz) {
                        if (shared)
                            *shared = fb;
                        return true;
                    }
                }
            }
            return false;
        };
        std::map<std::size_t, std::size_t> parent;
        for (const std::size_t index : collided)
            parent[index] = index;
        const auto rootOf = [&](std::size_t index) {
            while (parent[index] != index) {
                parent[index] = parent[parent[index]];
                index = parent[index];
            }
            return index;
        };
        for (std::size_t a = 0; a < collided.size(); ++a) {
            for (std::size_t b = a + 1; b < collided.size(); ++b) {
                if (sharesOutput(collided[a], collided[b], nullptr)) {
                    const std::size_t ra = rootOf(collided[a]);
                    const std::size_t rb = rootOf(collided[b]);
                    if (ra != rb)
                        parent[rb] = ra;
                }
            }
        }
        std::map<std::size_t, std::vector<std::size_t>> groups;
        std::vector<std::size_t> group_order;
        for (const std::size_t index : collided) {
            const std::size_t root = rootOf(index);
            if (!groups.count(root))
                group_order.push_back(root);
            groups[root].push_back(index);
        }
        for (const std::size_t root : group_order) {
            const std::vector<std::size_t> &group = groups[root];
            if (group.size() == 1) {
                const std::size_t a = group.front();
                cascade.warnings.push_back(
                    "ADC '" + response->stage +
                    "': " + formatFrequency(hop.input_frequencies_Hz[a]) +
                    " and its conjugate image coincide after sampling (budget sums their powers; "
                    "the live ADC combines them coherently).");
                continue;
            }
            std::size_t example_a = group[0];
            std::size_t example_b = group[1];
            double shared_output = kNaN;
            bool found_pair = false;
            for (std::size_t a = 0; a < group.size() && !found_pair; ++a) {
                for (std::size_t b = a + 1; b < group.size() && !found_pair; ++b) {
                    if (sharesOutput(group[a], group[b], &shared_output)) {
                        example_a = group[a];
                        example_b = group[b];
                        found_pair = true;
                    }
                }
            }
            if (!found_pair) {
                example_a = group[0];
                example_b = group[1];
                shared_output = example_b < response->adc_output_frequency_Hz.values.size()
                                    ? response->adc_output_frequency_Hz.values[example_b]
                                    : kNaN;
            }
            std::string text = "ADC '" + response->stage + "': " + std::to_string(group.size()) +
                               " evaluated frequencies alias to a shared output frequency (e.g. " +
                               formatFrequency(hop.input_frequencies_Hz[example_a]) + " and " +
                               formatFrequency(hop.input_frequencies_Hz[example_b]) + " -> " +
                               formatFrequency(shared_output) + ").";
            cascade.warnings.push_back(std::move(text));
        }
    }
}

// Report the first in-band mixer spur using the same frequency_plan::analyzeConversion bands as
// the Frequency Planner. The RF band is the mode's in-band sweep on this mixer's input plane;
// the IF band is the span of |f - LO| those wanted points produce. Spur mode off leaves the
// report empty. The stage's LO side selects the wanted side, so a band on the wrong side of the
// LO reports the planner's refusal instead of a guessed result.
void appendMixerSpurReports(RfBudgetCascade &cascade, const std::vector<RfBudgetPathHop> &hops,
                            const ReceiverRequirementsConfig &config) {
    const std::size_t count = std::min(cascade.stages.size(), hops.size());
    for (std::size_t index = 0; index < count; ++index) {
        RfBudgetStageResult &result = cascade.stages[index];
        const RfBudgetStageResponse *response = hops[index].response;
        if (!response || !response->is_mixer || !response->spur_mode)
            continue;
        const auto unavailable = [&result](const std::string &reason) {
            result.spur_summary = "Spur analysis unavailable: " + reason;
        };
        const double lo = response->lo_freq_Hz;
        if (!std::isfinite(lo) || !(lo > 0.0)) {
            unavailable("the mixer LO must be positive.");
            continue;
        }
        std::vector<double> rf_points;
        const std::size_t points =
            std::min(cascade.frequencies_Hz.size(), hops[index].input_frequencies_Hz.size());
        for (std::size_t i = 0; i < points; ++i) {
            const double grid_Hz = cascade.frequencies_Hz[i];
            if (!std::isfinite(grid_Hz) || grid_Hz < config.band_start_Hz ||
                grid_Hz > config.band_stop_Hz)
                continue;
            const double rf_Hz = hops[index].input_frequencies_Hz[i];
            if (std::isfinite(rf_Hz))
                rf_points.push_back(rf_Hz);
        }
        if (rf_points.empty()) {
            unavailable("there are no in-band mixer input frequencies.");
            continue;
        }
        bool positive = true;
        for (const double f : rf_points)
            positive = positive && f > 0.0;
        if (!positive) {
            unavailable("the in-band mixer input frequencies must be positive.");
            continue;
        }
        double rf_start = rf_points.front();
        double rf_stop = rf_points.front();
        double if_start = std::abs(rf_points.front() - lo);
        double if_stop = if_start;
        for (const double f : rf_points) {
            const double if_Hz = std::abs(f - lo);
            rf_start = std::min(rf_start, f);
            rf_stop = std::max(rf_stop, f);
            if_start = std::min(if_start, if_Hz);
            if_stop = std::max(if_stop, if_Hz);
        }
        frequency_plan::ConversionPlan plan;
        plan.rf_band = {rf_start, rf_stop};
        plan.lo_Hz = lo;
        plan.side = response->sideband == 0 ? frequency_plan::ConversionSide::LowSide
                                            : frequency_plan::ConversionSide::HighSide;
        plan.if_band = {if_start, if_stop};
        const int order = std::clamp(response->spur_order_limit, 2, 15);
        const frequency_plan::ConversionAnalysis analysis =
            frequency_plan::analyzeConversion(plan, order);
        if (!analysis.valid) {
            unavailable(analysis.error);
            continue;
        }
        result.spur_report_available = true;
        result.spur_summary = analysis.summary;
        const frequency_plan::SpurResponse *first = nullptr;
        for (const auto &product : analysis.responses) {
            if (product.kind == frequency_plan::ResponseKind::Wanted || !product.rf_in_band ||
                !product.in_band)
                continue;
            ++result.in_band_spur_count;
            if (first == nullptr || product.order() < first->order() ||
                (product.order() == first->order() && product.rf_Hz < first->rf_Hz))
                first = &product;
        }
        if (first != nullptr) {
            result.has_in_band_spur = true;
            result.first_spur_order = first->order();
            result.first_spur_lo_multiple = first->lo_multiple;
            result.first_spur_rf_multiple = first->rf_multiple;
            result.first_spur_rf_Hz = first->rf_Hz;
            result.first_spur_if_Hz = first->if_Hz;
            result.first_spur_kind = frequency_plan::responseKindName(first->kind);
        }
    }
}

void finalizeVerdict(RfBudgetCascade &cascade, const ReceiverRequirementsConfig &config,
                     RfBudgetReasonTable &reasons) {
    if (cascade.stages.empty() || cascade.frequencies_Hz.empty())
        return;
    RfBudgetStageResult &last = cascade.stages.back();
    auto &iip3 = last.cumulative_iip3_dBm.values;
    bool any_infinite = false;
    for (const double value : iip3) {
        if (std::isinf(value) && value > 0.0) {
            any_infinite = true;
            break;
        }
    }
    if (any_infinite) {
        const std::uint16_t reason =
            reasons.add("No nonlinear stage on the path; IIP3 cannot be measured.");
        for (std::size_t i = 0; i < iip3.size(); ++i) {
            if (std::isinf(iip3[i]) && iip3[i] > 0.0) {
                iip3[i] = kNaN;
                last.cumulative_iip3_dBm.reasons[i] = reason;
            }
        }
    }

    const double input_snr_dB = inputSnrDb(config);
    std::vector<double> output_snr_dB;
    if (config.snr) {
        const auto &nf = last.cumulative_nf_dB.values;
        output_snr_dB.reserve(nf.size());
        for (double value : nf)
            output_snr_dB.push_back(input_snr_dB - value);
    }
    std::vector<double> input_p1db_dBm;
    if (config.input_p1db_min_dBm) {
        const auto &p1db_out = last.p1db_out_dBm.values;
        const auto &gain = last.cumulative_gain_dB.values;
        input_p1db_dBm.assign(p1db_out.size(), kNaN);
        for (std::size_t i = 0; i < p1db_out.size() && i < gain.size(); ++i) {
            if (std::isfinite(p1db_out[i]) && std::isfinite(gain[i]))
                input_p1db_dBm[i] = p1db_out[i] - gain[i];
        }
    }
    ReceiverRequirementsState state;
    state.config = config;
    cascade.verdict = evaluateReceiverRequirements(
        state, cascade.frequencies_Hz.front(), cascade.frequencies_Hz.back(),
        cascade.frequencies_Hz, last.cumulative_gain_dB.values, last.cumulative_nf_dB.values,
        last.level_dBm.values, iip3, true, output_snr_dB, input_p1db_dBm);
    explainFailures(cascade, config, input_snr_dB, output_snr_dB);
}

void walk(RouteState &state, std::size_t stage_index, int input_port,
          const std::vector<RfBudgetPathHop> &hops, std::uint16_t blocked_reason,
          std::vector<char> &on_path, const std::vector<double> &plane_frequencies, int plane) {
    const RfBudgetStage &stage = state.budget.stages[stage_index];
    const int declared_outputs = declaredOutputCount(stage.type);

    if (blocked_reason != 0) {
        // The signal never reaches this stage: keep finding the outputs downstream so each one
        // reports the switch that blocked it. No engine is built on a dead branch.
        for (int port = 0; port < declared_outputs; ++port) {
            for (std::size_t o = 0; o < state.budget.outputs.size(); ++o) {
                const RfBudgetOutput &output = state.budget.outputs[o];
                if (state.done[o] || output.stage != stage.name || output.port != port)
                    continue;
                // A blocked route does not claim the output: a live route may reach it later.
                if (state.blocked_reason[o] == 0)
                    state.blocked_reason[o] = blocked_reason;
            }
            for (std::size_t next = 0; next < state.budget.stages.size(); ++next) {
                if (on_path[next])
                    continue;
                const RfBudgetStage &candidate = state.budget.stages[next];
                for (std::size_t port_index = 0; port_index < candidate.inputs.size();
                     ++port_index) {
                    const auto &feed = candidate.inputs[port_index];
                    if (!feed || !feed->stage || *feed->stage != stage.name || feed->port != port)
                        continue;
                    on_path[next] = 1;
                    walk(state, next, static_cast<int>(port_index), hops, blocked_reason, on_path,
                         plane_frequencies, plane);
                    on_path[next] = 0;
                }
            }
        }
        return;
    }

    const std::map<std::string, double> *stage_overrides = nullptr;
    const auto override_entry = state.overrides.find(stage.name);
    if (override_entry != state.overrides.end())
        stage_overrides = &override_entry->second;
    RfBudgetStageResponse evaluated =
        state.evaluator.evaluate(stage, stage_overrides, plane_frequencies, input_port);
    const RfBudgetResponseKey key{stage_index, input_port, plane_frequencies};
    RfBudgetStageResponse &response =
        state.responses.emplace(key, std::move(evaluated)).first->second;

    // A mixer converts the plane to its IF; an ADC converts the plane to its signed, decimated
    // complex-baseband output frequency; every other stage keeps it. CHILD frequencies drive
    // the next stage, so an IF filter is evaluated at the mapped IF rather than the RF grid,
    // and a stage after an ADC sees the ADC output frequency.
    std::vector<double> output_frequencies = plane_frequencies;
    int output_plane = plane;
    if (response.stage_reason == 0 && response.is_mixer) {
        output_frequencies.resize(plane_frequencies.size());
        for (std::size_t i = 0; i < plane_frequencies.size(); ++i)
            output_frequencies[i] = std::abs(plane_frequencies[i] - response.lo_freq_Hz);
        output_plane = plane + 1;
    } else if (response.stage_reason == 0 && response.is_adc) {
        output_frequencies.resize(plane_frequencies.size());
        for (std::size_t i = 0; i < plane_frequencies.size(); ++i) {
            const double adc_out = i < response.adc_output_frequency_Hz.values.size()
                                       ? response.adc_output_frequency_Hz.values[i]
                                       : kNaN;
            // A rejected point has no decimated output; its -inf gain stops the chain.
            output_frequencies[i] = std::isfinite(adc_out) ? adc_out : plane_frequencies[i];
        }
    }

    const int response_outputs =
        std::min<int>(declared_outputs, static_cast<int>(response.gain_dB.size()));
    const bool is_combiner = stage.type == "combiner" || stage.type == "combiner_4to1";
    int lowest_wired_combiner_input = -1;
    if (is_combiner) {
        for (std::size_t port = 0; port < stage.inputs.size(); ++port) {
            if (stage.inputs[port].has_value()) {
                lowest_wired_combiner_input = static_cast<int>(port);
                break;
            }
        }
    }
    std::vector<int> selected;
    std::uint16_t dead_reason = 0;
    if (response.stage_reason != 0) {
        dead_reason = response.stage_reason;
    } else if (is_combiner && lowest_wired_combiner_input >= 0 &&
               input_port != lowest_wired_combiner_input) {
        dead_reason = state.reasons.add("Combiner '" + stage.name + "' follows input port " +
                                        std::to_string(lowest_wired_combiner_input) +
                                        "; this wired branch is excluded.");
    } else if (isSwitchType(stage.type)) {
        const int throw_count = stage.type == "rf_switch_spdt" ||
                                        stage.type == "rf_switch_sp3t_1to3" ||
                                        stage.type == "rf_switch_sp4t_1to4"
                                    ? response_outputs
                                    : (stage.type == "rf_switch_sp3t_3to1"
                                           ? 3
                                           : (stage.type == "rf_switch_sp4t_4to1" ? 4 : 2));
        const bool throw_known = response.active_throw >= 0 && response.active_throw < throw_count;
        if (!throw_known) {
            dead_reason = state.reasons.add("Switch '" + stage.name + "' could not be evaluated.");
        } else {
            dead_reason =
                state.reasons.add("Switch '" + stage.name + "' selects T" +
                                  std::to_string(response.active_throw + 1) + " in this mode.");
            if (stage.type == "rf_switch_spdt" || stage.type == "rf_switch_sp3t_1to3" ||
                stage.type == "rf_switch_sp4t_1to4")
                selected.push_back(response.active_throw);
            else if (input_port == response.active_throw)
                selected.push_back(0);
        }
    } else if (stage.type == "splitter" || stage.type == "splitter_1to4") {
        for (int port = 0; port < response_outputs; ++port)
            selected.push_back(port);
    } else if (response_outputs > 0) {
        selected.push_back(0);
    }

    // Reached ports come first: a blocked branch may share a downstream output with a reached
    // one, and the reached cascade must claim it before the blocked branch reports it unreached.
    for (int phase = 0; phase < 2; ++phase) {
        for (int port = 0; port < declared_outputs; ++port) {
            const bool reached =
                response.stage_reason == 0 &&
                std::find(selected.begin(), selected.end(), port) != selected.end();
            const std::uint16_t child_blocked = reached ? 0 : dead_reason;
            if ((phase == 0) != (child_blocked == 0))
                continue;

            std::vector<RfBudgetPathHop> child_hops = hops;
            if (reached)
                child_hops.push_back({&response, input_port, port, plane_frequencies, plane});

            for (std::size_t o = 0; o < state.budget.outputs.size(); ++o) {
                const RfBudgetOutput &output = state.budget.outputs[o];
                if (state.done[o] || output.stage != stage.name || output.port != port)
                    continue;
                if (child_blocked != 0) {
                    // A blocked route does not claim the output: a live route may reach it later.
                    if (state.blocked_reason[o] == 0)
                        state.blocked_reason[o] = child_blocked;
                    continue;
                }
                state.done[o] = true;
                RfBudgetCascade cascade;
                cascade.output = output.name;
                cascade.frequencies_Hz = state.grid;
                for (std::size_t i = 0; i < on_path.size(); ++i) {
                    if (!on_path[i])
                        continue;
                    const auto &path_stage = state.budget.stages[i];
                    if (isSwitchType(path_stage.type) &&
                        std::count_if(path_stage.inputs.begin(), path_stage.inputs.end(),
                                      [](const auto &feed) { return feed.has_value(); }) > 1) {
                        cascade.warnings.push_back(
                            "Switch '" + path_stage.name +
                            "': the active-path budget excludes noise from wired unselected "
                            "branches. Compare noise figure against the full switched circuit.");
                    } else if ((path_stage.type == "combiner" ||
                                path_stage.type == "combiner_4to1") &&
                               std::count_if(path_stage.inputs.begin(), path_stage.inputs.end(),
                                             [](const auto &feed) { return feed.has_value(); }) >
                                   1) {
                        std::size_t lowest_input = 0;
                        while (lowest_input < path_stage.inputs.size() &&
                               !path_stage.inputs[lowest_input].has_value())
                            ++lowest_input;
                        cascade.warnings.push_back(
                            "Combiner '" + path_stage.name +
                            "': the active-path budget follows "
                            "input port " +
                            std::to_string(lowest_input) +
                            "; noise from wired inputs on the other branches is excluded. "
                            "Compare noise figure against the full combined circuit.");
                    }
                }
                const std::optional<double> bandwidth_Hz =
                    state.config.snr ? std::optional<double>(state.config.snr->bandwidth_Hz)
                                     : std::nullopt;
                prepareConversionNoise(state, child_hops);
                cascade.stages =
                    cascadeRfBudgetPath(child_hops, state.input_level_dBm, state.mode_name,
                                        state.reasons, bandwidth_Hz, state.budget.blockers);
                appendAdcAliasWarnings(cascade, child_hops);
                appendMixerSpurReports(cascade, child_hops, state.config);
                appendSparamBandWarnings(cascade, child_hops);
                finalizeVerdict(cascade, state.config, state.reasons);
                floorRfBudgetReadouts(cascade.stages, state.reasons);
                state.cascades.push_back(std::move(cascade));
            }

            for (std::size_t next = 0; next < state.budget.stages.size(); ++next) {
                if (on_path[next])
                    continue;
                const RfBudgetStage &candidate = state.budget.stages[next];
                for (std::size_t port_index = 0; port_index < candidate.inputs.size();
                     ++port_index) {
                    const auto &feed = candidate.inputs[port_index];
                    if (!feed || !feed->stage || *feed->stage != stage.name || feed->port != port)
                        continue;
                    on_path[next] = 1;
                    walk(state, next, static_cast<int>(port_index), child_hops, child_blocked,
                         on_path, output_frequencies, output_plane);
                    on_path[next] = 0;
                }
            }
        }
    }
}

} // namespace

RfBudgetEvaluation evaluateRfBudget(const RfBudget &budget,
                                    const ReceiverRequirementsSet &requirements,
                                    const ComponentLibrary &library,
                                    std::optional<std::uint32_t> only_mode_id) {
    RfBudgetEvaluation evaluation;
    if (!budget.invalid_reason.empty()) {
        evaluation.not_evaluated_reason = "The RF budget is invalid: " + budget.invalid_reason;
        return evaluation;
    }
    if (!requirements.invalid_reason.empty()) {
        evaluation.not_evaluated_reason =
            "The receiver requirements are invalid: " + requirements.invalid_reason;
        return evaluation;
    }
    if (budget.stages.empty()) {
        evaluation.not_evaluated_reason = "The budget has no stages.";
        return evaluation;
    }
    if (budget.outputs.empty()) {
        evaluation.not_evaluated_reason = "The budget has no outputs.";
        return evaluation;
    }

    std::vector<std::uint32_t> mode_ids;
    mode_ids.reserve(requirements.modes.size());
    for (const auto &mode : requirements.modes)
        mode_ids.push_back(mode.id);
    for (const auto &record : budget.modes) {
        if (std::find(mode_ids.begin(), mode_ids.end(), record.mode_id) == mode_ids.end())
            evaluation.orphaned_mode_ids.push_back(record.mode_id);
    }

    RfBudgetStageEvaluator evaluator(library, evaluation.reasons);
    for (const auto &mode : requirements.modes) {
        if (only_mode_id && mode.id != *only_mode_id)
            continue;
        RfBudgetModeResult mode_result;
        mode_result.mode_id = mode.id;
        mode_result.mode_name = mode.name;
        if (!mode.config) {
            mode_result.status = RfBudgetModeStatus::NotConfigured;
            evaluation.modes.push_back(std::move(mode_result));
            continue;
        }
        const RfBudgetModeRecord *record = findRfBudgetModeRecord(budget, mode.id);
        if (!record) {
            mode_result.status = RfBudgetModeStatus::NotBudgeted;
            evaluation.modes.push_back(std::move(mode_result));
            continue;
        }
        mode_result.status = RfBudgetModeStatus::Budgeted;

        const std::vector<double> grid = [&] {
            std::vector<double> points = linearSweepFrequencies(
                mode.config->band_start_Hz, mode.config->band_stop_Hz, budget.point_count);
            for (const auto &point : mode.config->oob_suppression)
                points.push_back(receiverOOBSuppressionFrequency_Hz(*mode.config, point));
            std::sort(points.begin(), points.end());
            points.erase(std::unique(points.begin(), points.end()), points.end());
            return points;
        }();
        RouteState state{budget,
                         record->overrides,
                         evaluator,
                         grid,
                         *mode.config,
                         mode.config->measurement_conditions.input_level_dBm,
                         mode.name,
                         evaluation.reasons,
                         {},
                         std::vector<char>(budget.outputs.size(), 0),
                         std::vector<std::uint16_t>(budget.outputs.size(), 0),
                         {},
                         {},
                         {}};

        std::vector<char> on_path(budget.stages.size(), 0);
        for (std::size_t index = 0; index < budget.stages.size(); ++index) {
            const RfBudgetStage &stage = budget.stages[index];
            for (std::size_t port = 0; port < stage.inputs.size(); ++port) {
                const auto &feed = stage.inputs[port];
                if (!feed || feed->stage)
                    continue;
                const std::vector<RfBudgetPathHop> hops;
                on_path[index] = 1;
                walk(state, index, static_cast<int>(port), hops, 0, on_path, state.grid, 0);
                on_path[index] = 0;
            }
        }
        for (std::size_t o = 0; o < budget.outputs.size(); ++o) {
            if (state.done[o])
                continue;
            const std::uint16_t blocked = state.blocked_reason[o];
            if (blocked != 0) {
                state.unreached.push_back({budget.outputs[o].name, state.reasons.at(blocked)});
                continue;
            }
            state.unreached.push_back({budget.outputs[o].name,
                                       "Output '" + budget.outputs[o].name + "' is not reached."});
        }

        mode_result.cascades = std::move(state.cascades);
        mode_result.unreached = std::move(state.unreached);
        evaluation.modes.push_back(std::move(mode_result));
    }
    return evaluation;
}

const RfBudgetModeResult *findRfBudgetModeResult(const RfBudgetEvaluation &evaluation,
                                                 std::uint32_t mode_id) {
    for (const auto &mode : evaluation.modes) {
        if (mode.mode_id == mode_id)
            return &mode;
    }
    return nullptr;
}

namespace {

std::string formatValue(double value) {
    if (std::isinf(value))
        return value > 0.0 ? "+inf" : "-inf";
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", value);
    return buffer;
}

// "250 Hz", "30 kHz", "30 MHz", "1.2 GHz": four significant digits.
std::string formatFrequency(double hz) {
    char buffer[32];
    const double magnitude = std::abs(hz);
    if (magnitude >= 1.0e9)
        std::snprintf(buffer, sizeof(buffer), "%.4g GHz", hz / 1.0e9);
    else if (magnitude >= 1.0e6)
        std::snprintf(buffer, sizeof(buffer), "%.4g MHz", hz / 1.0e6);
    else if (magnitude >= 1.0e3)
        std::snprintf(buffer, sizeof(buffer), "%.4g kHz", hz / 1.0e3);
    else
        std::snprintf(buffer, sizeof(buffer), "%.4g Hz", hz);
    return buffer;
}

} // namespace

std::string rfBudgetFailureText(const RfBudgetFailure &failure) {
    std::string text = failure.metric +
                       (failure.side == RfBudgetLimitSide::Minimum ? " min " : " max ") +
                       formatValue(failure.limit) + " " + failure.unit + ": worst " +
                       formatValue(failure.worst_value) + " " + failure.unit + " at " +
                       formatFrequency(failure.worst_frequency_Hz);
    if (failure.stage.empty())
        return text + ", no stage breaks it.";
    return text + ", set by stage '" + failure.stage + "' (" + formatValue(failure.stage_value) +
           " " + failure.unit + ").";
}

std::string rfBudgetConditionsText(const ReceiverRequirementsConfig &config) {
    const std::optional<double> &level = config.measurement_conditions.input_level_dBm;
    std::string text =
        level ? "Input level " + formatValue(*level) + " dBm" : std::string("Input level not set");
    if (config.snr)
        text += ", SNR bandwidth " + formatFrequency(config.snr->bandwidth_Hz);
    text += ".";
    if (!level)
        text += " Output power and SNR are not predicted.";
    return text;
}
