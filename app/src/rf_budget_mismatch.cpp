#include "rf_budget_mismatch.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

const RfBudgetStage *findBudgetStage(const RfBudget &budget, const std::string &name) {
    for (const RfBudgetStage &stage : budget.stages) {
        if (stage.name == name)
            return &stage;
    }
    return nullptr;
}

bool hasFiniteGain(const RfBudgetSeries &series) {
    for (double value : series.values) {
        if (std::isfinite(value))
            return true;
    }
    return false;
}

std::string firstGainReason(const RfBudgetSeries &series, const RfBudgetReasonTable &reasons) {
    for (std::size_t i = 0; i < series.values.size() && i < series.reasons.size(); ++i) {
        if (!std::isfinite(series.values[i]) && series.reasons[i] != 0)
            return reasons.at(series.reasons[i]);
    }
    return {};
}

void appendUnique(std::vector<std::string> &warnings, const std::string &warning) {
    if (std::find(warnings.begin(), warnings.end(), warning) == warnings.end())
        warnings.push_back(warning);
}

} // namespace

RfBudgetMismatchResult analyzeRfBudgetMismatch(const RfBudget &budget,
                                               const RfBudgetCascade &cascade,
                                               const RfBudgetReasonTable &reasons,
                                               const ComponentLibrary &library,
                                               const RfBudgetMismatchOptions &options) {
    RfBudgetMismatchResult result;
    result.output = cascade.output;
    if (cascade.frequencies_Hz.empty()) {
        result.unavailable_reason = "The selected output has no evaluated frequency grid.";
        return result;
    }
    for (const RfBudgetStageResult &stage : cascade.stages) {
        if (stage.is_mixer || stage.plane != 0) {
            result.unavailable_reason =
                "Stage '" + stage.stage +
                "' converts between frequency planes; the 2-port mismatch cascade is "
                "same-frequency only.";
            return result;
        }
    }

    const std::vector<double> &frequencies = cascade.frequencies_Hz;
    std::vector<mismatch_analysis::Block> blocks;
    blocks.reserve(cascade.stages.size());
    result.stages.reserve(cascade.stages.size());

    for (const RfBudgetStageResult &stage_result : cascade.stages) {
        const RfBudgetStage *stage = findBudgetStage(budget, stage_result.stage);
        if (!stage) {
            result.unavailable_reason =
                "Stage '" + stage_result.stage + "' is no longer in the budget.";
            result.warnings.push_back(result.unavailable_reason);
            return result;
        }

        RfBudgetMismatchStage summary;
        summary.stage = stage->name;
        summary.type = stage->type;
        summary.part_number = stage->part_number;

        mismatch_analysis::Block block;
        bool has_block = false;

        if (stage->source == RfBudgetStageSource::Library) {
            const auto matches = library.highestRankedMatches(stage->type, stage->part_number);
            std::string load_error;
            if (matches.size() == 1) {
                mismatch_analysis::Block loaded =
                    mismatch_analysis::loadBlock(matches.front()->source_path, stage->name);
                if (loaded.loaded()) {
                    block = std::move(loaded);
                    has_block = true;
                    summary.used_two_port_data = true;
                    summary.source = block.data_path.empty() ? block.source_path : block.data_path;
                    summary.status = "2-port S-parameters";
                } else {
                    load_error = loaded.error;
                }
            } else if (matches.size() > 1) {
                load_error = "Library part '" + stage->part_number + "' (" + stage->type +
                             ") is ambiguous in the component library.";
            } else {
                load_error = "Library part '" + stage->part_number + "' (" + stage->type +
                             ") is not in the component library.";
            }
            if (!has_block && !load_error.empty()) {
                appendUnique(result.warnings, "Stage '" + stage->name + "': " + load_error +
                                                  " Using its evaluated gain-only 2-port.");
            }
        }

        if (!has_block) {
            const RfBudgetSeries &gain = stage_result.gain_dB;
            if (gain.values.size() != frequencies.size() || !hasFiniteGain(gain)) {
                std::string reason = firstGainReason(gain, reasons);
                if (reason.empty())
                    reason = "Stage '" + stage->name + "' has no evaluated gain on the sweep.";
                result.unavailable_reason = reason;
                result.warnings.push_back(reason);
                return result;
            }
            std::vector<double> linear_gains;
            linear_gains.reserve(frequencies.size());
            bool zeroed_nonfinite = false;
            for (double value : gain.values) {
                if (!std::isfinite(value)) {
                    linear_gains.push_back(0.0);
                    zeroed_nonfinite = true;
                } else {
                    linear_gains.push_back(std::pow(10.0, value / 20.0));
                }
            }
            if (zeroed_nonfinite)
                appendUnique(result.warnings,
                             "Stage '" + stage->name +
                                 "': non-finite evaluated gain points are modeled as zero "
                                 "transmission.");
            const std::string source_label =
                stage->source == RfBudgetStageSource::Library
                    ? (stage->part_number.empty() ? stage->type : stage->part_number)
                    : "(idealized power model)";
            block = mismatch_analysis::makeGainBlock(stage->name, source_label, frequencies,
                                                     linear_gains);
            if (!block.loaded()) {
                result.unavailable_reason = "Stage '" + stage->name + "': " + block.error;
                result.warnings.push_back(result.unavailable_reason);
                return result;
            }
            summary.source = source_label;
            summary.status = "Gain-only (no S11/S22 data)";
            has_block = true;
        }

        summary.has_s11 = block.has_s11;
        summary.has_s22 = block.has_s22;
        summary.has_noise = !block.noise_parameters.empty();
        if (block.data.loaded() && !block.data.freqs().empty()) {
            summary.frequency_min_Hz = block.data.freqs().front();
            summary.frequency_max_Hz = block.data.freqs().back();
        }
        result.stages.push_back(std::move(summary));
        blocks.push_back(std::move(block));
    }

    result.cascade = mismatch_analysis::cascade(blocks, frequencies, options.source_resistance_ohm,
                                                options.source_reactance_ohm);
    for (const std::string &warning : result.cascade.warnings)
        appendUnique(result.warnings, warning);
    if (!result.cascade.computable) {
        result.unavailable_reason = result.warnings.empty()
                                        ? "The S-parameter cascade could not be evaluated."
                                        : result.warnings.front();
        return result;
    }
    result.available = true;
    return result;
}
