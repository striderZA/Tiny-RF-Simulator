#pragma once

#include "rf_budget_cascade.h"

#include <cmath>
#include <limits>

struct RfBudgetPlotMetric {
    const char *label;
    RfBudgetSeries RfBudgetStageResult::*series;
};

inline constexpr RfBudgetPlotMetric kRfBudgetPlotMetrics[] = {
    {"Gain - individual stage (dB)", &RfBudgetStageResult::gain_dB},
    {"Gain - cumulative (dB)", &RfBudgetStageResult::cumulative_gain_dB},
    {"Noise figure - individual stage (dB)", &RfBudgetStageResult::nf_dB},
    {"Noise figure - cumulative (dB)", &RfBudgetStageResult::cumulative_nf_dB},
    {"IP3 - stage output-referred OIP3 (dBm)", &RfBudgetStageResult::oip3_dBm},
    {"IP3 - cumulative input-referred IIP3 (dBm)", &RfBudgetStageResult::cumulative_iip3_dBm},
    {"IP3 - cumulative output-referred OIP3 (dBm)", &RfBudgetStageResult::oip3_out_dBm},
    {"Signal power - stage output (dBm)", &RfBudgetStageResult::level_dBm},
    {"SNR - cumulative output (dB)", nullptr},
    {"Noise figure share - path contribution (%)", &RfBudgetStageResult::nf_share_percent},
    {"P1dB headroom - individual stage (dB)", &RfBudgetStageResult::p1db_headroom_dB},
    {"MDS - cumulative input-referred (dBm)", &RfBudgetStageResult::mds_dBm},
    {"SFDR - cumulative (dB)", &RfBudgetStageResult::sfdr_dB},
    {"DR2 - cumulative (dB)", &RfBudgetStageResult::dr2_dB},
    {"DR3 - cumulative (dB)", &RfBudgetStageResult::dr3_dB},
    {"P1dB - cumulative output-referred (dBm)", &RfBudgetStageResult::p1db_out_dBm},
    {"EIRP - TX antenna output (dBm)", &RfBudgetStageResult::eirp_dBm},
    {"Image noise - input-referred (dB above kT)", &RfBudgetStageResult::image_noise_dB},
};

inline double rfBudgetPlotValue(const RfBudgetPlotMetric &metric, const RfBudgetStageResult &stage,
                                std::size_t point, const ReceiverRequirementsConfig *config) {
    const auto &series = stage.*(metric.series ? metric.series : &RfBudgetStageResult::mds_dBm);
    const double missing = std::numeric_limits<double>::quiet_NaN();
    double value = point < series.values.size() ? series.values[point] : missing;
    if (!metric.series) {
        if (!config || !config->measurement_conditions.input_level_dBm)
            return missing;
        value = *config->measurement_conditions.input_level_dBm - value;
    }
    return std::isfinite(value) ? value : missing;
}
