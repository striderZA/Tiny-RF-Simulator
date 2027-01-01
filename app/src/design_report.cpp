#include "design_report.h"

#include "receiver_requirements_widget.h"
#include "schematic_export.h"
#include "ui_tokens.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace design_report {
namespace {

constexpr const char *kDocumentTitle = "Design Review Report";

std::string formatValue(double value, int decimals = 2) {
    char text[48];
    std::snprintf(text, sizeof(text), "%.*f", decimals, value);
    return text;
}

// Three decimals with trailing zeros trimmed to two, as the views print dB.
std::string formatDb(double value) {
    std::string text = formatValue(value, 3);
    const std::size_t dot = text.find('.');
    if (dot == std::string::npos)
        return text;
    std::size_t end = text.size();
    while (end > dot + 3 && text[end - 1] == '0')
        --end;
    text.erase(end);
    return text;
}

// "250 Hz", "30 kHz", "30 MHz", "1.2 GHz": four significant digits.
std::string formatFrequency(double hz) {
    char text[48];
    const double magnitude = std::abs(hz);
    if (magnitude >= 1.0e9)
        std::snprintf(text, sizeof(text), "%.4g GHz", hz / 1.0e9);
    else if (magnitude >= 1.0e6)
        std::snprintf(text, sizeof(text), "%.4g MHz", hz / 1.0e6);
    else if (magnitude >= 1.0e3)
        std::snprintf(text, sizeof(text), "%.4g kHz", hz / 1.0e3);
    else
        std::snprintf(text, sizeof(text), "%.4g Hz", hz);
    return text;
}

// Report provenance in Hz without unit scaling or rounding. Fixed to_chars uses
// the shortest round-trip decimal; the buffer fits even subnormal IEEE doubles.
std::string exactFrequency(double hz) {
    char text[350];
    const auto result = std::to_chars(text, text + sizeof(text), hz, std::chars_format::fixed);
    return std::string(text, result.ptr) + " Hz";
}

std::string rangeText(double low, double high) {
    if (low == high)
        return formatDb(low);
    std::string low_text = formatDb(low);
    std::string high_text = formatDb(high);
    if (low_text == high_text) {
        low_text = formatValue(low, 6);
        high_text = formatValue(high, 6);
    }
    return low_text + " to " + high_text;
}

const char *requirementStatusText(ReceiverRequirementStatus status) {
    switch (status) {
    case ReceiverRequirementStatus::NotConfigured:
        return "Not configured";
    case ReceiverRequirementStatus::InvalidConfiguration:
        return "Invalid configuration";
    case ReceiverRequirementStatus::Incomplete:
        return "Incomplete";
    case ReceiverRequirementStatus::Pass:
        return "Pass";
    case ReceiverRequirementStatus::Fail:
        return "Fail";
    }
    return "Incomplete";
}

const char *statusClass(ReceiverRequirementStatus status) {
    switch (status) {
    case ReceiverRequirementStatus::Pass:
        return "pass";
    case ReceiverRequirementStatus::Fail:
        return "fail";
    case ReceiverRequirementStatus::NotConfigured:
    case ReceiverRequirementStatus::InvalidConfiguration:
        return "neutral";
    case ReceiverRequirementStatus::Incomplete:
        return "incomplete";
    }
    return "neutral";
}

std::string statusBadge(ReceiverRequirementStatus status) {
    return "<span class=\"status " + std::string(statusClass(status)) + "\">" +
           htmlEscape(requirementStatusText(status)) + "</span>";
}

const char *budgetStatusText(RfBudgetModeStatus status) {
    switch (status) {
    case RfBudgetModeStatus::Budgeted:
        return "Budgeted";
    case RfBudgetModeStatus::NotBudgeted:
        return "Not budgeted";
    case RfBudgetModeStatus::NotConfigured:
        return "Not configured";
    }
    return "Not configured";
}

std::string unavailableText(const std::string &reason) {
    if (reason.empty())
        return "unavailable";
    return "unavailable (" + reason + ")";
}

std::string reasonFor(const RfBudgetSeries &series, const RfBudgetReasonTable &reasons,
                      std::size_t index) {
    if (index >= series.reasons.size())
        return std::string();
    return reasons.at(series.reasons[index]);
}

// The first non-empty reason among the in-band points, so a wholly unavailable
// range still says why.
std::string firstReason(const RfBudgetSeries &series, const RfBudgetReasonTable &reasons,
                        const std::vector<double> &frequencies, double low_Hz, double high_Hz) {
    const std::size_t count = std::min(series.values.size(), frequencies.size());
    for (std::size_t index = 0; index < count; ++index) {
        const double frequency = frequencies[index];
        if (!std::isfinite(frequency) || frequency < low_Hz || frequency > high_Hz)
            continue;
        const std::string reason = reasonFor(series, reasons, index);
        if (!reason.empty())
            return reason;
    }
    return std::string();
}

// The finite in-band range of one series, or "unavailable" with the reason.
// NaN and +/-inf are not published readouts.
std::string seriesRangeText(const RfBudgetSeries &series, const RfBudgetReasonTable &reasons,
                            const std::vector<double> &frequencies, double low_Hz, double high_Hz) {
    bool any = false;
    double low = 0.0;
    double high = 0.0;
    const std::size_t count = std::min(series.values.size(), frequencies.size());
    for (std::size_t index = 0; index < count; ++index) {
        const double frequency = frequencies[index];
        if (!std::isfinite(frequency) || frequency < low_Hz || frequency > high_Hz)
            continue;
        const double value = series.values[index];
        if (!std::isfinite(value))
            continue;
        if (!any) {
            low = high = value;
            any = true;
            continue;
        }
        low = std::min(low, value);
        high = std::max(high, value);
    }
    if (!any)
        return unavailableText(firstReason(series, reasons, frequencies, low_Hz, high_Hz));
    return rangeText(low, high);
}

std::string observedText(const ReceiverMetricEvaluation &metric, const char *unit) {
    if (!metric.observed_min || !metric.observed_max)
        return "-";
    return rangeText(*metric.observed_min, *metric.observed_max) + " " + unit;
}

std::string limitRange(const std::optional<double> &low, const std::optional<double> &high,
                       const char *unit) {
    if (low && high)
        return "min " + formatDb(*low) + " " + unit + ", max " + formatDb(*high) + " " + unit;
    if (high)
        return "max " + formatDb(*high) + " " + unit;
    if (low)
        return "min " + formatDb(*low) + " " + unit;
    return "-";
}

const ReceiverRequirementsConfig *configForMode(const Inputs &inputs, std::uint32_t mode_id) {
    if (!inputs.requirements)
        return nullptr;
    for (const ReceiverRequirementsMode &mode : inputs.requirements->modes) {
        if (mode.id == mode_id)
            return mode.config ? &*mode.config : nullptr;
    }
    return nullptr;
}

std::string modeConditions(const ReceiverRequirementsConfig &config) {
    std::string text = "Band " + formatFrequency(config.band_start_Hz) + " to " +
                       formatFrequency(config.band_stop_Hz) + ". ";
    if (config.measurement_conditions.input_level_dBm)
        text +=
            "Input level " + formatDb(*config.measurement_conditions.input_level_dBm) + " dBm. ";
    else
        text += "Input level not set. ";
    if (config.snr)
        text += "SNR bandwidth " + formatFrequency(config.snr->bandwidth_Hz) + ". ";
    if (config.input_p1db_min_dBm && config.measurement_conditions.p1db) {
        const auto &p1db = *config.measurement_conditions.p1db;
        text += "P1dB input sweep " + formatDb(p1db.input_start_dBm) + " to " +
                formatDb(p1db.input_stop_dBm) + " dBm in " + formatDb(p1db.input_step_dB) +
                " dB steps.";
    }
    return text;
}

void appendMetricRow(std::ostringstream &out, const char *name, const std::string &limit,
                     const std::string &observed, ReceiverRequirementStatus status) {
    out << "<tr><td>" << htmlEscape(name) << "</td><td>" << htmlEscape(limit) << "</td><td>"
        << htmlEscape(observed) << "</td><td>" << statusBadge(status) << "</td></tr>\n";
}

// Keep configured limits and metric names identical across both formats and evidence sources.
template <typename Row>
bool visitConfiguredMetrics(const ReceiverRequirementsConfig &config,
                            const ReceiverRequirementsEvaluation &evaluation, Row row) {
    if (config.gain)
        row("Gain", limitRange(config.gain->minimum_dB, config.gain->maximum_dB, "dB"),
            evaluation.gain, "dB");
    if (config.nf_max_dB)
        row("Noise figure", limitRange({}, config.nf_max_dB, "dB"), evaluation.noise_figure, "dB");
    if (config.output_power)
        row("Output power",
            limitRange(config.output_power->minimum_dBm, config.output_power->maximum_dBm, "dBm"),
            evaluation.output_power, "dBm");
    if (config.iip3_min_dBm)
        row("IIP3", limitRange(config.iip3_min_dBm, {}, "dBm"), evaluation.iip3, "dBm");
    if (config.input_p1db_min_dBm)
        row("Input P1dB", limitRange(config.input_p1db_min_dBm, {}, "dBm"), evaluation.p1db, "dBm");
    if (config.snr)
        row("SNR",
            "min " + formatDb(config.snr->minimum_dB) + " dB at " +
                formatFrequency(config.snr->bandwidth_Hz),
            evaluation.snr, "dB");
    if (!config.oob_suppression.empty()) {
        std::string limit =
            "min " + formatDb(config.oob_suppression.front().min_dB) + " dB below the in-band gain";
        if (config.oob_suppression.size() > 1)
            limit += " (" + std::to_string(config.oob_suppression.size()) + " points)";
        row("Out-of-band suppression", limit, evaluation.oob_suppression, "dB");
    }
    return config.gain || config.nf_max_dB || config.output_power || config.iip3_min_dBm ||
           config.input_p1db_min_dBm || config.snr || !config.oob_suppression.empty();
}

bool appendConfiguredMetricRows(std::ostringstream &out, const ReceiverRequirementsConfig &config,
                                const ReceiverRequirementsEvaluation &evaluation) {
    return visitConfiguredMetrics(
        config, evaluation,
        [&](const char *name, const std::string &limit, const auto &metric, const char *unit) {
            appendMetricRow(out, name, limit, observedText(metric, unit), metric.status);
        });
}

void appendTableHead(std::ostringstream &out, const std::vector<std::string> &columns) {
    out << "<thead><tr>";
    for (const std::string &column : columns)
        out << "<th>" << htmlEscape(column) << "</th>";
    out << "</tr></thead>\n";
}

int statusRank(ReceiverRequirementStatus status) {
    switch (status) {
    case ReceiverRequirementStatus::Fail:
        return 5;
    case ReceiverRequirementStatus::InvalidConfiguration:
        return 4;
    case ReceiverRequirementStatus::Incomplete:
        return 3;
    case ReceiverRequirementStatus::Pass:
        return 2;
    case ReceiverRequirementStatus::NotConfigured:
        return 1;
    }
    return 0;
}

ReceiverRequirementStatus worseStatus(ReceiverRequirementStatus left,
                                      ReceiverRequirementStatus right) {
    return statusRank(left) >= statusRank(right) ? left : right;
}

void mergeMetric(ReceiverMetricEvaluation &target, const ReceiverMetricEvaluation &source) {
    target.status = worseStatus(target.status, source.status);
    if (source.observed_min)
        target.observed_min = target.observed_min
                                  ? std::min(*target.observed_min, *source.observed_min)
                                  : source.observed_min;
    if (source.observed_max)
        target.observed_max = target.observed_max
                                  ? std::max(*target.observed_max, *source.observed_max)
                                  : source.observed_max;
}

// A mode can reach several outputs with different verdicts. The compliance
// matrix reports the worst status and the union of the observed ranges, so a
// passing first output cannot hide a failing later one.
ReceiverRequirementsEvaluation aggregateVerdict(const RfBudgetModeResult &mode) {
    ReceiverRequirementsEvaluation result;
    // No reached output means nothing was judged; the default Incomplete
    // evaluation says that, while NotConfigured would claim no limits exist.
    if (mode.cascades.empty())
        return result;
    // A default metric reads Incomplete, which outranks Pass. Start every
    // metric at NotConfigured so a mode whose outputs all pass aggregates to
    // Pass instead of Incomplete.
    result.gain.status = ReceiverRequirementStatus::NotConfigured;
    result.noise_figure.status = ReceiverRequirementStatus::NotConfigured;
    result.output_power.status = ReceiverRequirementStatus::NotConfigured;
    result.iip3.status = ReceiverRequirementStatus::NotConfigured;
    result.p1db.status = ReceiverRequirementStatus::NotConfigured;
    result.snr.status = ReceiverRequirementStatus::NotConfigured;
    result.oob_suppression.status = ReceiverRequirementStatus::NotConfigured;
    result.overall = ReceiverRequirementStatus::NotConfigured;
    for (const RfBudgetCascade &cascade : mode.cascades) {
        const ReceiverRequirementsEvaluation &verdict = cascade.verdict;
        mergeMetric(result.gain, verdict.gain);
        mergeMetric(result.noise_figure, verdict.noise_figure);
        mergeMetric(result.output_power, verdict.output_power);
        mergeMetric(result.iip3, verdict.iip3);
        mergeMetric(result.p1db, verdict.p1db);
        mergeMetric(result.snr, verdict.snr);
        mergeMetric(result.oob_suppression, verdict.oob_suppression);
        result.snr_measured = result.snr_measured || verdict.snr_measured;
        result.overall = worseStatus(result.overall, verdict.overall);
    }
    return result;
}

void appendRequirementsSection(std::ostringstream &out, const Inputs &inputs) {
    out << "<section id=\"requirements\">\n<h2>Receiver requirements — Budget prediction</h2>\n"
           "<p>Predicted from RF budget cascades, not measured on the live circuit.</p>\n";
    if (!inputs.requirements || inputs.requirements->modes.empty()) {
        out << "<p class=\"empty\">No receiver requirements are configured.</p>\n</section>\n";
        return;
    }
    if (!inputs.requirements->invalid_reason.empty()) {
        out << "<p class=\"failure\">" << htmlEscape(inputs.requirements->invalid_reason)
            << "</p>\n</section>\n";
        return;
    }
    for (const ReceiverRequirementsMode &mode : inputs.requirements->modes) {
        out << "<h3>" << htmlEscape(mode.name) << " ";
        const RfBudgetModeResult *budget =
            inputs.evaluation ? findRfBudgetModeResult(*inputs.evaluation, mode.id) : nullptr;
        const ReceiverRequirementsEvaluation evaluation =
            budget ? aggregateVerdict(*budget) : ReceiverRequirementsEvaluation{};
        if (budget)
            out << statusBadge(evaluation.overall);
        out << "</h3>\n";
        if (!mode.config) {
            out << "<p class=\"empty\">Not configured.</p>\n";
            continue;
        }
        out << "<p class=\"config\">" << htmlEscape(modeConditions(*mode.config)) << "</p>\n";

        out << "<table>\n";
        appendTableHead(out, {"Metric", "Limit", "Predicted range", "Predicted verdict"});
        out << "<tbody>\n";
        const bool any = appendConfiguredMetricRows(out, *mode.config, evaluation);
        if (!any)
            out << "<tr><td colspan=\"4\" class=\"empty\">No limits configured.</td></tr>\n";
        out << "<tr class=\"overall\"><td>Overall</td><td>-</td><td>-</td><td>"
            << statusBadge(evaluation.overall) << "</td></tr>\n";
        out << "</tbody>\n</table>\n";

        if (budget) {
            bool any_point = false;
            for (const RfBudgetCascade &cascade : budget->cascades) {
                for (const ReceiverOOBSuppressionEvaluation &point : cascade.verdict.oob_points) {
                    if (!any_point) {
                        out << "<ul class=\"points\">\n";
                        any_point = true;
                    }
                    out << "<li>Output " << htmlEscape(cascade.output) << " at "
                        << htmlEscape(formatFrequency(point.frequency_Hz)) << ": suppression "
                        << htmlEscape(point.suppression_dB ? formatDb(*point.suppression_dB) + " dB"
                                                           : "unavailable")
                        << " (minimum " << htmlEscape(formatDb(point.min_dB)) << " dB) "
                        << statusBadge(point.status) << "</li>\n";
                }
            }
            if (any_point)
                out << "</ul>\n";
        }
    }
    out << "</section>\n";
}

const ReceiverRequirementsMode *selectedMode(const Inputs &inputs) {
    if (!inputs.requirements || inputs.requirements->selected >= inputs.requirements->modes.size())
        return nullptr;
    return &inputs.requirements->modes[inputs.requirements->selected];
}

std::string measurementUnavailableReason(const Inputs &inputs,
                                         const ReceiverRequirementsMode *mode) {
    if (inputs.requirements && !inputs.requirements->invalid_reason.empty())
        return inputs.requirements->invalid_reason;
    if (mode && !mode->config)
        return "No requirements configured for the selected mode.";
    return "No live Receiver Requirements result available.";
}

template <typename Row>
void visitMeasurementContext(const Inputs &inputs, const ReceiverRequirementsMode &mode, Row row) {
    const auto &context = inputs.measured->context;
    const auto &config = *mode.config;
    row("Point A", context.point_a);
    row("Point B", context.point_b);
    row("Sweep", context.sweep_start_Hz && context.sweep_stop_Hz
                     ? "Same Plane, " + exactFrequency(*context.sweep_start_Hz) + " to " +
                           exactFrequency(*context.sweep_stop_Hz) + " (" +
                           std::to_string(context.sweep_points) + " points)"
                     : "Unavailable");
    row("Requirements band",
        exactFrequency(config.band_start_Hz) + " to " + exactFrequency(config.band_stop_Hz));
    if (inputs.measurement_stimulus_dBm)
        row("Analyzer stimulus level", formatDb(*inputs.measurement_stimulus_dBm) + " dBm");
    if (config.nf_max_dB && context.sweep_points != 0)
        row("Noise figure method",
            inputs.measurement_y_factor_enr_dB
                ? "Y-factor, ENR " + formatDb(*inputs.measurement_y_factor_enr_dB) + " dB"
                : "kT");
    if (config.output_power)
        row("Output power input level",
            config.measurement_conditions.input_level_dBm
                ? formatDb(*config.measurement_conditions.input_level_dBm) + " dBm"
                : "Not set; output power cannot be measured");
    if (config.snr) {
        row("SNR bandwidth", formatFrequency(config.snr->bandwidth_Hz));
        row("SNR input level",
            config.measurement_conditions.input_level_dBm
                ? formatDb(*config.measurement_conditions.input_level_dBm) + " dBm"
                : "Not set; SNR cannot be measured");
    }
    if (!config.oob_suppression.empty())
        row("Out-of-band points",
            std::to_string(config.oob_suppression.size()) + " at analyzer stimulus level");
    if (config.iip3_min_dBm) {
        if (const auto &iip3 = config.measurement_conditions.iip3) {
            row("IIP3 tone spacing", formatFrequency(iip3->tone_spacing_Hz));
            row("IIP3 input sweep", formatDb(iip3->input_start_dBm) + " to " +
                                        formatDb(iip3->input_stop_dBm) + " dBm in " +
                                        formatDb(iip3->input_step_dB) + " dB steps");
        } else {
            row("IIP3 conditions", "Not set; IIP3 cannot be measured");
        }
    }
    if (config.input_p1db_min_dBm) {
        if (const auto &p1db = config.measurement_conditions.p1db) {
            row("P1dB input sweep", formatDb(p1db->input_start_dBm) + " to " +
                                        formatDb(p1db->input_stop_dBm) + " dBm in " +
                                        formatDb(p1db->input_step_dB) + " dB steps");
        } else {
            row("P1dB conditions", "Not set; P1dB cannot be measured");
        }
    }
    if (!context.reason.empty())
        row("Unavailable or incomplete reason", context.reason);
    if (!inputs.measurement_correspondence.empty())
        row("Path correspondence", inputs.measurement_correspondence);
    const auto coverage = receiverMeasuredCoverage(config);
    row("Coverage", "Measured Overall covers: " + (coverage.empty() ? "none" : coverage) + ".");
}

void appendMeasuredSection(std::ostringstream &out, const Inputs &inputs) {
    out << "<section id=\"measured-requirements\">\n<h2>Live measured Receiver Requirements</h2>\n";
    const auto *mode = selectedMode(inputs);
    if (!mode || !mode->config || !inputs.measured) {
        out << "<p class=\"empty\">";
        if (mode)
            out << htmlEscape(mode->name) << ": ";
        out << htmlEscape(measurementUnavailableReason(inputs, mode)) << "</p>\n</section>\n";
        return;
    }
    out << "<h3>" << htmlEscape(mode->name) << "</h3>\n<dl>\n";
    visitMeasurementContext(inputs, *mode, [&](const char *label, const std::string &value) {
        out << "<dt>" << htmlEscape(label) << "</dt><dd>" << htmlEscape(value) << "</dd>\n";
    });
    out << "</dl>\n<table>\n";
    appendTableHead(out, {"Metric", "Limit", "Measured range", "Measured verdict"});
    out << "<tbody>\n";
    const auto &result = inputs.measured->result;
    visitConfiguredMetrics(
        *mode->config, result,
        [&](const char *name, const std::string &limit, const auto &metric, const char *unit) {
            appendMetricRow(out, name, limit, observedText(metric, unit), metric.status);
        });
    appendMetricRow(out, "Measured Overall", "-", "-", result.overall);
    out << "</tbody>\n</table>\n";
    bool any_point = false;
    for (const ReceiverOOBSuppressionEvaluation &point : result.oob_points) {
        if (point.status == ReceiverRequirementStatus::NotConfigured)
            continue;
        if (!any_point) {
            out << "<ul class=\"points\">\n";
            any_point = true;
        }
        out << "<li>Measured out-of-band at " << htmlEscape(formatFrequency(point.frequency_Hz))
            << ": suppression "
            << htmlEscape(point.suppression_dB ? formatDb(*point.suppression_dB) + " dB"
                                               : "unavailable")
            << " (minimum " << htmlEscape(formatDb(point.min_dB)) << " dB) "
            << statusBadge(point.status) << "</li>\n";
    }
    if (any_point)
        out << "</ul>\n";
    out << "</section>\n";
}

void appendMeasuredCsv(std::ostringstream &out, const Inputs &inputs) {
    out << "\n# Live measured Receiver Requirements context\nMode,Field,Value\n";
    const auto *mode = selectedMode(inputs);
    if (!mode || !mode->config || !inputs.measured) {
        out << (mode ? csvField(mode->name) : "") << ",Availability,"
            << csvField(measurementUnavailableReason(inputs, mode)) << "\n";
        return;
    }
    const std::string name = csvField(mode->name);
    visitMeasurementContext(inputs, *mode, [&](const char *label, const std::string &value) {
        out << name << ',' << csvField(label) << ',' << csvField(value) << '\n';
    });
    out << "\n# Live measured Receiver Requirements\nMode,Metric,Measured verdict,Limit,Measured "
           "range\n";
    const auto &result = inputs.measured->result;
    visitConfiguredMetrics(*mode->config, result,
                           [&](const char *metric_name, const std::string &limit,
                               const auto &metric, const char *unit) {
                               out << name << ',' << csvField(metric_name) << ','
                                   << requirementStatusText(metric.status) << ',' << csvField(limit)
                                   << ',' << csvField(observedText(metric, unit)) << '\n';
                           });
    out << name << ",Measured Overall," << requirementStatusText(result.overall) << ",,\n";
}

void appendVerdictTable(std::ostringstream &out, const ReceiverRequirementsConfig &config,
                        const ReceiverRequirementsEvaluation &evaluation) {
    out << "<table>\n";
    appendTableHead(out, {"Metric", "Limit", "Predicted range", "Predicted verdict"});
    out << "<tbody>\n";
    appendConfiguredMetricRows(out, config, evaluation);
    out << "<tr class=\"overall\"><td>Overall</td><td>-</td><td>-</td><td>"
        << statusBadge(evaluation.overall) << "</td></tr>\n";
    out << "</tbody>\n</table>\n";
}

void appendFiguresTable(std::ostringstream &out, const RfBudgetCascade &cascade,
                        const ReceiverRequirementsConfig &config) {
    const RfBudgetOutputFigures figures = summarizeRfBudgetFigures(cascade, config);
    struct Row {
        const char *name;
        const char *unit;
        const RfBudgetFigureRange *range;
    };
    const Row rows[] = {
        {"Noise floor", "dBm", &figures.noise_floor_dBm},
        {"MDS", "dBm", &figures.mds_dBm},
        {"SFDR", "dB", &figures.sfdr_dB},
        {"DR2", "dB", &figures.dr2_dB},
        {"DR3", "dB", &figures.dr3_dB},
        {"OIP3 out", "dBm", &figures.oip3_out_dBm},
        {"P1dB out", "dBm", &figures.p1db_out_dBm},
        {"EIRP", "dBm", &figures.eirp_dBm},
        {"Phase-noise-limited SNR", "dB", &figures.phase_noise_snr_dB},
        {"Reciprocal mixing floor", "dBm", &figures.reciprocal_mixing_floor_dBm},
    };
    out << "<table class=\"figures\">\n";
    appendTableHead(out, {"Figure of merit", "Minimum", "Maximum"});
    out << "<tbody>\n";
    for (const Row &row : rows) {
        const std::string unit = std::string(" ") + row.unit;
        const std::string low =
            row.range->minimum ? formatDb(*row.range->minimum) + unit : std::string("unavailable");
        const std::string high =
            row.range->maximum ? formatDb(*row.range->maximum) + unit : std::string("unavailable");
        out << "<tr><td>" << htmlEscape(row.name) << "</td><td>" << htmlEscape(low) << "</td><td>"
            << htmlEscape(high) << "</td></tr>\n";
    }
    out << "</tbody>\n</table>\n";
}

void appendStageTable(std::ostringstream &out, const RfBudgetCascade &cascade,
                      const ReceiverRequirementsConfig &config,
                      const RfBudgetReasonTable &reasons) {
    // Transposed: one heading and one metric table per stage, so the page
    // never scrolls sideways. Optional columns carry their units in the
    // header.
    const struct {
        const char *label;
        const RfBudgetSeries RfBudgetStageResult::*member;
    } metric_columns[] = {
        {"Gain (dB)", &RfBudgetStageResult::gain_dB},
        {"NF (dB)", &RfBudgetStageResult::nf_dB},
        {"OIP3 (dBm)", &RfBudgetStageResult::oip3_dBm},
        {"Cumulative gain (dB)", &RfBudgetStageResult::cumulative_gain_dB},
        {"Cumulative NF (dB)", &RfBudgetStageResult::cumulative_nf_dB},
        {"IIP3 (dBm)", &RfBudgetStageResult::cumulative_iip3_dBm},
        {"Level (dBm)", &RfBudgetStageResult::level_dBm},
        {"NF share (%)", &RfBudgetStageResult::nf_share_percent},
        {"P1dB headroom (dB)", &RfBudgetStageResult::p1db_headroom_dB},
        {"MDS (dBm)", &RfBudgetStageResult::mds_dBm},
        {"SFDR (dB)", &RfBudgetStageResult::sfdr_dB},
        {"DR2 (dB)", &RfBudgetStageResult::dr2_dB},
        {"DR3 (dB)", &RfBudgetStageResult::dr3_dB},
        {"OIP3 out (dBm)", &RfBudgetStageResult::oip3_out_dBm},
        {"P1dB out (dBm)", &RfBudgetStageResult::p1db_out_dBm},
        {"ADC Nyquist zone", &RfBudgetStageResult::nyquist_zone},
        {"ADC output (Hz)", &RfBudgetStageResult::adc_output_frequency_Hz},
        {"Spectral inversion", &RfBudgetStageResult::spectral_inversion},
        {"Alias collision", &RfBudgetStageResult::alias_collision},
        {"Fold noise (dB)", &RfBudgetStageResult::fold_noise_dB},
        {"Phase-noise-limited SNR (dB)", &RfBudgetStageResult::phase_noise_snr_dB},
        {"Reciprocal mixing floor (dBm)", &RfBudgetStageResult::reciprocal_mixing_floor_dBm},
    };
    out << "<div class=\"stage\">\n";
    std::map<std::string, int> note_index;
    std::vector<std::string> note_order;
    for (const RfBudgetStageResult &stage : cascade.stages) {
        out << "<h4 class=\"stage-title\">" << htmlEscape(stage.stage) << " (Port "
            << stage.input_port << " out to Port " << stage.output_port << " in)</h4>\n";
        if (!stage.spur_summary.empty())
            out << "<p class=\"note\">Mixer spurs: " << htmlEscape(stage.spur_summary) << "</p>\n";
        out << "<table class=\"stage-metrics\">\n";
        appendTableHead(out, {"Metric", "In-band range"});
        out << "<tbody>\n";
        for (const auto &column : metric_columns) {
            const std::string value =
                seriesRangeText(stage.*(column.member), reasons, cascade.frequencies_Hz,
                                config.band_start_Hz, config.band_stop_Hz);
            out << "<tr><td>" << htmlEscape(column.label) << "</td>";
            if (value.rfind("unavailable", 0) == 0) {
                const std::string reason =
                    value.size() > 14 ? value.substr(13, value.size() - 14) : std::string();
                if (!reason.empty() && note_index.find(reason) == note_index.end()) {
                    const int number = static_cast<int>(note_index.size()) + 1;
                    note_index.emplace(reason, number);
                    note_order.push_back(reason);
                }
                const int number = reason.empty() ? 0 : note_index[reason];
                out << "<td class=\"dash\"";
                if (number != 0)
                    out << " title=\"" << htmlEscape(reason) << "\"";
                out << ">&#8212;";
                if (number != 0)
                    out << "<sup>" << number << "</sup>";
                out << "</td>";
            } else {
                out << "<td>" << htmlEscape(value) << "</td>";
            }
            out << "</tr>\n";
        }
        out << "</tbody>\n</table>\n";
    }
    if (!note_order.empty()) {
        out << "<ol class=\"notes\">\n";
        for (const std::string &reason : note_order)
            out << "<li><sup>" << note_index[reason] << "</sup> " << htmlEscape(reason)
                << ".</li>\n";
        out << "</ol>\n";
    }
    out << "</div>\n";
}

struct PlotSeries {
    std::string label;
    const RfBudgetSeries *series;
    // A CSS variable name, e.g. "var(--plot-series-1)": the token colour rides
    // the variable so the same document prints light.
    const char *color;
    // SVG stroke-dasharray for the series, or "" for a solid line.
    const char *dash;
};

// A horizontal requirement-limit reference line drawn behind the series.
struct PlotRefLine {
    std::string label; // e.g. "Gain min"; the value and unit are appended.
    double value;
};

// The 1/2/5-times-a-power-of-ten step nearest to span/desired, so axes read
// in round numbers with roughly the requested tick density.
double niceStep(double span, int desired) {
    const double rough = span / static_cast<double>(std::max(desired, 1));
    if (!(rough > 0.0) || !std::isfinite(rough))
        return 0.0;
    const double power = std::pow(10.0, std::floor(std::log10(rough)));
    double best = 10.0 * power;
    double best_error = std::numeric_limits<double>::infinity();
    for (const double multiple : {1.0, 2.0, 5.0, 10.0}) {
        const double candidate = multiple * power;
        const double error = std::abs(candidate - rough);
        if (error < best_error) {
            best = candidate;
            best_error = error;
        }
    }
    return best;
}

// Decimals that print a step without losing resolution: the smallest count
// that makes the step integral (0.5 -> 1, 0.05 -> 2, 5 -> 0).
int tickDecimals(double step) {
    if (!(step > 0.0) || !std::isfinite(step))
        return 1;
    for (int decimals = 0; decimals <= 6; ++decimals) {
        const double scaled = step * std::pow(10.0, decimals);
        if (std::abs(scaled - std::round(scaled)) < 1e-6)
            return decimals;
    }
    return 6;
}

// The smallest decimal count that prints `value` without rounding it away
// (the smallest d making value·10^d near-integral), so an off-grid limit
// label never rounds to the tick step (`5.5` at a 0-decimal step still
// reads `5.5`).
int valueLabelDecimals(double value) {
    if (!std::isfinite(value))
        return 1;
    for (int decimals = 0; decimals <= 6; ++decimals) {
        const double scaled = value * std::pow(10.0, decimals);
        if (std::abs(scaled - std::round(scaled)) < 1e-6)
            return decimals;
    }
    return 6;
}

// Round tick values across [low, high] at `step` spacing. Ticks land on
// multiples of the step, so consecutive plots with the same span share ticks.
std::vector<double> ticksInRange(double low, double high, double step) {
    std::vector<double> ticks;
    if (!(step > 0.0) || !(high > low))
        return ticks;
    const double first = std::ceil(low / step) * step;
    for (double tick = first; tick <= high + step * 1e-6; tick += step) {
        // Clamp float drift back onto the step grid.
        const double snapped = std::round(tick / step) * step;
        if (snapped >= low - step * 1e-6 && snapped <= high + step * 1e-6)
            ticks.push_back(snapped);
        if (ticks.size() > 64)
            break; // defensive: never flood the SVG with ticks
    }
    return ticks;
}

// The minor ticks inside [low, high] at step/5 spacing, with every major
// position (an element of `majors`) removed.
std::vector<double> minorTicksInRange(double low, double high, double step,
                                      const std::vector<double> &majors) {
    std::vector<double> minors;
    for (const double tick : ticksInRange(low, high, step / 5.0)) {
        bool major = false;
        for (const double value : majors) {
            if (std::abs(tick - value) <= step * 1e-6) {
                major = true;
                break;
            }
        }
        if (!major)
            minors.push_back(tick);
    }
    return minors;
}

// A compact inline SVG line plot. Non-finite points break the line; a series
// with no finite point is omitted from the drawing and the legend. Reference
// lines widen the y range so a limit is always visible. The legend renders
// below the SVG as HTML, outside the plot. Labels are escaped by the caller's
// values.
std::string svgPlot(const std::string &title, const std::vector<double> &frequencies,
                    std::vector<PlotSeries> series, const char *y_unit, double low_Hz,
                    double high_Hz, std::vector<PlotRefLine> refs = {}) {
    constexpr double kWidth = 760.0;
    constexpr double kHeight = 260.0;
    constexpr double kLeft = 60.0;
    constexpr double kRight = 16.0;
    constexpr double kTop = 12.0;
    constexpr double kBottom = 36.0;
    constexpr double kPlotWidth = kWidth - kLeft - kRight;
    constexpr double kPlotHeight = kHeight - kTop - kBottom;

    bool any_finite = false;
    double x_min = 0.0;
    double x_max = 0.0;
    double y_min = 0.0;
    double y_max = 0.0;
    for (const PlotSeries &entry : series) {
        const std::size_t count = std::min(entry.series->values.size(), frequencies.size());
        for (std::size_t index = 0; index < count; ++index) {
            const double x = frequencies[index];
            const double y = entry.series->values[index];
            if (!std::isfinite(x) || x < low_Hz || x > high_Hz || !std::isfinite(y))
                continue;
            if (!any_finite) {
                x_min = x_max = x;
                y_min = y_max = y;
                any_finite = true;
            } else {
                x_min = std::min(x_min, x);
                x_max = std::max(x_max, x);
                y_min = std::min(y_min, y);
                y_max = std::max(y_max, y);
            }
        }
    }
    std::ostringstream out;
    out << "<figure class=\"plot\"><figcaption>" << htmlEscape(title) << "</figcaption>\n";
    if (!any_finite) {
        out << "<p class=\"empty\">No finite values to plot.</p></figure>\n";
        return out.str();
    }
    for (const PlotRefLine &ref : refs) {
        if (!std::isfinite(ref.value))
            continue;
        y_min = std::min(y_min, ref.value);
        y_max = std::max(y_max, ref.value);
    }
    if (x_max == x_min)
        x_max = x_min + 1.0;
    if (y_max == y_min) {
        const double pad = std::max(std::abs(y_min) * 0.1, 1.0);
        y_min -= pad;
        y_max += pad;
    } else {
        const double pad = (y_max - y_min) * 0.05;
        y_min -= pad;
        y_max += pad;
    }
    const auto x_at = [&](double x) { return kLeft + (x - x_min) / (x_max - x_min) * kPlotWidth; };
    const auto y_at = [&](double y) { return kTop + (y_max - y) / (y_max - y_min) * kPlotHeight; };

    out << "<svg viewBox=\"0 0 " << kWidth << " " << kHeight << "\" role=\"img\" aria-label=\""
        << htmlEscape(title) << "\">\n";
    // SVG presentation attributes do not resolve var(); the token colours go through
    // style="..." so the same document prints light via the CSS variable swap.
    out << "<rect x=\"" << kLeft << "\" y=\"" << kTop << "\" width=\"" << kPlotWidth
        << "\" height=\"" << kPlotHeight
        << "\" style=\"fill:var(--plot-bg);stroke:var(--plot-axis);stroke-width:1\"/>\n";

    // Minor grid first, so the major lines draw over them. Five minor
    // subdivisions per major step, majors excluded.
    const double y_step = niceStep(y_max - y_min, 8);
    const double x_step = niceStep(x_max - x_min, 6);
    const int y_decimals = tickDecimals(y_step);
    const std::vector<double> y_majors = ticksInRange(y_min, y_max, y_step);
    const std::vector<double> x_majors = ticksInRange(x_min, x_max, x_step);
    const auto draw_minor_grid = [&](const std::vector<double> &minor_ticks, bool vertical) {
        for (const double value : minor_ticks) {
            if (vertical) {
                const double x = x_at(value);
                out << "<line x1=\"" << x << "\" y1=\"" << kTop << "\" x2=\"" << x << "\" y2=\""
                    << (kTop + kPlotHeight)
                    << "\" style=\"stroke:var(--plot-grid);stroke-width:1;"
                       "stroke-dasharray:2 3;opacity:0.6\"/>\n";
            } else {
                const double y = y_at(value);
                out << "<line x1=\"" << kLeft << "\" y1=\"" << y << "\" x2=\""
                    << (kLeft + kPlotWidth) << "\" y2=\"" << y
                    << "\" style=\"stroke:var(--plot-grid);stroke-width:1;"
                       "stroke-dasharray:2 3;opacity:0.6\"/>\n";
            }
        }
    };
    draw_minor_grid(minorTicksInRange(x_min, x_max, x_step, x_majors), true);
    draw_minor_grid(minorTicksInRange(y_min, y_max, y_step, y_majors), false);

    const auto draw_x_grid = [&](const std::vector<double> &ticks) {
        for (const double value : ticks) {
            const double x = x_at(value);
            out << "<line x1=\"" << x << "\" y1=\"" << kTop << "\" x2=\"" << x << "\" y2=\""
                << (kTop + kPlotHeight)
                << "\" style=\"stroke:var(--plot-grid);stroke-width:1\"/>\n";
            out << "<text x=\"" << x << "\" y=\"" << (kTop + kPlotHeight + 16.0)
                << "\" text-anchor=\"middle\" font-size=\"10\" style=\"fill:var(--plot-label)\">"
                << htmlEscape(formatFrequency(value)) << "</text>\n";
        }
    };
    const auto draw_y_grid = [&](const std::vector<double> &ticks) {
        for (const double value : ticks) {
            const double y = y_at(value);
            out << "<line x1=\"" << kLeft << "\" y1=\"" << y << "\" x2=\"" << (kLeft + kPlotWidth)
                << "\" y2=\"" << y << "\" style=\"stroke:var(--plot-grid);stroke-width:1\"/>\n";
            out << "<text x=\"" << (kLeft - 6.0) << "\" y=\"" << (y + 4.0)
                << "\" text-anchor=\"end\" font-size=\"10\" style=\"fill:var(--plot-label)\">"
                << htmlEscape(formatValue(value, y_decimals)) << "</text>\n";
        }
    };
    draw_y_grid(y_majors);
    draw_x_grid(x_majors);

    out << "<text x=\"" << (kLeft + kPlotWidth / 2.0) << "\" y=\"" << (kHeight - 4.0)
        << "\" text-anchor=\"middle\" font-size=\"11\" "
           "style=\"fill:var(--plot-title)\">Frequency</text>\n";
    out << "<text transform=\"translate(10 " << (kTop + kPlotHeight / 2.0)
        << ") rotate(-90)\" text-anchor=\"middle\" font-size=\"11\" "
           "style=\"fill:var(--plot-title)\">"
        << htmlEscape(y_unit) << "</text>\n";

    // Requirement-limit reference lines: dashed, behind the series, labelled
    // at their right end inside the plot.
    for (const PlotRefLine &ref : refs) {
        if (!std::isfinite(ref.value))
            continue;
        const double y = y_at(ref.value);
        const int decimals = valueLabelDecimals(ref.value);
        out << "<line x1=\"" << kLeft << "\" y1=\"" << y << "\" x2=\"" << (kLeft + kPlotWidth)
            << "\" y2=\"" << y
            << "\" style=\"stroke:var(--plot-ref);stroke-width:1.5;stroke-dasharray:6 4\"/>\n";
        const std::string value_text = formatValue(ref.value, std::max(y_decimals, decimals));
        out << "<text x=\"" << (kLeft + kPlotWidth - 4.0) << "\" y=\"" << (y - 4.0)
            << "\" text-anchor=\"end\" font-size=\"9\" style=\"fill:var(--plot-ref)\">"
            << htmlEscape(ref.label + " " + value_text + " " + y_unit) << "</text>\n";
    }

    std::ostringstream legend;
    for (const PlotSeries &entry : series) {
        std::vector<std::string> segments;
        std::string current;
        const std::size_t count = std::min(entry.series->values.size(), frequencies.size());
        for (std::size_t index = 0; index < count; ++index) {
            const double x = frequencies[index];
            const double y = entry.series->values[index];
            if (!std::isfinite(x) || x < low_Hz || x > high_Hz || !std::isfinite(y)) {
                if (!current.empty()) {
                    segments.push_back(current);
                    current.clear();
                }
                continue;
            }
            if (!current.empty())
                current += " ";
            current += formatValue(x_at(x), 2) + "," + formatValue(y_at(y), 2);
        }
        if (!current.empty())
            segments.push_back(current);
        if (segments.empty())
            continue;
        for (const std::string &points : segments) {
            out << "<polyline points=\"" << points
                << "\" fill=\"none\" style=\"stroke:" << entry.color
                << ";stroke-width:2;stroke-linejoin:round\"";
            if (entry.dash && entry.dash[0] != '\0')
                out << " stroke-dasharray=\"" << entry.dash << "\"";
            out << "/>\n";
        }
        // The legend lives outside the plot, one HTML row per series.
        legend << "<span class=\"legend-item\"><svg class=\"legend-swatch\" width=\"28\" "
                  "height=\"10\" aria-hidden=\"true\"><line x1=\"0\" y1=\"5\" x2=\"28\" y2=\"5\" "
                  "style=\"stroke:"
               << entry.color << ";stroke-width:2\"";
        if (entry.dash && entry.dash[0] != '\0')
            legend << " stroke-dasharray=\"" << entry.dash << "\"";
        legend << "/></svg><span>" << htmlEscape(entry.label) << "</span></span>\n";
    }

    out << "</svg>\n";
    if (legend.tellp() > 0)
        out << "<div class=\"plot-legend\">" << legend.str() << "</div>\n";
    out << "</figure>\n";
    return out.str();
}

std::string conversionSideText(frequency_plan::ConversionSide side) {
    return side == frequency_plan::ConversionSide::HighSide ? "High-side" : "Low-side";
}

void formatJitter(double seconds, double &value, std::string &unit) {
    const double magnitude = std::abs(seconds);
    if (magnitude < 1e-12) {
        value = seconds * 1e15;
        unit = "fs RMS";
    } else if (magnitude < 1e-9) {
        value = seconds * 1e12;
        unit = "ps RMS";
    } else {
        value = seconds * 1e9;
        unit = "ns RMS";
    }
}

const char *spurKindColor(frequency_plan::ResponseKind kind) {
    switch (kind) {
    case frequency_plan::ResponseKind::Wanted:
        return "var(--plot-series-1)";
    case frequency_plan::ResponseKind::Image:
        return "var(--plot-series-2)";
    case frequency_plan::ResponseKind::HalfIf:
        return "var(--plot-series-3)";
    case frequency_plan::ResponseKind::Spur:
        break;
    }
    return "var(--plot-ref)";
}

// Scatter chart of each response's order against its RF frequency, one colour
// per response kind. The legend renders below the SVG as HTML.
std::string svgResponsePlot(const std::string &title,
                            const std::vector<frequency_plan::SpurResponse> &responses,
                            const frequency_plan::ConversionPlan &plan, int max_order) {
    constexpr double kWidth = 760.0;
    constexpr double kHeight = 260.0;
    constexpr double kLeft = 60.0;
    constexpr double kRight = 16.0;
    constexpr double kTop = 12.0;
    constexpr double kBottom = 36.0;
    constexpr double kPlotWidth = kWidth - kLeft - kRight;
    constexpr double kPlotHeight = kHeight - kTop - kBottom;

    std::ostringstream out;
    out << "<figure class=\"plot\"><figcaption>" << htmlEscape(title) << "</figcaption>\n";
    std::vector<const frequency_plan::SpurResponse *> points;
    double x_min = plan.rf_band.start_Hz;
    double x_max = plan.rf_band.stop_Hz;
    for (const auto &response : responses) {
        if (!std::isfinite(response.rf_Hz) || response.rf_Hz <= 0.0)
            continue;
        points.push_back(&response);
        x_min = std::min(x_min, response.rf_Hz);
        x_max = std::max(x_max, response.rf_Hz);
    }
    if (points.empty()) {
        out << "<p class=\"empty\">No responses to plot.</p></figure>\n";
        return out.str();
    }
    if (!std::isfinite(x_min) || !std::isfinite(x_max) || !(x_max > x_min))
        x_max = x_min + 1.0;
    const double y_min = 0.5;
    const double y_max = static_cast<double>(std::max(2, max_order)) + 0.5;
    const auto x_at = [&](double x) { return kLeft + (x - x_min) / (x_max - x_min) * kPlotWidth; };
    const auto y_at = [&](double y) { return kTop + (y_max - y) / (y_max - y_min) * kPlotHeight; };

    out << "<svg viewBox=\"0 0 " << kWidth << " " << kHeight << "\" role=\"img\" aria-label=\""
        << htmlEscape(title) << "\">\n";
    out << "<rect x=\"" << kLeft << "\" y=\"" << kTop << "\" width=\"" << kPlotWidth
        << "\" height=\"" << kPlotHeight
        << "\" style=\"fill:var(--plot-bg);stroke:var(--plot-axis);stroke-width:1\"/>\n";
    const double x_step = niceStep(x_max - x_min, 6);
    const std::vector<double> x_ticks = ticksInRange(x_min, x_max, x_step);
    const auto minor_x = minorTicksInRange(x_min, x_max, x_step, x_ticks);
    for (const double tick : minor_x) {
        const double x = x_at(tick);
        out << "<line x1=\"" << x << "\" y1=\"" << kTop << "\" x2=\"" << x << "\" y2=\""
            << (kTop + kPlotHeight)
            << "\" style=\"stroke:var(--plot-grid);stroke-width:1;stroke-dasharray:2 3;"
               "opacity:0.6\"/>\n";
    }
    for (const double tick : x_ticks) {
        const double x = x_at(tick);
        out << "<line x1=\"" << x << "\" y1=\"" << kTop << "\" x2=\"" << x << "\" y2=\""
            << (kTop + kPlotHeight) << "\" style=\"stroke:var(--plot-grid);stroke-width:1\"/>\n";
        out << "<text x=\"" << x << "\" y=\"" << (kTop + kPlotHeight + 16.0)
            << "\" text-anchor=\"middle\" font-size=\"10\" style=\"fill:var(--plot-label)\">"
            << htmlEscape(formatFrequency(tick)) << "</text>\n";
    }
    const int order_step = max_order <= 5 ? 1 : (max_order <= 10 ? 2 : 5);
    for (int order = 1; order <= max_order; order += order_step) {
        const double y = y_at(static_cast<double>(order));
        out << "<line x1=\"" << kLeft << "\" y1=\"" << y << "\" x2=\"" << (kLeft + kPlotWidth)
            << "\" y2=\"" << y << "\" style=\"stroke:var(--plot-grid);stroke-width:1\"/>\n";
        out << "<text x=\"" << (kLeft - 6.0) << "\" y=\"" << (y + 4.0)
            << "\" text-anchor=\"end\" font-size=\"10\" style=\"fill:var(--plot-label)\">" << order
            << "</text>\n";
    }
    out << "<text x=\"" << (kLeft + kPlotWidth / 2.0) << "\" y=\"" << (kHeight - 4.0)
        << "\" text-anchor=\"middle\" font-size=\"11\" "
           "style=\"fill:var(--plot-title)\">RF frequency</text>\n";
    out << "<text transform=\"translate(10 " << (kTop + kPlotHeight / 2.0)
        << ") rotate(-90)\" text-anchor=\"middle\" font-size=\"11\" "
           "style=\"fill:var(--plot-title)\">Order</text>\n";
    for (const auto *response : points) {
        out << "<circle cx=\"" << formatValue(x_at(response->rf_Hz), 2) << "\" cy=\""
            << formatValue(y_at(static_cast<double>(response->order())), 2)
            << "\" r=\"4\" style=\"fill:" << spurKindColor(response->kind)
            << ";stroke:var(--plot-bg);stroke-width:1\"/>\n";
    }
    out << "</svg>\n";

    std::ostringstream legend;
    const frequency_plan::ResponseKind kinds[] = {
        frequency_plan::ResponseKind::Wanted, frequency_plan::ResponseKind::Image,
        frequency_plan::ResponseKind::HalfIf, frequency_plan::ResponseKind::Spur};
    for (const auto kind : kinds) {
        const bool present = std::any_of(
            points.begin(), points.end(),
            [&](const frequency_plan::SpurResponse *response) { return response->kind == kind; });
        if (!present)
            continue;
        legend << "<span class=\"legend-item\"><svg class=\"legend-swatch\" width=\"28\" "
                  "height=\"10\" aria-hidden=\"true\"><circle cx=\"14\" cy=\"5\" r=\"4\" "
                  "style=\"fill:"
               << spurKindColor(kind) << "\"/></svg><span>"
               << htmlEscape(frequency_plan::responseKindName(kind)) << "</span></span>\n";
    }
    if (legend.tellp() > 0)
        out << "<div class=\"plot-legend\">" << legend.str() << "</div>\n";
    out << "</figure>\n";
    return out.str();
}

// Phase-noise L(f) mask chart with a logarithmic offset axis.
std::string svgPhaseNoisePlot(const phase_noise::Mask &mask) {
    constexpr double kWidth = 760.0;
    constexpr double kHeight = 260.0;
    constexpr double kLeft = 60.0;
    constexpr double kRight = 16.0;
    constexpr double kTop = 12.0;
    constexpr double kBottom = 36.0;
    constexpr double kPlotWidth = kWidth - kLeft - kRight;
    constexpr double kPlotHeight = kHeight - kTop - kBottom;

    std::ostringstream out;
    out << "<figure class=\"plot\"><figcaption>Phase-noise mask</figcaption>\n";
    std::vector<phase_noise::MaskPoint> points;
    for (const auto &point : mask.points)
        if (std::isfinite(point.offset_Hz) && point.offset_Hz > 0.0 &&
            std::isfinite(point.level_dBcPerHz))
            points.push_back(point);
    if (points.empty()) {
        out << "<p class=\"empty\">No mask points to plot.</p></figure>\n";
        return out.str();
    }
    std::sort(points.begin(), points.end(),
              [](const phase_noise::MaskPoint &a, const phase_noise::MaskPoint &b) {
                  return a.offset_Hz < b.offset_Hz;
              });
    const double log_min = std::log10(points.front().offset_Hz);
    const double log_max = std::log10(points.back().offset_Hz);
    const double x0 = std::floor(log_min);
    const double x1 = std::ceil(log_max) > x0 ? std::ceil(log_max) : x0 + 1.0;
    const double x_span = x1 - x0;
    double y_min = points.front().level_dBcPerHz;
    double y_max = y_min;
    for (const auto &point : points) {
        y_min = std::min(y_min, point.level_dBcPerHz);
        y_max = std::max(y_max, point.level_dBcPerHz);
    }
    if (!std::isfinite(y_min) || !std::isfinite(y_max)) {
        out << "<p class=\"empty\">No mask points to plot.</p></figure>\n";
        return out.str();
    }
    if (y_max == y_min) {
        const double pad = std::max(std::abs(y_min) * 0.1, 10.0);
        y_min -= pad;
        y_max += pad;
    } else {
        const double pad = (y_max - y_min) * 0.1;
        y_min -= pad;
        y_max += pad;
    }
    const auto x_at = [&](double offset_Hz) {
        return kLeft + (std::log10(offset_Hz) - x0) / x_span * kPlotWidth;
    };
    const auto y_at = [&](double level) {
        return kTop + (y_max - level) / (y_max - y_min) * kPlotHeight;
    };
    out << "<svg viewBox=\"0 0 " << kWidth << " " << kHeight << "\" role=\"img\" aria-label=\""
        << "Phase-noise mask\">\n";
    out << "<rect x=\"" << kLeft << "\" y=\"" << kTop << "\" width=\"" << kPlotWidth
        << "\" height=\"" << kPlotHeight
        << "\" style=\"fill:var(--plot-bg);stroke:var(--plot-axis);stroke-width:1\"/>\n";
    const double y_step = niceStep(y_max - y_min, 8);
    const int y_decimals = tickDecimals(y_step);
    const std::vector<double> y_ticks = ticksInRange(y_min, y_max, y_step);
    const auto y_minor = minorTicksInRange(y_min, y_max, y_step, y_ticks);
    for (const double tick : y_minor) {
        const double y = y_at(tick);
        out << "<line x1=\"" << kLeft << "\" y1=\"" << y << "\" x2=\"" << (kLeft + kPlotWidth)
            << "\" y2=\"" << y
            << "\" style=\"stroke:var(--plot-grid);stroke-width:1;stroke-dasharray:2 3;"
               "opacity:0.6\"/>\n";
    }
    for (const double tick : y_ticks) {
        const double y = y_at(tick);
        out << "<line x1=\"" << kLeft << "\" y1=\"" << y << "\" x2=\"" << (kLeft + kPlotWidth)
            << "\" y2=\"" << y << "\" style=\"stroke:var(--plot-grid);stroke-width:1\"/>\n";
        out << "<text x=\"" << (kLeft - 6.0) << "\" y=\"" << (y + 4.0)
            << "\" text-anchor=\"end\" font-size=\"10\" style=\"fill:var(--plot-label)\">"
            << htmlEscape(formatValue(tick, y_decimals)) << "</text>\n";
    }
    const int first_decade = static_cast<int>(std::ceil(x0 - 1e-9));
    const int last_decade = static_cast<int>(std::floor(x1 + 1e-9));
    const int decade_step = x_span <= 8.0 ? 1 : static_cast<int>(std::ceil(x_span / 8.0));
    for (int exponent = first_decade; exponent <= last_decade; exponent += decade_step) {
        const double offset = std::pow(10.0, static_cast<double>(exponent));
        const double x = x_at(offset);
        out << "<line x1=\"" << x << "\" y1=\"" << kTop << "\" x2=\"" << x << "\" y2=\""
            << (kTop + kPlotHeight) << "\" style=\"stroke:var(--plot-grid);stroke-width:1\"/>\n";
        out << "<text x=\"" << x << "\" y=\"" << (kTop + kPlotHeight + 16.0)
            << "\" text-anchor=\"middle\" font-size=\"10\" style=\"fill:var(--plot-label)\">"
            << htmlEscape(formatFrequency(offset)) << "</text>\n";
    }
    out << "<text x=\"" << (kLeft + kPlotWidth / 2.0) << "\" y=\"" << (kHeight - 4.0)
        << "\" text-anchor=\"middle\" font-size=\"11\" "
           "style=\"fill:var(--plot-title)\">Offset</text>\n";
    out << "<text transform=\"translate(10 " << (kTop + kPlotHeight / 2.0)
        << ") rotate(-90)\" text-anchor=\"middle\" font-size=\"11\" "
           "style=\"fill:var(--plot-title)\">L(f) (dBc/Hz)</text>\n";
    std::string polyline;
    for (const auto &point : points) {
        if (!polyline.empty())
            polyline += " ";
        polyline += formatValue(x_at(point.offset_Hz), 2) + "," +
                    formatValue(y_at(point.level_dBcPerHz), 2);
    }
    if (points.size() >= 2)
        out << "<polyline points=\"" << polyline
            << "\" fill=\"none\" style=\"stroke:var(--plot-series-1);stroke-width:2;"
               "stroke-linejoin:round\"/>\n";
    for (const auto &point : points) {
        out << "<circle cx=\"" << formatValue(x_at(point.offset_Hz), 2) << "\" cy=\""
            << formatValue(y_at(point.level_dBcPerHz), 2)
            << "\" r=\"2.5\" style=\"fill:var(--plot-series-1)\"/>\n";
    }
    out << "</svg>\n";
    out << "<div class=\"plot-legend\"><span class=\"legend-item\"><svg class=\"legend-swatch\" "
           "width=\"28\" height=\"10\" aria-hidden=\"true\"><line x1=\"0\" y1=\"5\" x2=\"28\" "
           "y2=\"5\" style=\"stroke:var(--plot-series-1);stroke-width:2\"/></svg>"
           "<span>L(f) (dBc/Hz)</span></span></div>\n";
    out << "</figure>\n";
    return out.str();
}

void appendPlots(std::ostringstream &out, const RfBudgetCascade &cascade,
                 const ReceiverRequirementsConfig &config) {
    if (cascade.stages.empty() || cascade.frequencies_Hz.empty())
        return;
    const RfBudgetStageResult &last = cascade.stages.back();
    std::vector<PlotRefLine> gain_refs;
    if (config.gain) {
        gain_refs.push_back({"Gain min", config.gain->minimum_dB});
        gain_refs.push_back({"Gain max", config.gain->maximum_dB});
    }
    std::vector<PlotRefLine> nf_refs;
    if (config.nf_max_dB)
        nf_refs.push_back({"NF max", *config.nf_max_dB});
    std::vector<PlotRefLine> level_refs;
    if (config.output_power) {
        level_refs.push_back({"Power min", config.output_power->minimum_dBm});
        level_refs.push_back({"Power max", config.output_power->maximum_dBm});
    }
    out << "<div class=\"plots\">\n";
    out << svgPlot(
        "Output gain and noise figure", cascade.frequencies_Hz,
        {{"Cumulative gain (dB)", &last.cumulative_gain_dB, "var(--plot-series-1)", ""},
         {"Cumulative noise figure (dB)", &last.cumulative_nf_dB, "var(--plot-series-2)", "7 4"}},
        "dB", config.band_start_Hz, config.band_stop_Hz, {gain_refs.begin(), gain_refs.end()});
    out << svgPlot(
        "Output noise figure", cascade.frequencies_Hz,
        {{"Cumulative noise figure (dB)", &last.cumulative_nf_dB, "var(--plot-series-2)", "7 4"}},
        "dB", config.band_start_Hz, config.band_stop_Hz, {nf_refs.begin(), nf_refs.end()});
    out << svgPlot("Output level", cascade.frequencies_Hz,
                   {{"Level (dBm)", &last.level_dBm, "var(--plot-series-3)", ""}}, "dBm",
                   config.band_start_Hz, config.band_stop_Hz,
                   {level_refs.begin(), level_refs.end()});
    const auto has_in_band_value = [&](const RfBudgetSeries &series) {
        const std::size_t count = std::min(series.values.size(), cascade.frequencies_Hz.size());
        for (std::size_t i = 0; i < count; ++i) {
            const double frequency = cascade.frequencies_Hz[i];
            if (frequency >= config.band_start_Hz && frequency <= config.band_stop_Hz &&
                std::isfinite(series.values[i]))
                return true;
        }
        return false;
    };
    if (has_in_band_value(last.phase_noise_snr_dB))
        out << svgPlot("Phase-noise-limited SNR", cascade.frequencies_Hz,
                       {{"Phase-noise-limited SNR (dB)", &last.phase_noise_snr_dB,
                         "var(--plot-series-1)", ""}},
                       "dB", config.band_start_Hz, config.band_stop_Hz);
    if (has_in_band_value(last.reciprocal_mixing_floor_dBm))
        out << svgPlot("Reciprocal mixing floor", cascade.frequencies_Hz,
                       {{"Reciprocal mixing floor (dBm)", &last.reciprocal_mixing_floor_dBm,
                         "var(--plot-series-2)", "7 4"}},
                       "dBm", config.band_start_Hz, config.band_stop_Hz);
    out << "</div>\n";
}

void appendBudgetSection(std::ostringstream &out, const Inputs &inputs) {
    out << "<section id=\"budget\">\n<h2>RF budget</h2>\n";
    if (!inputs.evaluation) {
        out << "<p class=\"empty\">No RF budget evaluation is available.</p>\n</section>\n";
        return;
    }
    if (!inputs.evaluation->not_evaluated_reason.empty()) {
        out << "<p class=\"failure\">" << htmlEscape(inputs.evaluation->not_evaluated_reason)
            << "</p>\n</section>\n";
        return;
    }
    if (inputs.evaluation->modes.empty()) {
        out << "<p class=\"empty\">The evaluation produced no mode results.</p>\n";
    }
    for (const RfBudgetModeResult &mode : inputs.evaluation->modes) {
        out << "<h3>" << htmlEscape(mode.mode_name) << " <span class=\"pill\">"
            << htmlEscape(budgetStatusText(mode.status)) << "</span></h3>\n";
        const ReceiverRequirementsConfig *config = configForMode(inputs, mode.mode_id);
        if (mode.status != RfBudgetModeStatus::Budgeted) {
            out << "<p class=\"empty\">";
            if (mode.status == RfBudgetModeStatus::NotConfigured)
                out << "This mode has no receiver requirements config.";
            else
                out << "This mode has no RF budget record.";
            out << "</p>\n";
            continue;
        }
        if (mode.cascades.empty())
            out << "<p class=\"empty\">No output is reached by this mode's budget.</p>\n";
        for (const RfBudgetCascade &cascade : mode.cascades) {
            out << "<h4>Output: " << htmlEscape(cascade.output) << "</h4>\n";
            for (const auto &warning : cascade.warnings)
                out << "<p class=\"note\">" << htmlEscape(warning) << "</p>\n";
            if (config) {
                appendVerdictTable(out, *config, cascade.verdict);
                appendFiguresTable(out, cascade, *config);
            }
            if (!cascade.failures.empty()) {
                out << "<h5>Failures</h5>\n<ul class=\"failures\">\n";
                for (const RfBudgetFailure &failure : cascade.failures)
                    out << "<li>" << htmlEscape(rfBudgetFailureText(failure)) << "</li>\n";
                out << "</ul>\n";
            }
            if (!cascade.stages.empty()) {
                const ReceiverRequirementsConfig fallback;
                const ReceiverRequirementsConfig &plot_config = config ? *config : fallback;
                appendStageTable(out, cascade, plot_config, inputs.evaluation->reasons);
                appendPlots(out, cascade, plot_config);
            }
        }
        if (!mode.unreached.empty()) {
            out << "<h5>Unreached outputs</h5>\n<ul class=\"points\">\n";
            for (const RfBudgetUnreachedOutput &output : mode.unreached)
                out << "<li>" << htmlEscape(output.output) << ": " << htmlEscape(output.reason)
                    << "</li>\n";
            out << "</ul>\n";
        }
    }
    if (!inputs.evaluation->orphaned_mode_ids.empty()) {
        out << "<p class=\"note\">Orphaned budget records (no matching requirements mode): ";
        for (std::size_t index = 0; index < inputs.evaluation->orphaned_mode_ids.size(); ++index) {
            if (index != 0)
                out << ", ";
            out << inputs.evaluation->orphaned_mode_ids[index];
        }
        out << ".</p>\n";
    }
    out << "</section>\n";
}

void appendFrequencyPlanSection(std::ostringstream &out, const Inputs &inputs) {
    out << "<section id=\"frequency-plan\">\n<h2>Frequency plan</h2>\n";
    if (!inputs.frequency_plan) {
        out << "<p class=\"empty\">No frequency plan inputs are available.</p>\n</section>\n";
        return;
    }
    const auto &plan_inputs = *inputs.frequency_plan;
    auto plan = frequency_plan::makeConversionPlan(
        {plan_inputs.rf_start_Hz, plan_inputs.rf_stop_Hz}, plan_inputs.lo_Hz, plan_inputs.side,
        plan_inputs.if_center_Hz, plan_inputs.if_bandwidth_Hz);
    plan.name = "Conversion 1";
    const auto analysis = frequency_plan::analyzeConversion(plan, plan_inputs.max_order);

    out << "<table>\n";
    appendTableHead(out, {"Input", "Value"});
    out << "<tbody>\n";
    const auto row = [&](const char *label, const std::string &value) {
        out << "<tr><td>" << htmlEscape(label) << "</td><td>" << htmlEscape(value)
            << "</td></tr>\n";
    };
    row("RF band", formatFrequency(plan_inputs.rf_start_Hz) + " to " +
                       formatFrequency(plan_inputs.rf_stop_Hz));
    row("LO", formatFrequency(plan_inputs.lo_Hz));
    row("Side", conversionSideText(plan_inputs.side));
    row("IF centre", formatFrequency(plan_inputs.if_center_Hz));
    row("IF bandwidth", formatFrequency(plan_inputs.if_bandwidth_Hz));
    row("Order limit", std::to_string(plan_inputs.max_order));
    if (plan_inputs.two_conversions) {
        row("Second LO", formatFrequency(plan_inputs.lo2_Hz));
        row("Second side", conversionSideText(plan_inputs.side2));
        row("Second IF centre", formatFrequency(plan_inputs.if2_center_Hz));
        row("Second IF bandwidth", formatFrequency(plan_inputs.if2_bandwidth_Hz));
    }
    out << "</tbody>\n</table>\n";
    if (!analysis.valid) {
        out << "<p class=\"failure\">" << htmlEscape(analysis.error) << "</p>\n</section>\n";
        return;
    }
    out << "<p>Wanted RF " << htmlEscape(formatFrequency(analysis.wanted_rf_Hz)) << ", image "
        << htmlEscape(formatFrequency(analysis.image_rf_Hz)) << ", IF "
        << htmlEscape(formatFrequency(analysis.if_center_Hz)) << ".</p>\n";
    out << "<p" << (analysis.has_spurious ? " class=\"failure\"" : " class=\"note\"") << ">"
        << htmlEscape(analysis.summary) << "</p>\n";

    out << "<h3>Responses</h3>\n<table>\n";
    appendTableHead(out, {"Kind", "Order", "LO x", "RF x", "RF frequency", "IF frequency",
                          "IF offset", "RF in band"});
    out << "<tbody>\n";
    for (const auto &response : analysis.responses) {
        out << "<tr><td>" << htmlEscape(frequency_plan::responseKindName(response.kind))
            << "</td><td>" << response.order() << "</td><td>" << response.lo_multiple << "</td><td>"
            << response.rf_multiple << "</td><td>" << htmlEscape(formatFrequency(response.rf_Hz))
            << "</td><td>" << htmlEscape(formatFrequency(response.if_Hz)) << "</td><td>"
            << htmlEscape(formatFrequency(response.if_offset_Hz)) << "</td><td>"
            << (response.rf_in_band ? "yes" : "no") << "</td></tr>\n";
    }
    out << "</tbody>\n</table>\n";
    out << svgResponsePlot("Spurious responses", analysis.responses, plan, plan_inputs.max_order);

    if (plan_inputs.two_conversions) {
        const double half_band = 0.5 * plan_inputs.if_bandwidth_Hz;
        const frequency_plan::FrequencyBand first_if{plan_inputs.if_center_Hz - half_band,
                                                     plan_inputs.if_center_Hz + half_band};
        auto second = frequency_plan::makeConversionPlan(
            first_if, plan_inputs.lo2_Hz, plan_inputs.side2, plan_inputs.if2_center_Hz,
            plan_inputs.if2_bandwidth_Hz);
        second.name = "Conversion 2";
        const auto chain = frequency_plan::analyzeChain({plan, second}, plan_inputs.max_order);
        out << "<h3>Two-conversion chain</h3>\n";
        if (!chain.valid) {
            out << "<p class=\"failure\">" << htmlEscape(chain.error) << "</p>\n";
        } else {
            out << "<p" << (chain.has_spurious ? " class=\"failure\"" : " class=\"note\"") << ">"
                << htmlEscape(chain.summary) << "</p>\n";
            out << "<table>\n";
            appendTableHead(out, {"Kind", "Total order", "RF frequency", "Final IF", "Stages"});
            out << "<tbody>\n";
            for (const auto &response : chain.responses) {
                std::string stages;
                for (std::size_t index = 0; index < response.stages.size(); ++index) {
                    if (index != 0)
                        stages += "; ";
                    stages += std::to_string(response.stages[index].lo_multiple) + "x" +
                              std::to_string(response.stages[index].rf_multiple);
                }
                out << "<tr><td>" << htmlEscape(frequency_plan::responseKindName(response.kind))
                    << "</td><td>" << response.total_order << "</td><td>"
                    << htmlEscape(formatFrequency(response.rf_Hz)) << "</td><td>"
                    << htmlEscape(formatFrequency(response.final_if_Hz)) << "</td><td>"
                    << htmlEscape(stages) << "</td></tr>\n";
            }
            out << "</tbody>\n</table>\n";
        }
    }
    out << "</section>\n";
}

void appendPhaseNoiseSection(std::ostringstream &out, const Inputs &inputs) {
    out << "<section id=\"phase-noise\">\n<h2>Phase noise and reciprocal mixing</h2>\n";
    if (!inputs.frequency_plan) {
        out << "<p class=\"empty\">No phase-noise inputs are available.</p>\n</section>\n";
        return;
    }
    const auto &plan_inputs = *inputs.frequency_plan;
    phase_noise::PhaseNoiseInputs phase_inputs = plan_inputs.phase_noise;
    phase_inputs.carrier_Hz = plan_inputs.lo_Hz;
    phase_inputs.channel_bandwidth_Hz = plan_inputs.if_bandwidth_Hz;
    const auto result = phase_noise::evaluate(phase_inputs);
    out << "<p>Single-sideband L(f) integrated over the offset band against the LO carrier; "
           "reciprocal mixing uses the IF bandwidth as the channel bandwidth.</p>\n";
    out << "<p class=\"config\">Carrier (LO): " << htmlEscape(formatFrequency(plan_inputs.lo_Hz))
        << ". Channel bandwidth (IF): " << htmlEscape(formatFrequency(plan_inputs.if_bandwidth_Hz))
        << ".</p>\n";

    if (!result.valid) {
        out << "<p class=\"failure\">" << htmlEscape(result.error) << "</p>\n</section>\n";
        return;
    }
    std::string jitter_unit;
    double jitter_value = 0.0;
    formatJitter(result.jitter_s, jitter_value, jitter_unit);
    out << "<table>\n";
    appendTableHead(out, {"Metric", "Value", "Unit"});
    out << "<tbody>\n";
    const auto metric_row = [&](const std::string &name, const std::string &value,
                                const std::string &unit) {
        out << "<tr><td>" << htmlEscape(name) << "</td><td>" << htmlEscape(value) << "</td><td>"
            << htmlEscape(unit) << "</td></tr>\n";
    };
    metric_row("Spot L(f) at " + formatFrequency(phase_inputs.spot_offset_Hz),
               formatDb(result.spot_dBcPerHz), "dBc/Hz");
    metric_row("Integrated noise", formatDb(result.integrated_noise_dBc), "dBc");
    metric_row("Integrated phase", formatValue(result.integrated_phase_deg, 4), "deg RMS");
    metric_row("Integrated jitter", formatValue(jitter_value, 3), jitter_unit);
    metric_row("Phase-noise-limited SNR", formatDb(result.snr_dB), "dB");
    if (result.reciprocal.has_blockers)
        metric_row("Reciprocal mixing", formatDb(result.reciprocal.noise_dBm), "dBm");
    else
        metric_row("Reciprocal mixing", "no blockers", "");
    out << "</tbody>\n</table>\n";

    out << "<h3>L(f) mask</h3>\n";
    if (phase_inputs.mask.points.empty()) {
        out << "<p class=\"empty\">No L(f) mask points are configured.</p>\n";
    } else {
        out << "<table>\n";
        appendTableHead(out, {"Offset", "L(f) (dBc/Hz)"});
        out << "<tbody>\n";
        for (const auto &point : phase_inputs.mask.points)
            out << "<tr><td>" << htmlEscape(formatFrequency(point.offset_Hz)) << "</td><td>"
                << htmlEscape(formatDb(point.level_dBcPerHz)) << "</td></tr>\n";
        out << "</tbody>\n</table>\n";
    }
    out << svgPhaseNoisePlot(phase_inputs.mask);

    out << "<h3>Blockers</h3>\n";
    if (!result.reciprocal.has_blockers) {
        out << "<p class=\"empty\">No blockers are configured; reciprocal mixing is not "
               "available.</p>\n";
    } else {
        out << "<table>\n";
        appendTableHead(out, {"Offset", "Level (dBm)", "L(f) (dBc/Hz)", "Noise (dBm)"});
        out << "<tbody>\n";
        for (const auto &contribution : result.reciprocal.contributions)
            out << "<tr><td>" << htmlEscape(formatFrequency(contribution.offset_Hz)) << "</td><td>"
                << htmlEscape(formatDb(contribution.level_dBm)) << "</td><td>"
                << htmlEscape(formatDb(contribution.phase_noise_dBcPerHz)) << "</td><td>"
                << htmlEscape(formatDb(contribution.noise_dBm)) << "</td></tr>\n";
        out << "</tbody>\n</table>\n";
    }
    out << "</section>\n";
}

// One item of each flow cell in reader form; the HTML lists and the CSV
// companions both build from these, so the two cannot drift.
std::string conditionItem(const ConditionValue &condition) {
    return std::to_string(condition.component) + ":" + condition.path + " = " +
           formatDb(condition.value);
}

std::string metricItem(const MetricSample &metric) {
    return metric.name + " " + std::to_string(metric.component) + ":" +
           std::to_string(metric.port) + " = " +
           (metric.valid ? formatDb(metric.value) + " " + metric.unit : std::string("N/A"));
}

std::string checkItem(const CheckResult &check) {
    std::string text = check.metric_ref;
    if (check.has_min)
        text += " min " + formatDb(check.min);
    if (check.has_max)
        text += " max " + formatDb(check.max);
    text += check.valid ? (check.passed ? " passed" : " failed") : " unreadable";
    return text;
}

std::string conditionsText(const FlowRow &row) {
    std::string text;
    for (const ConditionValue &condition : row.conditions) {
        if (!text.empty())
            text += "; ";
        text += conditionItem(condition);
    }
    return text;
}

std::string metricsText(const FlowRow &row) {
    std::string text;
    for (const MetricSample &metric : row.metrics) {
        if (!text.empty())
            text += "; ";
        text += metricItem(metric);
    }
    return text;
}

std::string checksText(const FlowRow &row) {
    std::string text;
    for (const CheckResult &check : row.checks) {
        if (!text.empty())
            text += "; ";
        text += checkItem(check);
    }
    return text;
}

std::string rowVerdictText(const FlowRow &row) {
    if (!row.hasChecks())
        return "No checks";
    return row.passed() ? "Passed" : "Failed";
}

// One source for the flow verdict used by the summary dashboard and the flow
// section: `ok` only means the run completed, so the verdict comes from the
// checks.
struct FlowVerdict {
    bool has_checks = false;
    bool any_failed = false;
    std::size_t passed = 0;
    std::size_t failed = 0;
    // "pass" | "fail" | "neutral": the CSS status class and badge name.
    const char *badge_class = "neutral";
    const char *badge_text = "Completed";
};

FlowVerdict flowVerdict(const FlowResult &flow) {
    FlowVerdict verdict;
    for (const FlowRow &row : flow.rows) {
        if (!row.hasChecks())
            continue;
        verdict.has_checks = true;
        if (row.passed())
            ++verdict.passed;
        else {
            ++verdict.failed;
            verdict.any_failed = true;
        }
    }
    if (!flow.ok || verdict.any_failed) {
        verdict.badge_class = "fail";
        verdict.badge_text = "Fail";
    } else if (verdict.has_checks) {
        verdict.badge_class = "pass";
        verdict.badge_text = "Pass";
    }
    return verdict;
}

void appendFlowSection(std::ostringstream &out, const Inputs &inputs) {
    out << "<section id=\"flow\">\n<h2>Test flow</h2>\n";
    if (!inputs.flow) {
        out << "<p class=\"empty\">No test-flow result is available.</p>\n</section>\n";
        return;
    }
    const FlowResult &flow = *inputs.flow;
    const FlowVerdict verdict = flowVerdict(flow);
    out << "<h3>" << htmlEscape(flow.name) << " ";
    out << "<span class=\"status " << verdict.badge_class << "\">" << verdict.badge_text
        << "</span>";
    out << "</h3>\n";
    if (!flow.ok) {
        out << "<p class=\"failure\">"
            << htmlEscape(std::string(flowErrorCodeName(flow.error.code)) + ": " +
                          flow.error.message)
            << "</p>\n";
    }
    out << "<p class=\"config\">Rows: " << flow.rows.size() << ", checks passed: " << verdict.passed
        << ", failed: " << verdict.failed << ".</p>\n";
    out << "<div class=\"scroll\"><table class=\"flow\">\n";
    appendTableHead(out, {"Row", "Conditions", "Metrics", "Checks", "Verdict"});
    out << "<tbody>\n";
    for (std::size_t index = 0; index < flow.rows.size(); ++index) {
        const FlowRow &row = flow.rows[index];
        out << "<tr><td>" << (index + 1) << "</td><td><ul class=\"flow-list\">";
        for (const ConditionValue &condition : row.conditions)
            out << "<li>" << htmlEscape(conditionItem(condition)) << "</li>";
        out << "</ul></td><td><ul class=\"flow-list\">";
        for (const MetricSample &metric : row.metrics)
            out << "<li>" << htmlEscape(metricItem(metric)) << "</li>";
        out << "</ul></td><td><ul class=\"flow-list\">";
        for (const CheckResult &check : row.checks)
            out << "<li>" << htmlEscape(checkItem(check)) << "</li>";
        out << "</ul></td><td>" << htmlEscape(rowVerdictText(row)) << "</td></tr>\n";
    }
    out << "</tbody>\n</table></div>\n</section>\n";
}

// Schematic section: a plain overview always, then one highlighted figure per
// budgeted mode whose cascade reaches an output (the mode's stage node labels
// are taken as node labels). Rendered from the snapshot's engine (topology)
// and its serialized-position map.
void appendSchematicsSection(std::ostringstream &out, const Inputs &inputs) {
    out << "<section id=\"schematics\">\n<h2>Schematic</h2>\n";
    if (!inputs.schematic) {
        out << "<p class=\"empty\">No schematic snapshot is available.</p>\n</section>\n";
        return;
    }
    const auto &snapshot = *inputs.schematic;
    out << "<figure class=\"schematic\"><figcaption>Overview</figcaption>\n"
        << schematic_export::renderSvg(snapshot.graph, snapshot.positions, snapshot.style)
        << "</figure>\n";
    if (inputs.evaluation) {
        for (const RfBudgetModeResult &mode : inputs.evaluation->modes) {
            std::vector<std::string> stage_labels;
            for (const RfBudgetCascade &cascade : mode.cascades)
                for (const RfBudgetStageResult &stage : cascade.stages)
                    stage_labels.push_back(stage.stage);
            if (stage_labels.empty())
                continue; // no reached output for this mode
            const schematic_export::Highlight highlighted =
                schematic_export::nodesForStageLabels(snapshot.graph, stage_labels);
            out << "<figure class=\"schematic\"><figcaption>" << htmlEscape(mode.mode_name)
                << "</figcaption>\n"
                << schematic_export::renderSvg(snapshot.graph, snapshot.positions, snapshot.style,
                                               highlighted)
                << "</figure>\n";
        }
    }
    out << "</section>\n";
}

std::string cssVars(const bool light) {
    const auto hex = [](uint32_t rgb) {
        char text[8];
        std::snprintf(text, sizeof(text), "#%06x", rgb);
        return std::string(text);
    };
    if (light) {
        // Print/light fallback: white paper, dark text; status colours keep their hues but
        // darken so they read on white.
        return R"CSS(
  --bg: #f4f6f8;
  --surface: #ffffff;
  --text: #222b33;
  --muted: #55616d;
  --faint: #6b7783;
  --border: #d8dee4;
  --th-bg: #eef2f5;
  --row-alt: #f8fafb;
  --pass-bg: #e3f5e9; --pass-fg: #1d6b3a;
  --fail-bg: #fce8e8; --fail-fg: #9b2c2c;
  --incomplete-bg: #fff4d6; --incomplete-fg: #7a5a00;
  --neutral-bg: #eef2f5; --neutral-fg: #55616d;
  --plot-bg: #ffffff;
  --plot-grid: #e5e9ed;
  --plot-axis: #b9c3cd;
  --plot-label: #55616d;
  --plot-title: #33414e;
  --plot-ref: #b3261e;
  --plot-series-1: #2b6cb0;
  --plot-series-2: #b45309;
  --plot-series-3: #1d6b3a;
  --sch-node-bg: #ffffff;
  --sch-title-bar: #6b7783;
  --sch-link: #7a8794;
  --sch-pin: #33414e;
  --sch-pin-hot: #b3261e;
  --accent: #3b3b58;
  --cover-text: #f5f6f8;
)CSS";
    }
    return std::string("\n  --bg: ") + hex(ui_tokens::kCanvasEditorBg) +
           ";\n  --surface: " + hex(ui_tokens::kCanvasNodeBg) +
           ";\n  --text: #e8eaf0;\n  --muted: #a7b0bd;\n  --faint: #8b95a3;\n"
           "  --border: #3a3a4c;\n  --th-bg: #2c2c3a;\n  --row-alt: #26263266;\n"
           "  --pass-bg: #1d3b26; --pass-fg: " +
           hex(ui_tokens::kStatusPass) +
           ";\n  --fail-bg: #3d1d1d; --fail-fg: " + hex(ui_tokens::kStatusFail) +
           ";\n  --incomplete-bg: #3b3016; --incomplete-fg: " + hex(ui_tokens::kStatusWarn) +
           ";\n  --neutral-bg: #2c2c3a; --neutral-fg: #a7b0bd;\n"
           "  --plot-bg: #1e1e26;\n  --plot-grid: #323241;\n  --plot-axis: #55556a;\n"
           "  --plot-label: #a7b0bd;\n  --plot-title: #cfd4dd;\n"
           "  --plot-ref: " +
           hex(ui_tokens::kStatusFail) + ";\n  --plot-series-1: " + hex(ui_tokens::kPlotSeries1) +
           ";\n  --plot-series-2: " + hex(ui_tokens::kPlotSeries2) +
           ";\n  --plot-series-3: " + hex(ui_tokens::kPlotSeries3) +
           ";\n"
           "  --sch-node-bg: " +
           hex(ui_tokens::kCanvasNodeBg) +
           ";\n  --sch-title-bar: " + hex(ui_tokens::kCanvasTitleBar) +
           ";\n  --sch-link: " + hex(ui_tokens::kCanvasLink) +
           ";\n  --sch-pin: " + hex(ui_tokens::kCanvasPin) +
           ";\n  --sch-pin-hot: " + hex(ui_tokens::kCanvasPinHovered) +
           ";\n"
           "  --accent: " +
           hex(ui_tokens::kCanvasTitleBar) + ";\n  --cover-text: #f5f6f8;\n";
}

// Executive summary: overall verdict, per-mode dashboard, and a table of
// contents. Pure rendering over data the sections already compute
// (aggregateVerdict, the flow's row counts).
void appendSummarySection(std::ostringstream &out, const Inputs &inputs) {
    // The headline verdict is the worst of the requirements modes (the same
    // aggregation the requirements section reports) and the flow checks.
    ReceiverRequirementStatus overall = ReceiverRequirementStatus::NotConfigured;
    if (inputs.requirements) {
        for (const ReceiverRequirementsMode &mode : inputs.requirements->modes) {
            const RfBudgetModeResult *budget =
                inputs.evaluation ? findRfBudgetModeResult(*inputs.evaluation, mode.id) : nullptr;
            // A mode with no budget result reads Incomplete in its dashboard
            // row (the default evaluation), so the headline matches it.
            overall = worseStatus(overall, budget ? aggregateVerdict(*budget).overall
                                                  : ReceiverRequirementStatus::Incomplete);
        }
    }
    std::optional<FlowVerdict> flow;
    if (inputs.flow) {
        flow = flowVerdict(*inputs.flow);
        if (flow->badge_class == std::string_view{"fail"})
            overall = worseStatus(overall, ReceiverRequirementStatus::Fail);
        else if (flow->badge_class == std::string_view{"pass"})
            overall = worseStatus(overall, ReceiverRequirementStatus::Pass);
    }

    out << "<section id=\"summary\">\n<h2>Executive summary</h2>\n";
    out << "<p>Budget predictions and test flow checks only. Overall verdict: "
        << statusBadge(overall) << "</p>\n";

    out << "<table class=\"verdicts\">\n";
    appendTableHead(out, {"Area", "Scope", "Verdict"});
    out << "<tbody>\n";
    if (inputs.requirements) {
        if (inputs.requirements->modes.empty()) {
            out << "<tr><td>Budget prediction</td><td>None configured</td><td>"
                << statusBadge(ReceiverRequirementStatus::NotConfigured) << "</td></tr>\n";
        } else if (!inputs.requirements->invalid_reason.empty()) {
            out << "<tr><td>Budget prediction</td><td colspan=\"2\">"
                << htmlEscape(inputs.requirements->invalid_reason) << "</td></tr>\n";
        } else {
            for (const ReceiverRequirementsMode &mode : inputs.requirements->modes) {
                const RfBudgetModeResult *budget =
                    inputs.evaluation ? findRfBudgetModeResult(*inputs.evaluation, mode.id)
                                      : nullptr;
                const ReceiverRequirementsEvaluation evaluation =
                    budget ? aggregateVerdict(*budget) : ReceiverRequirementsEvaluation{};
                out << "<tr><td>Budget prediction</td><td>" << htmlEscape(mode.name) << "</td><td>"
                    << statusBadge(evaluation.overall) << "</td></tr>\n";
            }
        }
    } else {
        out << "<tr><td>Budget prediction</td><td>Not available</td><td>"
            << statusBadge(ReceiverRequirementStatus::NotConfigured) << "</td></tr>\n";
    }
    if (inputs.flow) {
        out << "<tr><td>Test flow</td><td>" << htmlEscape(inputs.flow->name) << " (rows "
            << inputs.flow->rows.size() << ", checks passed " << flow->passed << ", failed "
            << flow->failed << ")</td><td><span class=\"status " << flow->badge_class << "\">"
            << flow->badge_text << "</span></td></tr>\n";
    } else {
        out << "<tr><td>Test flow</td><td>Not available</td><td>"
            << "<span class=\"status neutral\">Completed</span></td></tr>\n";
    }
    out << "</tbody>\n</table>\n";

    out << "<nav class=\"toc\"><strong>Contents</strong><ul>\n"
        << "<li><a href=\"#requirements\">Receiver requirements — Budget prediction</a></li>\n"
        << "<li><a href=\"#measured-requirements\">Live measured Receiver Requirements</a></li>\n"
        << "<li><a href=\"#budget\">RF budget</a></li>\n"
        << "<li><a href=\"#frequency-plan\">Frequency plan</a></li>\n"
        << "<li><a href=\"#phase-noise\">Phase noise and reciprocal mixing</a></li>\n"
        << "<li><a href=\"#flow\">Test flow</a></li>\n"
        << "<li><a href=\"#placed-components\">Placed component models</a></li>\n"
        << "<li><a href=\"#schematics\">Schematic</a></li>\n"
        << "</ul></nav>\n</section>\n";
}

// A CSS <string> literal for a user-supplied value: escape backslash first,
// then the double quote; newlines and other control characters are dropped
// because they are invalid raw inside a CSS string, and a trailing backslash
// is quoted so it cannot escape the closing quote.
std::string cssStringEscape(const std::string &text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char ch = text[index];
        // A CSS string can appear inside a <style> block, so '<' must not
        // reach the parser raw: a "</style>" sequence in a project name or
        // font family would otherwise terminate the style block. Hex-escape
        // it; CSS decodes it and the rendered text is unchanged. A hex
        // escape greedily eats following hex digits, so pad with a space
        // when the next character is one.
        if (ch == '<') {
            escaped.append("\\3c ");
            const char next = index + 1 < text.size() ? text[index + 1] : '\0';
            if (std::isxdigit(static_cast<unsigned char>(next)))
                escaped.push_back(' ');
            continue;
        }
        if (ch == '\\' || ch == '"')
            escaped.push_back('\\');
        if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) == 0x7f)
            continue;
        escaped.push_back(ch);
    }
    return escaped;
}

std::string htmlStyle(const Inputs &inputs) {
    // Screens run the app's UI-font stack (--font-body) and tabs read in
    // --font-mono; @page paginates with a running footer, page numbers, and
    // whole tables. Print keeps the light token set on the same variables.
    // A font family chosen in the app leads the body stack, CSS-escaped.
    const std::string applied = inputs.font_family.empty()
                                    ? std::string()
                                    : "\"" + cssStringEscape(inputs.font_family) + "\", ";
    return R"CSS(
:root { color-scheme: dark; )CSS" +
           cssVars(false) + R"CSS(
  --font-body: )CSS" +
           applied +
           R"CSS(-apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
  --font-mono: Consolas, "Cascadia Mono", "SF Mono", Menlo, "DejaVu Sans Mono", monospace;
}
body { margin: 0; background: var(--bg); color: var(--text);
       font: 15px/1.55 var(--font-body); }
main { max-width: 1100px; margin: 0 auto; padding: 36px 28px 64px; background: var(--surface);
       box-shadow: 0 1px 3px rgba(0,0,0,.35); }
/* Cover: the brand band and the document identity live above the report. */
header.cover { background: var(--bg); margin: -36px -28px 0; padding: 28px 28px 18px; }
header.cover .band { height: 6px; border-radius: 3px; margin: 0 0 22px;
                     background: var(--accent); }
header.cover h1 { margin: 0 0 2px; font-size: 28px; letter-spacing: -.01em; }
header.cover h2 { margin: 0 0 14px; padding: 0; border: 0; font-size: 18px; color: var(--muted); }
header.cover h2.status, header.cover h2 span { display: inline-flex; }
/* The running text and the numbers read in one family everywhere. */
h1 { margin: 0 0 4px; font-size: 28px; letter-spacing: -.01em; }
h2 { margin: 38px 0 10px; padding-top: 14px; border-top: 1px solid var(--border); font-size: 21px; }
h3 { margin: 24px 0 6px; font-size: 17px; }
h4 { margin: 20px 0 6px; font-size: 15px; color: var(--muted); }
h5 { margin: 14px 0 4px; font-size: 13px; text-transform: uppercase; letter-spacing: .04em; color: var(--faint); }
p, ul { margin: 8px 0; }
.subtitle { color: var(--faint); margin: 0 0 14px; }
.meta { display: grid; grid-template-columns: 140px 1fr; gap: 2px 14px; font-size: 13.5px; color: var(--muted); }
.meta dt { color: var(--faint); }
.meta dd { margin: 0; }
table { border-collapse: collapse; width: 100%; margin: 12px 0; font-size: 13px;
        font-variant-numeric: tabular-nums; }
th, td { border: 1px solid var(--border); padding: 6px 8px; text-align: left; vertical-align: top; }
th { background: var(--th-bg); font-weight: 600; }
tbody tr:nth-child(even) td { background: var(--row-alt); }
td:first-child { font-weight: 500; }
.overall td { font-weight: 600; }
.status { display: inline-block; border-radius: 999px; padding: 0 8px; font-size: 12px; font-weight: 600; white-space: nowrap; }
.status.pass { background: var(--pass-bg); color: var(--pass-fg); }
.status.fail { background: var(--fail-bg); color: var(--fail-fg); }
.status.incomplete { background: var(--incomplete-bg); color: var(--incomplete-fg); }
.status.neutral { background: var(--neutral-bg); color: var(--neutral-fg); }
.pill { display: inline-block; border-radius: 4px; padding: 0 6px; font-size: 11px; font-weight: 500; background: var(--neutral-bg); color: var(--neutral-fg); }
.empty { color: var(--faint); font-style: italic; }
.failure { color: var(--fail-fg); }
.note { color: var(--faint); font-size: 13px; }
.config { color: var(--muted); font-size: 13px; }
ul.failures { margin: 4px 0 10px 20px; padding: 0; }
ul.failures li { margin: 3px 0; color: var(--fail-fg); }
ul.points { margin: 4px 0 10px 20px; padding: 0; font-size: 13px; }
/* Stage blocks replace the 18-column table: one heading and one metric table
   per stage, so the page never scrolls sideways. */
.stage { margin: 14px 0; }
.stage-title { margin: 16px 0 4px; }
table.stage-metrics { width: auto; min-width: 50%; }
/* Structured lists replace the semicolon-joined flow cells. */
ul.flow-list { margin: 0; padding-left: 16px; font-size: 13px; }
ul.flow-list li { margin: 1px 0; }
td.dash { text-align: center; font-weight: 400; }
ol.notes { margin: 4px 0 10px 20px; padding: 0; font-size: 12.5px; color: var(--faint); }
ol.notes li { margin: 1px 0; }
sup { line-height: 0; }
.scroll { overflow-x: auto; }
figure.plot { margin: 14px 0 18px; padding: 10px 12px; border: 1px solid var(--border); border-radius: 6px; background: var(--th-bg); }
figure.plot figcaption { font-weight: 600; font-size: 13px; color: var(--muted); margin-bottom: 4px; }
figure.plot > svg { display: block; width: 100%; height: auto; max-width: 760px; }
svg text { font-variant-numeric: tabular-nums; }
.plot-legend { display: flex; flex-wrap: wrap; gap: 4px 18px; margin: 6px 2px 0; font-size: 12.5px; }
.legend-item { display: inline-flex; align-items: center; gap: 6px; color: var(--text); white-space: nowrap; }
.legend-swatch { display: inline-block; flex: none; width: 28px; height: 10px; }
figure.schematic { margin: 14px 0 18px; padding: 10px 12px; border: 1px solid var(--border); border-radius: 6px; background: var(--th-bg); }
figure.schematic figcaption { font-weight: 600; font-size: 13px; color: var(--muted); margin-bottom: 4px; }
figure.schematic > svg { display: block; width: 100%; height: auto; max-width: 900px; margin: 0 auto; }
/* Executive summary */
.toc { border: 1px solid var(--border); border-radius: 6px; padding: 10px 16px; margin: 18px 0; }
.toc a { color: var(--muted); text-decoration: none; }
.toc a:hover { text-decoration: underline; }
.toc li { margin: 2px 0; }
table.verdicts td:first-child { font-weight: 600; }
.count { display: inline-block; min-width: 2.2em; text-align: center; border-radius: 4px; padding: 0 6px; font-size: 12px; font-weight: 600; }
.count.pass { background: var(--pass-bg); color: var(--pass-fg); }
.count.fail { background: var(--fail-bg); color: var(--fail-fg); }
.count.neutral { background: var(--neutral-bg); color: var(--neutral-fg); }
/* Print: the same document paginates. `@page` takes A4 with pre-punched
   room; the bottom margin boxes carry the running project name and page
   numbers. The rules reserve layout room off print too, so a page break
   moves no table. */
@media screen { body { margin-top: 0.75rem; } }
@media print {
  :root { )CSS" +
           std::string("color-scheme: light; ") + cssVars(true) + R"CSS( }
  body { background: var(--bg); color: var(--text); margin-top: 0; }
  main { box-shadow: none; max-width: none; padding: 0; }
  @page { size: A4; margin: 15mm 12mm 15mm 12mm;
          /* Margin boxes sit outside the page content area, where nothing
             paints a background, so they take a paper-visible dark token
             rather than --cover-text, whose near-white value is meant for
             text over the dark cover band. */
          @bottom-left { content: "Design Review Report - " var(--project);
                         color: var(--muted); font-family: var(--font-body); font-size: 8.5pt; }
          @bottom-right { content: "Page " counter(page) " of " counter(pages);
                          color: var(--muted); font-family: var(--font-body); font-size: 8.5pt; } }
  h2, h3, h4, h5 { break-after: avoid; }
  figure.plot, figure.schematic, table { break-inside: avoid; }
  tr { break-inside: avoid; }
  .plot, .schematic { height: auto; }
  .scroll { overflow: visible; }
}
)CSS";
}

} // namespace

std::string htmlEscape(const std::string &text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (const char ch : text) {
        switch (ch) {
        case '&':
            escaped += "&amp;";
            break;
        case '<':
            escaped += "&lt;";
            break;
        case '>':
            escaped += "&gt;";
            break;
        case '"':
            escaped += "&quot;";
            break;
        case '\'':
            escaped += "&#39;";
            break;
        default:
            escaped += ch;
            break;
        }
    }
    return escaped;
}

std::string csvField(const std::string &text) {
    const bool quote = text.find_first_of(",\"\r\n") != std::string::npos;
    if (!quote)
        return text;
    std::string quoted = "\"";
    for (const char ch : text) {
        if (ch == '"')
            quoted += '"';
        quoted += ch;
    }
    quoted += '"';
    return quoted;
}

static std::string dataFileLocation(const ComponentDataSource &source, const Inputs &inputs) {
    const std::filesystem::path path(source.path);
    if (!path.empty() && !inputs.project_path.empty()) {
        const auto relative =
            path.lexically_relative(std::filesystem::path(inputs.project_path).parent_path());
        if (!relative.empty() && *relative.begin() != "..")
            return relative.generic_string();
    }
    return path.generic_string();
}

static void appendPlacedComponents(std::ostringstream &out, const Inputs &inputs) {
    out << "<section id=\"placed-components\"><h2>Placed component models</h2>\n"
           "<p>Active circuit only, not RF Budget stages. Data origin is a declaration, not "
           "verification of hardware or of other model parameters.</p>\n";
    if (inputs.placed_components.empty()) {
        out << "<p class=\"empty\">No placed components.</p>\n</section>\n";
        return;
    }
    out << "<table><thead><tr><th>Component</th><th>Part number</th><th>Model</th>"
           "<th>Data source</th><th>File</th><th>Use or fallback</th><th>File location</th>"
           "</tr></thead><tbody>\n";
    for (const auto &component : inputs.placed_components) {
        const auto write_row = [&](const ComponentDataSource &source) {
            out << "<tr><td>" << htmlEscape(component.label) << "</td><td>"
                << htmlEscape(component.part_number) << "</td><td>"
                << htmlEscape(component.provenance.model) << "</td><td>"
                << htmlEscape(source.status) << "</td><td>" << htmlEscape(source.file)
                << "</td><td>" << htmlEscape(source.detail) << "</td><td>"
                << htmlEscape(dataFileLocation(source, inputs)) << "</td></tr>\n";
        };
        if (component.provenance.sources.empty())
            write_row({"No external data", {}, {}, {}});
        for (const auto &source : component.provenance.sources)
            write_row(source);
    }
    out << "</tbody></table>\n</section>\n";
}

std::string renderHtml(const Inputs &inputs) {
    const std::string project =
        inputs.project_name.empty() ? "Untitled project" : inputs.project_name;
    std::ostringstream out;
    out << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
        << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
        << "<title>" << kDocumentTitle << " - " << htmlEscape(project) << "</title>\n<style>"
        << ":root { --project: \"" << cssStringEscape(project) << "\"; }\n"
        << htmlStyle(inputs) << "</style>\n</head>\n<body>\n<main>\n";
    // Cover block: the brand band above the title, the project name, and the
    // same meta grid the report has always carried.
    out << "<header class=\"cover\">\n<div class=\"band\"></div>\n";
    out << "<h1>" << kDocumentTitle << "</h1>\n";
    out << "<h2>" << htmlEscape(project) << "</h2>\n";
    out << "<dl class=\"meta\">\n";
    if (!inputs.project_path.empty())
        out << "<dt>Project file</dt><dd>" << htmlEscape(inputs.project_path) << "</dd>\n";
    if (!inputs.active_graph.empty())
        out << "<dt>Active graph</dt><dd>" << htmlEscape(inputs.active_graph) << "</dd>\n";
    if (!inputs.app_version.empty())
        out << "<dt>Application</dt><dd>" << htmlEscape(inputs.app_version) << "</dd>\n";
    if (!inputs.generated_at.empty())
        out << "<dt>Generated</dt><dd>" << htmlEscape(inputs.generated_at) << "</dd>\n";
    out << "</dl>\n</header>\n";
    out << "<p class=\"note\">This report covers the project as evaluated at export time. "
           "Markers, hidden traces, and other view state are not included, so the "
           "report reflects the evaluated project rather than the view.</p>\n";

    appendSummarySection(out, inputs);
    if (inputs.dependencies) {
        out << "<section id=\"dependencies\"><h2>Design dependency handoff</h2>"
               "<p>The HTML contains results, not the design files. Share the companion "
               "<code>.dependencies.json</code> and the listed files with the same app build. "
               "File hashes describe disk bytes at export. Measured DSA asset IDs describe "
               "the imported Touchstone payload, not its original file on disk. "
               "Reopen and rerun the copied project to check reproducibility.</p>";
        const auto &warnings = inputs.dependencies->at("warnings");
        if (!warnings.empty()) {
            out << "<ul>";
            for (const auto &warning : warnings)
                out << "<li>" << htmlEscape(warning.get<std::string>()) << "</li>";
            out << "</ul>";
        }
        out << "</section>\n";
    }
    appendRequirementsSection(out, inputs);
    appendMeasuredSection(out, inputs);
    appendBudgetSection(out, inputs);
    appendFrequencyPlanSection(out, inputs);
    appendPhaseNoiseSection(out, inputs);
    appendFlowSection(out, inputs);
    appendPlacedComponents(out, inputs);
    appendSchematicsSection(out, inputs);

    out << "</main>\n</body>\n</html>\n";
    return out.str();
}

std::string renderCsv(const Inputs &inputs) {
    std::ostringstream out;
    out << "# Design Review Report\n";
    out << "# Project: "
        << csvField(inputs.project_name.empty() ? "Untitled project" : inputs.project_name) << "\n";
    if (!inputs.project_path.empty())
        out << "# Project file: " << csvField(inputs.project_path) << "\n";
    if (!inputs.active_graph.empty())
        out << "# Active graph: " << csvField(inputs.active_graph) << "\n";
    if (!inputs.app_version.empty())
        out << "# Application: " << csvField(inputs.app_version) << "\n";
    if (!inputs.generated_at.empty())
        out << "# Generated: " << csvField(inputs.generated_at) << "\n";

    // Keep identifiers literal when the CSV is opened in a spreadsheet.
    const auto identifier_field = [](const std::string &text) {
        const auto first = text.find_first_not_of(" \t\r\n");
        if (first != std::string::npos &&
            std::string_view("=+-@").find(text[first]) != std::string_view::npos)
            return csvField("'" + text);
        return csvField(text);
    };
    out << "\n# Placed component models (active circuit)\n"
           "Component,Part number,Model,Data source,File,Use or fallback,File location\n";
    for (const auto &component : inputs.placed_components) {
        const auto write_row = [&](const ComponentDataSource &source) {
            out << identifier_field(component.label) << ','
                << identifier_field(component.part_number) << ','
                << csvField(component.provenance.model) << ',' << csvField(source.status) << ','
                << identifier_field(source.file) << ',' << csvField(source.detail) << ','
                << identifier_field(dataFileLocation(source, inputs)) << '\n';
        };
        if (component.provenance.sources.empty())
            write_row({"No external data", {}, {}, {}});
        for (const auto &source : component.provenance.sources)
            write_row(source);
    }

    out << "\n# Requirements — Budget prediction\n";
    out << "Mode,Metric,Predicted verdict,Limit,Predicted range\n";
    if (inputs.requirements) {
        for (const ReceiverRequirementsMode &mode : inputs.requirements->modes) {
            if (!mode.config) {
                out << csvField(mode.name) << ",Configuration,Not configured,,\n";
                continue;
            }
            const RfBudgetModeResult *budget =
                inputs.evaluation ? findRfBudgetModeResult(*inputs.evaluation, mode.id) : nullptr;
            const ReceiverRequirementsEvaluation evaluation =
                budget ? aggregateVerdict(*budget) : ReceiverRequirementsEvaluation{};
            visitConfiguredMetrics(*mode.config, evaluation,
                                   [&](const char *name, const std::string &limit,
                                       const auto &metric, const char *unit) {
                                       out << csvField(mode.name) << ',' << csvField(name) << ','
                                           << requirementStatusText(metric.status) << ','
                                           << csvField(limit) << ','
                                           << csvField(observedText(metric, unit)) << '\n';
                                   });
            out << csvField(mode.name) << ",Overall," << requirementStatusText(evaluation.overall)
                << ",,\n";
        }
    }
    appendMeasuredCsv(out, inputs);

    out << "\n# Budget stages (predicted)\n";
    out << "Mode,Output,Stage,In,Out,Gain (dB),NF (dB),OIP3 (dBm),Cumulative gain (dB),"
           "Cumulative NF (dB),IIP3 (dBm),Level (dBm),NF share (%),P1dB headroom (dB),"
           "MDS (dBm),SFDR (dB),DR2 (dB),DR3 (dB),OIP3 out (dBm),P1dB out (dBm),"
           "ADC zone,ADC output (Hz),Spectral inversion,Alias collision,Fold noise (dB),"
           "Spur report,PN SNR (dB),RM floor (dBm)\n";
    if (inputs.evaluation) {
        for (const RfBudgetModeResult &mode : inputs.evaluation->modes) {
            const ReceiverRequirementsConfig *config = configForMode(inputs, mode.mode_id);
            for (const RfBudgetCascade &cascade : mode.cascades) {
                for (const RfBudgetStageResult &stage : cascade.stages) {
                    const auto cell = [&](const RfBudgetSeries &series) {
                        if (!config)
                            return std::string("unavailable (no requirements config)");
                        return seriesRangeText(series, inputs.evaluation->reasons,
                                               cascade.frequencies_Hz, config->band_start_Hz,
                                               config->band_stop_Hz);
                    };
                    out << csvField(mode.mode_name) << "," << csvField(cascade.output) << ","
                        << csvField(stage.stage) << "," << stage.input_port << ","
                        << stage.output_port << ",";
                    const RfBudgetSeries *series[] = {&stage.gain_dB,
                                                      &stage.nf_dB,
                                                      &stage.oip3_dBm,
                                                      &stage.cumulative_gain_dB,
                                                      &stage.cumulative_nf_dB,
                                                      &stage.cumulative_iip3_dBm,
                                                      &stage.level_dBm,
                                                      &stage.nf_share_percent,
                                                      &stage.p1db_headroom_dB,
                                                      &stage.mds_dBm,
                                                      &stage.sfdr_dB,
                                                      &stage.dr2_dB,
                                                      &stage.dr3_dB,
                                                      &stage.oip3_out_dBm,
                                                      &stage.p1db_out_dBm,
                                                      &stage.nyquist_zone,
                                                      &stage.adc_output_frequency_Hz,
                                                      &stage.spectral_inversion,
                                                      &stage.alias_collision,
                                                      &stage.fold_noise_dB};
                    for (std::size_t index = 0; index < std::size(series); ++index) {
                        if (index != 0)
                            out << ",";
                        out << csvField(cell(*series[index]));
                    }
                    out << "," << csvField(stage.spur_summary) << ","
                        << csvField(cell(stage.phase_noise_snr_dB)) << ","
                        << csvField(cell(stage.reciprocal_mixing_floor_dBm)) << "\n";
                }
            }
        }
    }

    out << "\n# Model warnings (budget prediction)\nMode,Output,Warning\n";
    if (inputs.evaluation) {
        for (const auto &mode : inputs.evaluation->modes)
            for (const auto &cascade : mode.cascades)
                for (const auto &warning : cascade.warnings)
                    out << csvField(mode.mode_name) << "," << csvField(cascade.output) << ","
                        << csvField(warning) << "\n";
    }

    out << "\n# Failures (budget prediction)\n";
    out << "Mode,Output,Failure\n";
    if (inputs.evaluation) {
        for (const RfBudgetModeResult &mode : inputs.evaluation->modes) {
            for (const RfBudgetCascade &cascade : mode.cascades) {
                for (const RfBudgetFailure &failure : cascade.failures) {
                    out << csvField(mode.mode_name) << "," << csvField(cascade.output) << ","
                        << csvField(rfBudgetFailureText(failure)) << "\n";
                }
            }
        }
    }

    out << "\n# Figures of merit (budget prediction)\n";
    out << "Mode,Output,Metric,Minimum,Maximum,Unit\n";
    if (inputs.evaluation) {
        for (const RfBudgetModeResult &mode : inputs.evaluation->modes) {
            const ReceiverRequirementsConfig *config = configForMode(inputs, mode.mode_id);
            if (!config)
                continue;
            for (const RfBudgetCascade &cascade : mode.cascades) {
                const RfBudgetOutputFigures figures = summarizeRfBudgetFigures(cascade, *config);
                const auto row = [&](const char *name, const char *unit,
                                     const RfBudgetFigureRange &range) {
                    out << csvField(mode.mode_name) << "," << csvField(cascade.output) << ","
                        << csvField(name) << ","
                        << (range.minimum ? formatDb(*range.minimum) : std::string("unavailable"))
                        << ","
                        << (range.maximum ? formatDb(*range.maximum) : std::string("unavailable"))
                        << "," << unit << "\n";
                };
                row("Noise floor", "dBm", figures.noise_floor_dBm);
                row("MDS", "dBm", figures.mds_dBm);
                row("SFDR", "dB", figures.sfdr_dB);
                row("DR2", "dB", figures.dr2_dB);
                row("DR3", "dB", figures.dr3_dB);
                row("OIP3 out", "dBm", figures.oip3_out_dBm);
                row("P1dB out", "dBm", figures.p1db_out_dBm);
                row("EIRP", "dBm", figures.eirp_dBm);
                row("Phase-noise-limited SNR", "dB", figures.phase_noise_snr_dB);
                row("Reciprocal mixing floor", "dBm", figures.reciprocal_mixing_floor_dBm);
            }
        }
    }

    out << "\n# Frequency plan\n";
    out << "Status,Wanted RF,Image RF,IF centre,LO,Side,Order limit,Summary\n";
    const frequency_plan::ConversionPlan *plan_ptr = nullptr;
    std::optional<frequency_plan::ConversionAnalysis> plan_analysis;
    frequency_plan::ConversionPlan plan;
    if (inputs.frequency_plan) {
        const auto &plan_inputs = *inputs.frequency_plan;
        plan = frequency_plan::makeConversionPlan(
            {plan_inputs.rf_start_Hz, plan_inputs.rf_stop_Hz}, plan_inputs.lo_Hz, plan_inputs.side,
            plan_inputs.if_center_Hz, plan_inputs.if_bandwidth_Hz);
        plan.name = "Conversion 1";
        plan_ptr = &plan;
        plan_analysis = frequency_plan::analyzeConversion(plan, plan_inputs.max_order);
        if (plan_analysis->valid) {
            out << "Valid," << csvField(formatFrequency(plan_analysis->wanted_rf_Hz)) << ","
                << csvField(formatFrequency(plan_analysis->image_rf_Hz)) << ","
                << csvField(formatFrequency(plan_analysis->if_center_Hz)) << ","
                << csvField(formatFrequency(plan_inputs.lo_Hz)) << ","
                << csvField(conversionSideText(plan_inputs.side)) << "," << plan_inputs.max_order
                << "," << csvField(plan_analysis->summary) << "\n";
        } else {
            // Status plus six empty columns (wanted RF through order limit) before Summary.
            out << "Invalid,,,,,,," << csvField(plan_analysis->error) << "\n";
        }
    }
    out << "Kind,Order,LO x,RF x,RF frequency,IF frequency,IF offset,RF in band\n";
    if (plan_analysis && plan_analysis->valid) {
        for (const auto &response : plan_analysis->responses) {
            out << csvField(frequency_plan::responseKindName(response.kind)) << ","
                << response.order() << "," << response.lo_multiple << "," << response.rf_multiple
                << "," << csvField(formatFrequency(response.rf_Hz)) << ","
                << csvField(formatFrequency(response.if_Hz)) << ","
                << csvField(formatFrequency(response.if_offset_Hz)) << ","
                << (response.rf_in_band ? "yes" : "no") << "\n";
        }
    }
    if (inputs.frequency_plan && inputs.frequency_plan->two_conversions && plan_ptr &&
        plan_analysis && plan_analysis->valid) {
        const auto &plan_inputs = *inputs.frequency_plan;
        const double half_band = 0.5 * plan_inputs.if_bandwidth_Hz;
        const frequency_plan::FrequencyBand first_if{plan_inputs.if_center_Hz - half_band,
                                                     plan_inputs.if_center_Hz + half_band};
        auto second = frequency_plan::makeConversionPlan(
            first_if, plan_inputs.lo2_Hz, plan_inputs.side2, plan_inputs.if2_center_Hz,
            plan_inputs.if2_bandwidth_Hz);
        second.name = "Conversion 2";
        const auto chain = frequency_plan::analyzeChain({*plan_ptr, second}, plan_inputs.max_order);
        out << "\n# Frequency plan chain\nKind,Total order,RF frequency,Final IF,Stages\n";
        if (chain.valid) {
            for (const auto &response : chain.responses) {
                std::string stages;
                for (std::size_t index = 0; index < response.stages.size(); ++index) {
                    if (index != 0)
                        stages += "; ";
                    stages += std::to_string(response.stages[index].lo_multiple) + "x" +
                              std::to_string(response.stages[index].rf_multiple);
                }
                out << csvField(frequency_plan::responseKindName(response.kind)) << ","
                    << response.total_order << "," << csvField(formatFrequency(response.rf_Hz))
                    << "," << csvField(formatFrequency(response.final_if_Hz)) << ","
                    << csvField(stages) << "\n";
            }
        } else {
            out << "Invalid,0,,," << csvField(chain.error) << "\n";
        }
    }

    out << "\n# Phase noise and reciprocal mixing\n";
    out << "Metric,Value,Unit\n";
    std::optional<phase_noise::PhaseNoiseResult> phase_result;
    std::optional<phase_noise::PhaseNoiseInputs> phase_inputs;
    if (inputs.frequency_plan) {
        const auto &plan_inputs = *inputs.frequency_plan;
        phase_inputs = plan_inputs.phase_noise;
        phase_inputs->carrier_Hz = plan_inputs.lo_Hz;
        phase_inputs->channel_bandwidth_Hz = plan_inputs.if_bandwidth_Hz;
        phase_result = phase_noise::evaluate(*phase_inputs);
        if (!phase_result->valid) {
            out << "Status," << csvField("Invalid: " + phase_result->error) << ",\n";
        } else {
            out << "Spot L(f) at " << csvField(formatFrequency(phase_inputs->spot_offset_Hz)) << ","
                << formatDb(phase_result->spot_dBcPerHz) << ",dBc/Hz\n";
            out << "Integrated noise," << formatDb(phase_result->integrated_noise_dBc) << ",dBc\n";
            out << "Integrated phase," << formatValue(phase_result->integrated_phase_deg, 4)
                << ",deg RMS\n";
            double jitter_value = 0.0;
            std::string jitter_unit;
            formatJitter(phase_result->jitter_s, jitter_value, jitter_unit);
            out << "Integrated jitter," << formatValue(jitter_value, 3) << ","
                << csvField(jitter_unit) << "\n";
            out << "Phase-noise-limited SNR," << formatDb(phase_result->snr_dB) << ",dB\n";
            if (phase_result->reciprocal.has_blockers)
                out << "Reciprocal mixing," << formatDb(phase_result->reciprocal.noise_dBm)
                    << ",dBm\n";
            else
                out << "Reciprocal mixing,no blockers,\n";
        }
    }
    out << "L(f) offset (Hz),L(f) (dBc/Hz)\n";
    if (phase_inputs) {
        for (const auto &point : phase_inputs->mask.points)
            out << csvField(formatFrequency(point.offset_Hz)) << ","
                << formatDb(point.level_dBcPerHz) << "\n";
    }
    out << "Blocker offset (Hz),Blocker level (dBm),L(f) (dBc/Hz),Noise (dBm)\n";
    if (phase_result && phase_result->valid && phase_result->reciprocal.has_blockers) {
        for (const auto &contribution : phase_result->reciprocal.contributions)
            out << csvField(formatFrequency(contribution.offset_Hz)) << ","
                << formatDb(contribution.level_dBm) << ","
                << formatDb(contribution.phase_noise_dBcPerHz) << ","
                << formatDb(contribution.noise_dBm) << "\n";
    }

    out << "\n# Flow\n";
    out << "Flow,Row,Verdict,Conditions,Metrics,Checks\n";
    if (inputs.flow) {
        const FlowResult &flow = *inputs.flow;
        for (std::size_t index = 0; index < flow.rows.size(); ++index) {
            const FlowRow &row = flow.rows[index];
            out << csvField(flow.name) << "," << (index + 1) << "," << csvField(rowVerdictText(row))
                << "," << csvField(conditionsText(row)) << "," << csvField(metricsText(row)) << ","
                << csvField(checksText(row)) << "\n";
        }
    }
    return out.str();
}

bool writeReport(const std::string &path, const Inputs &inputs, std::string &error) {
    error.clear();
    const std::filesystem::path html_path(path);
    std::filesystem::path csv_path = html_path;
    csv_path.replace_extension(".csv");
    // A save name that already ends in .csv would make the CSV path the HTML
    // path, truncating the report just written. Pick a distinct companion.
    std::string extension = html_path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (extension == ".csv") {
        csv_path = html_path.parent_path() / (html_path.stem().string() + "-report.csv");
    }

    auto manifest_path = html_path;
    manifest_path.replace_extension(".dependencies.json");
    const auto same_file = [](const auto &lhs, const auto &rhs) {
        std::error_code ec;
        return std::filesystem::equivalent(lhs, rhs, ec);
    };
    if (same_file(html_path, csv_path) ||
        (inputs.dependencies &&
         (same_file(manifest_path, html_path) || same_file(manifest_path, csv_path)))) {
        error = "Report outputs must be distinct files.";
        return false;
    }
    if (inputs.dependencies) {
        const auto root = std::filesystem::path(inputs.project_path).parent_path();
        for (const auto &file : inputs.dependencies->at("files")) {
            const auto name = file.at("path").get<std::string>();
            const auto dependency =
                file.at("out_of_root").get<bool>() ? std::filesystem::path(name) : root / name;
            for (const auto &output : {html_path, csv_path, manifest_path}) {
                if (same_file(dependency, output)) {
                    error = "Report output would overwrite a design dependency: " + output.string();
                    return false;
                }
            }
        }
    }

    {
        std::ofstream html(html_path, std::ios::binary | std::ios::trunc);
        if (!html) {
            error = "Could not open " + html_path.string() + " for writing.";
            return false;
        }
        html << renderHtml(inputs);
        if (!html.good()) {
            error = "Could not write " + html_path.string() + ".";
            return false;
        }
    }
    {
        std::ofstream csv(csv_path, std::ios::binary | std::ios::trunc);
        if (!csv) {
            error = "Could not open " + csv_path.string() + " for writing.";
            return false;
        }
        csv << renderCsv(inputs);
        if (!csv.good()) {
            error = "Could not write " + csv_path.string() + ".";
            return false;
        }
    }
    if (inputs.dependencies) {
        std::ofstream manifest(manifest_path, std::ios::binary | std::ios::trunc);
        manifest << inputs.dependencies->dump(2, ' ', false,
                                              nlohmann::json::error_handler_t::replace)
                 << '\n';
        manifest.close();
        if (!manifest) {
            error = "Could not write " + manifest_path.string() + ".";
            return false;
        }
    }
    return true;
}

} // namespace design_report
