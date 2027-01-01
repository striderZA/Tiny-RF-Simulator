#pragma once

#include "rf_budget_cascade.h"

#include <cmath>
#include <limits>

struct RfBudgetPlotMetric {
    const char *label;
    RfBudgetSeries RfBudgetStageResult::*series;
    const char *point_column;
};

inline constexpr RfBudgetPlotMetric kRfBudgetPlotMetrics[] = {
    {"Gain - individual stage (dB)", &RfBudgetStageResult::gain_dB, "Gain (dB)"},
    {"Gain - cumulative (dB)", &RfBudgetStageResult::cumulative_gain_dB, "Cum gain (dB)"},
    {"Noise figure - individual stage (dB)", &RfBudgetStageResult::nf_dB, "Noise figure (dB)"},
    {"Noise figure - cumulative (dB)", &RfBudgetStageResult::cumulative_nf_dB,
     "Cum noise figure (dB)"},
    {"IP3 - stage output-referred OIP3 (dBm)", &RfBudgetStageResult::oip3_dBm, "OIP3 (dBm)"},
    {"IP3 - cumulative input-referred IIP3 (dBm)", &RfBudgetStageResult::cumulative_iip3_dBm,
     "Cum IIP3 (dBm)"},
    {"IP3 - cumulative output-referred OIP3 (dBm)", &RfBudgetStageResult::oip3_out_dBm, nullptr},
    {"Signal power - stage output (dBm)", &RfBudgetStageResult::level_dBm, "Level (dBm)"},
    {"SNR - cumulative output (dB)", nullptr, nullptr},
    {"Noise figure share - path contribution (%)", &RfBudgetStageResult::nf_share_percent,
     "Noise figure share (%)"},
    {"P1dB headroom - individual stage (dB)", &RfBudgetStageResult::p1db_headroom_dB,
     "P1dB head (dB)"},
    {"MDS - cumulative input-referred (dBm)", &RfBudgetStageResult::mds_dBm, "MDS (dBm)"},
    {"SFDR - cumulative (dB)", &RfBudgetStageResult::sfdr_dB, "SFDR (dB)"},
    {"DR2 - cumulative (dB)", &RfBudgetStageResult::dr2_dB, nullptr},
    {"DR3 - cumulative (dB)", &RfBudgetStageResult::dr3_dB, "DR3 (dB)"},
    {"P1dB - cumulative output-referred (dBm)", &RfBudgetStageResult::p1db_out_dBm,
     "P1dB out (dBm)"},
    {"EIRP - TX antenna output (dBm)", &RfBudgetStageResult::eirp_dBm, "EIRP (dBm)"},
    {"Image noise - input-referred (dB above kT)", &RfBudgetStageResult::image_noise_dB,
     "Image noise (dB)"},
    {"Fold noise - ADC input-referred (dB above kT)", &RfBudgetStageResult::fold_noise_dB,
     "Fold noise (dB)"},
    {"Phase-noise-limited SNR - cumulative (dB)", &RfBudgetStageResult::phase_noise_snr_dB,
     "PN SNR (dB)"},
    {"Reciprocal mixing floor - cumulative output-referred (dBm)",
     &RfBudgetStageResult::reciprocal_mixing_floor_dBm, "RM floor (dBm)"},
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
