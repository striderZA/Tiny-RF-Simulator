#include "rf_budget_cascade.h"

#include "common.h"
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

// Friis and the reciprocal intercept sum for each point. The state that survives from one stage
// to the next carries the infinite no-transmission and the first missing-input reasons.
void fillPoint(std::vector<RfBudgetStageResult> &results, const std::vector<RfBudgetPathHop> &hops,
               std::size_t point, std::optional<double> input_level_dBm,
               std::uint16_t no_level_reason, std::optional<double> bandwidth_Hz,
               std::uint16_t no_bandwidth_reason, RfBudgetReasonTable &reasons) {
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
        } else {
            const double f_stage = std::pow(10.0, nf / 10.0);
            const double f_total = f_previous + (f_stage - 1.0) / gain_before + image_term;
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
            const double denominator = std::pow(10.0, total_nf_dB / 10.0) - 1.0;
            const double numerator = (f_stage - 1.0) / gain_before + image;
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
                                                     std::optional<double> bandwidth_Hz) {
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
        if (hop.response) {
            result.stage = hop.response->stage;
            result.is_mixer = hop.response->is_mixer;
            result.lo_freq_Hz = hop.response->lo_freq_Hz;
            result.image_rejection_dB = hop.response->image_rejection_dB;
            result.sideband = hop.response->sideband;
            const std::size_t port = static_cast<std::size_t>(hop.output_port);
            if (hop.output_port >= 0 && port < hop.response->gain_dB.size())
                result.gain_dB = normalized(hop.response->gain_dB[port], point_count);
            if (hop.output_port >= 0 && port < hop.response->nf_dB.size())
                result.nf_dB = normalized(hop.response->nf_dB[port], point_count);
            result.oip3_dBm = normalized(hop.response->oip3_dBm, point_count);
            result.oip2_dBm = normalized(hop.response->oip2_dBm, point_count);
            result.is_antenna = hop.response->is_antenna;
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
    for (std::size_t point = 0; point < point_count; ++point)
        fillPoint(results, hops, point, input_level_dBm, no_level_reason, bandwidth_Hz,
                  no_bandwidth_reason, reasons);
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
    // Within a mode, a reached mixer has one selected input prefix; downstream outputs share it.
    std::map<const RfBudgetStageResponse *, RfBudgetSeries> image_noise;
};

RfBudgetPathHop *attachSingleMixerImage(RouteState &state, std::vector<RfBudgetPathHop> &hops) {
    auto mixer = hops.end();
    for (auto hop = hops.begin(); hop != hops.end(); ++hop) {
        if (!hop->response->is_mixer)
            continue;
        if (mixer != hops.end())
            return nullptr; // Keep the legacy approximation for multi-conversion outputs.
        mixer = hop;
    }
    if (mixer == hops.end())
        return nullptr;

    auto [cached, inserted] = state.image_noise.try_emplace(mixer->response);
    auto &series = cached->second;
    if (!inserted) {
        if (series.values.empty())
            return nullptr;
        mixer->image_density_W_per_Hz = &series;
        return &*mixer;
    }

    std::vector<const RfBudgetStage *> prefix;
    for (auto hop = hops.begin(); hop != mixer; ++hop) {
        auto stage =
            std::find_if(state.budget.stages.begin(), state.budget.stages.end(),
                         [&](const auto &stage) { return stage.name == hop->response->stage; });
        if (stage->type == "adc" || stage->type == "pfb_channelizer")
            return nullptr;
        prefix.push_back(&*stage);
    }

    const auto &wanted = mixer->input_frequencies_Hz;
    const double lo = mixer->response->lo_freq_Hz;
    series = makeSeries(wanted.size());
    mixer->image_density_W_per_Hz = &series;
    Spectrum source;
    const auto imageAt = [lo](double rf) { return std::abs(2.0 * lo - rf); };
    std::uint16_t degenerate_reason = 0;
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const double image = imageAt(wanted[i]);
        const double wanted_magnitude = std::abs(wanted[i]);
        if (!std::isfinite(image) || wanted_magnitude == 0.0 || image == 0.0 ||
            image == wanted_magnitude) {
            if (!degenerate_reason)
                degenerate_reason =
                    state.reasons.add("Mixer '" + mixer->response->stage +
                                      "': image is not a distinct non-DC frequency.");
            series.reasons[i] = degenerate_reason;
        } else {
            source.frequencies.push_back(image);
        }
    }
    auto &grid = source.frequencies;
    if (grid.empty())
        return &*mixer;
    std::sort(grid.begin(), grid.end());
    grid.erase(std::unique(grid.begin(), grid.end()), grid.end());
    // Some engines need two bins to process noise. Pad a singleton without sampling the pad.
    if (grid.size() == 1 && !prefix.empty())
        grid.insert(grid.begin(), std::nextafter(grid.front(), 0.0));
    source.noise_W.assign(grid.size(), k * T);
    source.noise_total_W = source.noise_W;
    source.phase_deg.assign(grid.size(), 0.0);
    source.bumpGeneration();

    // Keep the first unavailable reason even if a downstream engine regenerates its own flags.
    std::vector<std::uint16_t> unavailable(grid.size());
    const Spectrum *noise = &source;
    for (std::size_t p = 0; p < prefix.size(); ++p) {
        const auto &stage = *prefix[p];
        const auto overrides = state.overrides.find(stage.name);
        noise = &state.evaluator.propagateImageNoise(
            stage, overrides == state.overrides.end() ? nullptr : &overrides->second, *noise,
            hops[p].input_port, hops[p].output_port);
        const bool same_grid =
            noise->frequencies == grid && noise->noise_total_W.size() == grid.size();
        std::uint16_t reason = 0;
        for (std::size_t i = 0; i < grid.size(); ++i) {
            if (unavailable[i])
                continue;
            if (!same_grid || (i < noise->out_of_band.size() && noise->out_of_band[i]) ||
                !std::isfinite(noise->noise_total_W[i]) || noise->noise_total_W[i] < 0.0) {
                if (!reason)
                    reason = state.reasons.add("Stage '" + stage.name +
                                               "': image-frequency noise is unavailable.");
                unavailable[i] = reason;
            }
        }
        if (!same_grid)
            break;
    }
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        if (series.reasons[i])
            continue;
        const auto bin = static_cast<std::size_t>(
            std::lower_bound(grid.begin(), grid.end(), imageAt(wanted[i])) - grid.begin());
        series.reasons[i] = unavailable[bin];
        if (!series.reasons[i])
            series.values[i] = noise->noise_total_W[bin];
    }
    return &*mixer;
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

    // A mixer converts the plane; every other stage keeps it. CHILD frequencies drive the next
    // stage, so an IF filter is evaluated at the mapped IF rather than the RF grid.
    std::vector<double> output_frequencies = plane_frequencies;
    int output_plane = plane;
    if (response.stage_reason == 0 && response.is_mixer) {
        output_frequencies.resize(plane_frequencies.size());
        for (std::size_t i = 0; i < plane_frequencies.size(); ++i)
            output_frequencies[i] = std::abs(plane_frequencies[i] - response.lo_freq_Hz);
        output_plane = plane + 1;
    }

    const int response_outputs =
        std::min<int>(declared_outputs, static_cast<int>(response.gain_dB.size()));
    std::vector<int> selected;
    std::uint16_t dead_reason = 0;
    if (response.stage_reason != 0) {
        dead_reason = response.stage_reason;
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
                    }
                }
                const std::optional<double> bandwidth_Hz =
                    state.config.snr ? std::optional<double>(state.config.snr->bandwidth_Hz)
                                     : std::nullopt;
                auto *image_hop = attachSingleMixerImage(state, child_hops);
                cascade.stages = cascadeRfBudgetPath(child_hops, state.input_level_dBm,
                                                     state.mode_name, state.reasons, bandwidth_Hz);
                if (image_hop)
                    image_hop->image_density_W_per_Hz = nullptr; // Do not pass it to descendants.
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
