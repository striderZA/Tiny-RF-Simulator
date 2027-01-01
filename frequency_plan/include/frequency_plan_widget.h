#pragma once

#include "frequency_plan.h"
#include "phase_noise_mixing.h"

#include <functional>
#include <string>
#include <vector>

// Utility Space panel for frequency planning: edit one or two conversions and read the wanted,
// image, half-IF, and general m*LO +/- n*RF responses. The panel is view state only; it never
// touches the project, the circuit, or the simulation engines.
class FrequencyPlanWidget {
  public:
    struct Inputs {
        double rf_start_Hz = 1.5e9;
        double rf_stop_Hz = 2.5e9;
        double lo_Hz = 2.0e9;
        frequency_plan::ConversionSide side = frequency_plan::ConversionSide::LowSide;
        double if_center_Hz = 400e6;
        double if_bandwidth_Hz = 10e6;
        int max_order = 5;
        bool two_conversions = false;
        double lo2_Hz = 300e6;
        frequency_plan::ConversionSide side2 = frequency_plan::ConversionSide::LowSide;
        double if2_center_Hz = 100e6;
        double if2_bandwidth_Hz = 10e6;
        // Candidate-search sweep: LO from start to stop in step, IF centre from start to stop
        // in step, bounded by the number of grid points visited. The RF band, side, IF
        // bandwidth, and order limit come from the planner fields above.
        double search_lo_start_Hz = 1.0e9;
        double search_lo_stop_Hz = 2.0e9;
        double search_lo_step_Hz = 10.0e6;
        double search_if_center_start_Hz = 400e6;
        double search_if_center_stop_Hz = 400e6;
        double search_if_center_step_Hz = 10.0e6;
        int search_max_evaluations = 500;
        // The phase-noise section's mask, blockers, and offset bands. The panel drives its
        // carrier from the LO and its reciprocal-mixing bandwidth from the IF bandwidth.
        phase_noise::PhaseNoiseInputs phase_noise = phase_noise::defaultPhaseNoiseInputs();
    };

    FrequencyPlanWidget() = default;

    Inputs &inputs() { return m_inputs; }
    const Inputs &inputs() const { return m_inputs; }

    // Invoked when a user edit (or applying a search candidate) changes inputs(). The app
    // marks the project dirty and records undo; recompute() never calls it.
    std::function<void()> onChange;

    // Draws the panel. `export_dialog` is invoked by the Export CSV button; an empty callback
    // hides the button. The app owns the native dialog and calls exportCsv() with the path.
    void draw(const char *title, bool *open = nullptr,
              const std::function<void()> &export_dialog = {});

    // Writes the table the panel currently shows: the chain table in two-conversion mode,
    // otherwise the single-conversion response table.
    bool exportCsv(const std::string &path);

    // Runs the bounded candidate search over the current Inputs and stores the result.
    // Returns searchResult().valid. The Search candidates button calls this.
    bool runSearch();
    // Applies candidate |index| of the last search to the first conversion and calls onChange.
    bool applySearchCandidate(std::size_t index);

    // Test seams: the analyses produced by the last draw() and the last search result.
    const frequency_plan::ConversionAnalysis &analysis() const { return m_analysis; }
    const frequency_plan::ChainAnalysis &chainAnalysis() const { return m_chain_analysis; }
    const phase_noise::PhaseNoiseResult &phaseNoiseResult() const { return m_phase_noise_result; }
    const frequency_plan::SearchResult &searchResult() const { return m_search_result; }

  private:
    frequency_plan::ConversionPlan firstConversion() const;
    frequency_plan::ConversionPlan secondConversion() const;
    frequency_plan::SearchOptions searchOptions() const;
    void recompute();
    void notifyChanged();
    void drawSearchSection();
    void drawPhaseNoiseSection();

    Inputs m_inputs;
    frequency_plan::ConversionAnalysis m_analysis;
    frequency_plan::ChainAnalysis m_chain_analysis;
    phase_noise::PhaseNoiseResult m_phase_noise_result;
    frequency_plan::SearchResult m_search_result;
    frequency_plan::SearchOptions m_searched_options;
    bool m_search_attempted = false;
};
