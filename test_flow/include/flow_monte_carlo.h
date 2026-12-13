#pragma once

#include "flow_params.h"
#include "flow_types.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// Monte Carlo support for Test Flow: distribution validation, a deterministic
// sampler, and the expansion of a FlowSpec into the exact condition values of
// every row. The sampler is UI-free and does not use std:: distributions, so a
// seed produces the same values on every platform and every run.

// The most samples one flow may request. The GUI row cap is kMaxRunRows
// (10000) and the agent's request cap is smaller.
inline constexpr std::size_t kMaxMonteCarloSamples = 10000;

// Checks one distribution's shape and bounds. Returns false and sets `error`
// (when non-null) with the same wording the loader and pre-flight report.
bool validateDistribution(const Distribution &distribution, std::string *error);

// True when `spec` is structurally valid as a Monte Carlo flow: a `monte_carlo`
// section is required by every sampled condition, samples are in range, and a
// condition carries exactly one of values or a distribution. Corner-only flows
// are valid too. `error` receives the first problem.
bool validateMonteCarlo(const FlowSpec &spec, std::string *error);

// One row's condition values, in FlowSpec::conditions order. `sample` is the
// Monte Carlo sample index (0 for a corner-only flow).
struct FlowRowPlan {
    std::uint32_t sample = 0;
    std::vector<double> values;
};

// Total rows a flow produces, saturating rather than wrapping: the product of
// every corner condition's value count, multiplied by the sample count when
// Monte Carlo is enabled. A flow with no conditions produces one row per sample.
std::uint64_t flowRowCount(const FlowSpec &spec);

// Expands `spec` into every row's values. `slot_kinds` must have one entry per
// condition and is used to round a sampled value into an integer or unsigned
// slot, which applyConditionValue() requires. Deterministic: the same spec and
// seed produce identical rows. Returns false and sets `error` when the spec is
// not a valid Monte Carlo flow or a row cannot be produced.
bool buildFlowRows(const FlowSpec &spec, const std::vector<ConditionSlotKind> &slot_kinds,
                   std::vector<FlowRowPlan> *rows, std::string *error);

// Rounds a sampled value into a slot's value rules: integer slots get the
// nearest integer (away from zero on a tie), unsigned slots additionally clamp
// at zero. Float slots are returned unchanged.
double normalizeConditionSample(double value, ConditionSlotKind kind);

// The inverse standard-normal CDF for 0 < p < 1 (Acklam's approximation).
// Exposed for the sampler's tests.
double inverseNormalCdf(double p);

// Resumable form of buildFlowRows(). The constructor validates the spec, keeps
// its own copy, and does O(conditions) work only: it allocates no per-sample or
// per-row storage and builds no permutation. Each unit of work is bounded:
//   - a Latin hypercube init (one stratum) or shuffle swap,
//   - one sampled cell,
//   - one emitted row.
// Buffers grow incrementally (no zero-fill of sample_count * dimensions).
// step() performs up to a unit budget and optionally stops at a steady_clock
// deadline. Output (row order and values) is identical to buildFlowRows().
// Partial progress is visible through rows(); abandoning a planner is
// cancellation and leaves no other state behind.
class FlowRowPlanner {
  public:
    using Clock = std::chrono::steady_clock;

    FlowRowPlanner(const FlowSpec &spec, const std::vector<ConditionSlotKind> &slot_kinds);

    // False when the spec or slot kinds are invalid; error() then explains why.
    // An invalid planner is already done() and produces no rows.
    bool valid() const { return valid_; }
    const std::string &error() const { return error_; }

    // Performs up to `max_units` units and returns how many were performed.
    // Zero does nothing. The deadline overload also stops once the clock passes
    // `deadline`, checked every few units; a deadline already past does no work.
    std::size_t step(std::size_t max_units);
    std::size_t step(std::size_t max_units, Clock::time_point deadline);

    bool done() const { return stage_ == Stage::Done; }

    // Units the whole plan needs, and units performed so far. Totals saturate.
    std::uint64_t totalUnits() const { return total_units_; }
    std::uint64_t completedUnits() const { return completed_units_; }

    // Rows emitted so far, in final order. Valid to read at any step.
    const std::vector<FlowRowPlan> &rows() const { return rows_; }
    std::vector<FlowRowPlan> takeRows() { return std::move(rows_); }

  private:
    enum class Stage { Permute, Sample, Emit, Done };

    void advanceOne();
    void finishDimension();
    void emitOne();

    FlowSpec spec_;
    std::vector<ConditionSlotKind> slot_kinds_;
    bool valid_ = false;
    std::string error_;

    std::vector<std::size_t> sampled_indices_;
    std::vector<std::size_t> explicit_indices_;
    std::size_t sample_count_ = 0;
    std::size_t dimensions_ = 0;
    bool latin_hypercube_ = false;

    // Dimension-major: sampled_values_[dimension * sample_count_ + sample]. Filled
    // in order by push_back, so it never zero-fills and grows one cell per unit.
    std::vector<double> sampled_values_;

    Stage stage_ = Stage::Done;
    std::size_t dimension_ = 0;
    std::size_t cursor_ = 0;    // init or sample position within the dimension
    std::size_t remaining_ = 0; // Fisher-Yates positions left to shuffle
    bool strata_ready_ = false;
    std::vector<std::size_t> strata_;
    std::uint64_t permutation_state_ = 0;

    std::vector<std::size_t> counter_; // corner position per explicit condition
    std::vector<double> corner_base_;
    bool corner_ready_ = false;
    std::size_t emit_sample_ = 0;
    std::vector<FlowRowPlan> rows_;

    std::uint64_t total_units_ = 0;
    std::uint64_t completed_units_ = 0;
};
