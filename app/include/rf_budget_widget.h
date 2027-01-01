#pragma once

#include "receiver_requirements.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_budget_mismatch.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class ComponentLibrary;

// Table editor for the requirements-driven RF budget. It edits the model in place and reports
// every accepted change through onChange; a refused change leaves the model unchanged and writes
// one sentence to the widget's error line. Selections and modal drafts are session-only.
class RfBudgetWidget {
  public:
    void draw(const char *title, bool *p_open, RfBudget &budget,
              const ReceiverRequirementsSet &requirements, const ComponentLibrary &library,
              const RfBudgetEvaluation &evaluation);

    std::function<void()> onChange;  // a project edit was accepted
    std::function<void()> onRefresh; // recompute the evaluation

    // The last refusal shown under the toolbar; empty when there is none.
    const std::string &error() const { return m_error; }

    // Power budget is the existing requirements cascade. Mismatch is the separate 2-port
    // S-parameter cascade; it never feeds or reads the power-budget results.
    enum class AnalysisMode { PowerBudget, Mismatch };
    AnalysisMode analysisMode() const { return m_analysis_mode; }
    void setAnalysisMode(AnalysisMode mode) {
        if (m_analysis_mode != mode) {
            m_analysis_mode = mode;
            m_mismatch_dirty = true;
        }
    }
    // The last computed mismatch analysis of the selected mode/output path. Empty until the
    // mismatch mode draws a computable path. Test seam, like the rects below.
    const RfBudgetMismatchResult &mismatchAnalysis() const { return m_mismatch_result; }
    double mismatchSourceResistanceOhm() const { return m_mismatch_options.source_resistance_ohm; }
    double mismatchSourceReactanceOhm() const { return m_mismatch_options.source_reactance_ohm; }
    void setMismatchSourceImpedance(double resistance_ohm, double reactance_ohm) {
        m_mismatch_options.source_resistance_ohm = resistance_ohm;
        m_mismatch_options.source_reactance_ohm = reactance_ohm;
        m_mismatch_dirty = true;
    }

    // {x0, y0, x1, y1} of the last draw()'s interactive items. A headless frame has no
    // label-based item lookup without the ImGui Test Engine, so the widget tests press at
    // these rects to drive a real click (the TestFlowWidget::lastButtonRects() pattern).
    // A rect the last draw did not produce stays all-zero; `feed_unfed` is true when that
    // port's feed combo was drawn with an unfed warning preview.
    struct StageRects {
        float block[4] = {};
        float type_combo[4] = {};
        float source_combo[4] = {};
        float part_combo[4] = {};    // library source only
        float params_button[4] = {}; // idealized source only
        float feed_combo[2][4] = {};
        bool feed_unfed[2] = {};
        // The text drawn in the part combo (library source) and in each feed combo: the test
        // seam for elision, since a headless frame has no popup or label lookup.
        std::string part_preview;
        std::string feed_preview[2];
        float rename_button[4] = {};
        float remove_button[4] = {};
    };
    struct ItemRects {
        float add_stage[4] = {};
        float add_output[4] = {};
        float input_block[4] = {};
        float outputs_block[4] = {};
        float chain_scroll_max_x = 0.0f;
        // The verdict strip's horizontal scroll range; 0 when all seven pills fit.
        float verdict_scroll_max_x = 0.0f;
        // The failing-limit lines drawn under the verdict strip for the selected output.
        int verdict_failure_lines = 0;
        std::vector<std::array<float, 4>> failure_jumps;
        int detail_point = -1;
        float detail_slider[4] = {};
        std::string point_metric_guidance;
        std::string crossing_stage;
        float cascade_mode_combo[4] = {};
        float cascade_output_combo[4] = {};
        std::string cascade_output;
        std::string cascade_context_notice;
        float override_add[4] = {};
        float add_blocker[4] = {};
        float override_value[4] = {};
        float override_remove[4] = {};
        float analysis_mode_combo[4] = {};
        float mismatch_source_r[4] = {};
        float mismatch_source_x[4] = {};
        int mismatch_point = -1;
        bool sweep_stacked = false;
        // Screen y of the worst-case-over-band table's top and bottom edges, and of the sweep
        // section's top and bottom. The table sits above the sweep, so its bottom is at or above
        // it.
        float band_summary_top_y = 0.0f;
        float band_summary_bottom_y = 0.0f;
        float sweep_top_y = 0.0f;
        float sweep_bottom_y = 0.0f;
        // The Remove stage popup's Keep and Remove buttons while it is open; zero otherwise.
        // Test seam, like the rects above.
        float stage_remove_keep[4] = {};
        float stage_remove_confirm[4] = {};
        float stage_type_cancel[4] = {};
        float stage_type_confirm[4] = {};
        // The Add point buttons of the Params modal's array tables, in editable array order.
        std::vector<std::array<float, 4>> param_array_add;
        std::vector<std::string> stage_type_losses;
        std::vector<StageRects> stages;
    };
    const ItemRects &lastItemRects() const { return m_item_rects; }
    // The Mode overrides combo's labels in the last draw(), in requirements order. A label carries
    // "(budgeted)" when the budget holds a record for its mode. Test seam, like the rects above.
    const std::vector<std::string> &overrideModeLabels() const { return m_override_mode_labels; }
    // The cascade's conditions line in the last draw(): the mode's input level and SNR bandwidth.
    // Empty when the last draw showed no cascade. Test seam, like the rects above.
    const std::string &cascadeConditions() const { return m_cascade_conditions; }

  private:
    enum class Modal { None, RenameStage, StageParams, RenameOutput, RemoveStage, ChangeType };

    void drawToolbar(RfBudget &budget);
    void drawStatus(RfBudget &budget, const RfBudgetEvaluation &evaluation);
    // The horizontal strip follows table order, not wiring order; each feed combo names its source.
    // The strip scrolls horizontally when the dock is narrower than its blocks.
    void drawSignalChain(RfBudget &budget, const ReceiverRequirementsSet &requirements,
                         const ComponentLibrary &library);
    void drawStageBlock(RfBudget &budget, const ReceiverRequirementsSet &requirements,
                        const ComponentLibrary &library, std::size_t index);
    void drawOutputsBlock(RfBudget &budget);
    void drawOverrides(RfBudget &budget, const ReceiverRequirementsSet &requirements);
    void drawBlockers(RfBudget &budget);
    void drawCascade(const RfBudget &budget, const ReceiverRequirementsSet &requirements,
                     const RfBudgetEvaluation &evaluation);
    void drawMismatchAnalysis(const RfBudget &budget, const ReceiverRequirementsSet &requirements,
                              const ComponentLibrary &library,
                              const RfBudgetEvaluation &evaluation);
    void drawBandSummary(const RfBudgetCascade &cascade, const RfBudgetEvaluation &evaluation,
                         double band_start_Hz, double band_stop_Hz, float height);
    void drawPointDetail(const RfBudgetCascade &cascade, const RfBudgetEvaluation &evaluation,
                         const ReceiverRequirementsConfig *config);
    void drawModals(RfBudget &budget);
    void drawSeriesPlot(const char *label, const char *y_label,
                        const std::vector<double> &frequencies, const RfBudgetSeries &series,
                        std::optional<double> low_limit, std::optional<double> high_limit,
                        double band_start_Hz, double band_stop_Hz, float height) const;

    void markChanged();
    void openRenameStage(std::size_t index, const RfBudget &budget);
    void openRenameOutput(std::size_t index, const RfBudget &budget);

    Modal m_modal = Modal::None;
    std::size_t m_modal_stage = 0;
    std::size_t m_modal_output = 0;
    // The stage the open Remove stage popup would delete, matched by name when confirmed so a
    // chain changed meanwhile never removes a different stage.
    std::string m_remove_stage_name;
    // Set by the stage's Remove button; drawModals opens the popup later in the same frame.
    bool m_remove_stage_open_request = false;
    std::optional<RfBudget> m_type_budget;
    std::string m_type_stage_name;
    std::string m_type_target;
    std::vector<std::string> m_type_losses;
    bool m_type_open_request = false;
    std::array<char, 96> m_name_buffer{};
    std::string m_error;
    ItemRects m_item_rects;

    bool m_initialized = false;
    std::size_t m_last_requirements_selected = 0;
    std::size_t m_override_mode = 0;
    std::vector<std::string> m_override_mode_labels;
    std::size_t m_override_stage = 0;
    std::size_t m_override_key = 0;
    std::size_t m_cascade_mode = 0;
    std::size_t m_cascade_output = 0;
    std::string m_context_output;
    std::optional<double> m_context_frequency;
    std::string m_context_notice;
    std::string m_frequency_notice;
    bool m_restore_context = false;
    int m_cascade_point = 0;
    int m_stage_metric = 0;
    std::optional<RfBudgetFailure> m_jump_failure;
    std::uint32_t m_jump_mode = 0;
    std::string m_jump_output;
    int m_jump_point = -1;
    std::string m_cascade_conditions;
    AnalysisMode m_analysis_mode = AnalysisMode::PowerBudget;
    RfBudgetMismatchResult m_mismatch_result;
    RfBudgetMismatchOptions m_mismatch_options;
    std::uint64_t m_mismatch_signature = 0;
    bool m_mismatch_dirty = true;
    int m_mismatch_point = 0;
    std::string m_mismatch_output_key;
};
