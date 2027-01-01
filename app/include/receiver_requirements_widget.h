#pragma once

#include "receiver_requirements.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

class NodeGraphEngine;
class IMeasurementChainHost;
struct ReceiverPerformanceMeasurements;

struct ReceiverPathIdentity {
    std::uint64_t epoch;
    std::uint64_t revision;
    std::uint64_t library_revision;
    std::uint32_t mode;
    int point_a;
    int point_b;
    bool operator==(const ReceiverPathIdentity &) const = default;
};

struct ReceiverMeasurementContext {
    std::string point_a;
    std::string point_b;
    std::optional<double> sweep_start_Hz;
    std::optional<double> sweep_stop_Hz;
    std::size_t sweep_points = 0;
    std::string reason;
    bool supported_path = false;
    std::optional<ReceiverPathIdentity> path_identity;
};

struct ReceiverMeasurementSnapshot {
    ReceiverRequirementsEvaluation result;
    ReceiverMeasurementContext context;
};

inline std::string receiverMeasuredCoverage(const ReceiverRequirementsConfig &config) {
    std::string metrics;
    const auto append = [&](const char *name) {
        if (!metrics.empty())
            metrics += ", ";
        metrics += name;
    };
    if (config.gain)
        append("Gain");
    if (config.nf_max_dB)
        append("NF");
    if (config.output_power)
        append("Output power");
    if (config.iip3_min_dBm)
        append("IIP3");
    if (config.input_p1db_min_dBm)
        append("P1dB");
    if (config.snr)
        append("SNR");
    if (!config.oob_suppression.empty())
        append("OOB suppression");
    return metrics;
}

ReceiverMeasurementContext
receiverMeasurementContext(const NodeGraphEngine &graph, const IMeasurementChainHost &host,
                           int point_a, int point_b, const std::vector<double> &frequencies,
                           const ReceiverRequirementsConfig &config,
                           const ReceiverRequirementsEvaluation &result, bool in_progress);

enum class ReceiverRequirementStatusTone { Neutral, PassGreen, FailRed };

ReceiverRequirementStatusTone receiverRequirementStatusTone(ReceiverRequirementStatus status);

class ReceiverRequirementsWidget {
  public:
    // `records` marks the budgeted modes in the Mode combo, as the RF Budget combo does; nullptr
    // marks none.
    void draw(const char *title, bool *p_open, ReceiverRequirementsSet &set,
              const ReceiverRequirementsEvaluation &result,
              const RfBudgetEvaluation &budget = RfBudgetEvaluation{},
              const RfBudget *records = nullptr,
              const ReceiverMeasurementContext *measurement = nullptr,
              const ReceiverPerformanceMeasurements *performance = nullptr);

    std::function<void()> onChange;
    std::function<void()> onOpenNetworkAnalyzer;
    std::function<void(double, const char *)> onShowMeasuredFailure;
    std::string correspondenceText(const ReceiverMeasurementContext *measurement,
                                   const RfBudgetModeResult *budget, std::uint32_t mode) const;
    // The last Apply refusal; cleared when the draft changes.
    const std::string &error() const { return m_error; }
    // The budget prediction table's horizontal scroll range in the last draw(); 0 when the
    // table is not drawn or all its columns fit. Test seam, like RfBudgetWidget's rects.
    float budgetPredictionScrollMaxX() const { return m_budget_prediction_scroll_max_x; }
    // The measured result table's height in the last draw(), in pixels; 0 when the table is
    // not drawn. Test seam: a wrapped Limit or Observed cell makes the table taller.
    float measuredResultHeight() const { return m_measured_result_height; }
    // How far the widest Limit or Observed word overhangs its cell in the last draw(), in
    // pixels; 0 when every word fits. ImGui breaks lines only at spaces, so an overhanging
    // word is clipped whatever the wrap. Test seam.
    float measuredResultWordOverhang() const { return m_measured_word_overhang_px; }
    // The Mode combo's labels in the last draw(), in requirements order, and the preview it shows.
    // A label carries "(budgeted)" when the `records` passed to draw() hold a record for its mode.
    // Test seam, like the rects above.
    const std::vector<std::string> &modeLabels() const { return m_mode_labels; }
    const std::string &modePreview() const { return m_mode_preview; }

  private:
    // A frequency field is typed in MHz. `shown` is the text last written from the exact Hz value
    // `hz`; while the typed text still equals `shown`, the draft keeps `hz`, so an untouched field
    // never loses precision.
    struct HzText {
        std::array<char, 128> shown{};
        std::string hz;
    };
    struct OobRow {
        std::array<char, 128> offset{};
        HzText offset_hz;
        std::array<char, 128> min{};
        int anchor = 0;
    };

    void resetDraft(const ReceiverRequirementsSet &set);
    // Frequency fields are typed in MHz. setFrequency() writes an exact Hz value into the typed
    // text and its HzText; draftFrequency() returns the draft Hz text for the typed text.
    static void setFrequency(std::array<char, 128> &typed, HzText &text, double hz);
    static std::string draftFrequency(const std::array<char, 128> &typed, const HzText &text);
    void fillModeName(const ReceiverRequirementsSet &set);
    ReceiverRequirementsDraft makeDraft() const;
    // The Mode combo and the Add/Rename/Remove buttons stay in one BeginDisabled
    // scope while a draft is pending; the helpers keep that grouping in one place.
    void drawModeBar(ReceiverRequirementsSet &set, bool has_modes, std::size_t selected_index,
                     bool unapplied, const RfBudget *records);
    // The band and every optional limit as an aligned form: one row per metric, the enable
    // checkbox in a leader column, and columns measured from the font.
    void drawLimitsForm();
    void drawOobPoints();
    void drawApplyBar(ReceiverRequirementsSet &set);
    void drawCorrespondence(const ReceiverMeasurementContext *measurement,
                            const RfBudgetModeResult *budget, std::uint32_t mode);
    std::optional<ReceiverPathIdentity> m_confirmed_path;
    std::string m_confirmed_output;
    float m_budget_prediction_scroll_max_x = 0.0f;
    int m_budget_scroll_direction = 0;
    int m_budget_scroll_wait = 0;
    ReceiverRequirementsDraft m_baseline;
    ReceiverRequirementsDraft m_error_draft;
    std::array<std::array<char, 128>, 19> m_buffers{};
    std::array<char, 128> m_mode_name{};
    std::vector<OobRow> m_oob_rows;
    HzText m_band_start_hz;
    HzText m_band_stop_hz;
    HzText m_tone_spacing_hz;
    HzText m_snr_bandwidth_hz;
    float m_measured_result_height = 0.0f;
    float m_measured_word_overhang_px = 0.0f;
    std::vector<std::string> m_mode_labels;
    std::string m_mode_preview;
    ReceiverRequirementsSet m_snapshot;
    std::size_t m_name_selected = 0;
    bool m_gain_enabled = false;
    bool m_nf_enabled = false;
    bool m_output_power_enabled = false;
    bool m_iip3_enabled = false;
    bool m_p1db_enabled = false;
    bool m_snr_enabled = false;
    bool m_focus_mode_name = false;
    bool m_initialized = false;
    bool m_reveal_error = false;
    std::string m_error;
    std::string m_mode_error; // the last Add/Rename/Remove refusal, shown under the mode controls
    std::string m_notice;
    std::uint32_t m_remove_id = 0; // the mode the open Remove popup would delete
};
