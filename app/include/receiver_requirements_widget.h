#pragma once

#include "receiver_requirements.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

enum class ReceiverRequirementStatusTone { Neutral, PassGreen, FailRed };

ReceiverRequirementStatusTone receiverRequirementStatusTone(ReceiverRequirementStatus status);

class ReceiverRequirementsWidget {
  public:
    // `records` marks the budgeted modes in the Mode combo, as the RF Budget combo does; nullptr
    // marks none.
    void draw(const char *title, bool *p_open, ReceiverRequirementsSet &set,
              const ReceiverRequirementsEvaluation &result,
              const RfBudgetEvaluation &budget = RfBudgetEvaluation{},
              const RfBudget *records = nullptr);

    std::function<void()> onChange;
    // The last Apply refusal, shown next to the Apply button; empty when there is none.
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
    struct OobRow {
        std::array<char, 128> offset{};
        std::array<char, 128> min{};
        int anchor = 0;
    };

    void resetDraft(const ReceiverRequirementsSet &set);
    void fillModeName(const ReceiverRequirementsSet &set);
    ReceiverRequirementsDraft makeDraft() const;
    // The Mode combo and the Add/Rename/Remove buttons stay in one BeginDisabled
    // scope while a draft is pending; the helpers keep that grouping in one place.
    void drawModeBar(ReceiverRequirementsSet &set, bool has_modes, std::size_t selected_index,
                     bool unapplied, const RfBudget *records);
    // The band and every optional limit, one flowing row per metric with the
    // enable checkbox as the row leader.
    void drawLimitsForm();
    void drawOobPoints();
    void drawApplyBar(ReceiverRequirementsSet &set);
    float m_budget_prediction_scroll_max_x = 0.0f;
    ReceiverRequirementsDraft m_baseline;
    std::array<std::array<char, 128>, 15> m_buffers{};
    std::array<char, 128> m_mode_name{};
    std::vector<OobRow> m_oob_rows;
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
    bool m_snr_enabled = false;
    bool m_initialized = false;
    std::string m_error;      // the last Apply refusal, shown next to Apply
    std::string m_mode_error; // the last Add/Rename/Remove refusal, shown under the mode controls
    std::string m_notice;
    std::uint32_t m_remove_id = 0; // the mode the open Remove popup would delete
};
