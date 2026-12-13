#include "flow_monte_carlo.h"

#include "flow_sample_math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

// Units between clock reads when a deadline is given. Keeps the clock cost
// bounded while a single unit stays O(1).
constexpr std::size_t kClockStride = 32;

} // namespace

double normalizeConditionSample(double value, ConditionSlotKind kind) {
    if (!std::isfinite(value))
        return value;
    switch (kind) {
    case ConditionSlotKind::Float:
        return value;
    case ConditionSlotKind::Signed:
        return std::clamp(std::round(value), -9.0e18, 9.0e18);
    case ConditionSlotKind::Unsigned:
        return std::clamp(std::round(value), 0.0, 1.8e19);
    }
    return value;
}

FlowRowPlanner::FlowRowPlanner(const FlowSpec &spec,
                               const std::vector<ConditionSlotKind> &slot_kinds)
    : spec_(spec), slot_kinds_(slot_kinds) {
    if (slot_kinds_.size() != spec_.conditions.size()) {
        error_ = "one slot kind is required per condition";
        return;
    }
    if (!validateMonteCarlo(spec_, &error_))
        return;

    sample_count_ =
        spec_.monte_carlo.enabled ? spec_.monte_carlo.samples : static_cast<std::size_t>(1);
    if (sample_count_ == 0) {
        error_ = "monte_carlo.samples must be at least 1";
        return;
    }
    valid_ = true;

    for (std::size_t index = 0; index < spec_.conditions.size(); ++index) {
        if (spec_.conditions[index].sampled())
            sampled_indices_.push_back(index);
        else
            explicit_indices_.push_back(index);
    }
    dimensions_ = sampled_indices_.size();
    latin_hypercube_ = spec_.monte_carlo.sampling == MonteCarloSampling::LatinHypercube;
    counter_.assign(explicit_indices_.size(), 0);

    // Latin hypercube: n init units plus n-1 swaps per dimension; every dimension
    // then samples n cells. Each emitted row is one unit.
    constexpr std::uint64_t kSaturated = std::numeric_limits<std::uint64_t>::max();
    const std::uint64_t n = sample_count_;
    const std::uint64_t permute_units = latin_hypercube_ ? 2 * n - 1 : 0;
    const std::uint64_t dimension_units = permute_units * dimensions_ + n * dimensions_;
    const std::uint64_t row_units = flowRowCount(spec_);
    total_units_ = dimension_units + row_units;
    if (total_units_ < dimension_units)
        total_units_ = kSaturated;

    stage_ = dimensions_ == 0 ? Stage::Emit : (latin_hypercube_ ? Stage::Permute : Stage::Sample);
}

std::size_t FlowRowPlanner::step(std::size_t max_units) {
    std::size_t performed = 0;
    while (performed < max_units && stage_ != Stage::Done) {
        advanceOne();
        ++performed;
        ++completed_units_;
    }
    return performed;
}

std::size_t FlowRowPlanner::step(std::size_t max_units, Clock::time_point deadline) {
    std::size_t performed = 0;
    while (performed < max_units && stage_ != Stage::Done) {
        if (performed % kClockStride == 0 && Clock::now() >= deadline)
            break;
        advanceOne();
        ++performed;
        ++completed_units_;
    }
    return performed;
}

void FlowRowPlanner::advanceOne() {
    switch (stage_) {
    case Stage::Permute: {
        if (!strata_ready_) {
            // Init: strata[i] = i, one position per unit. Storage grows by push_back.
            if (cursor_ == 0) {
                strata_.clear();
                strata_.reserve(sample_count_);
            }
            strata_.push_back(cursor_);
            if (++cursor_ < sample_count_)
                return;
            strata_ready_ = true;
            remaining_ = sample_count_;
            permutation_state_ = deriveSeed(spec_.monte_carlo.seed, dimension_, 0);
        } else {
            // Shuffle: Fisher-Yates from the top, one swap per unit.
            SplitMix64 permutation(permutation_state_);
            const std::size_t other = permutation.bounded(remaining_);
            std::swap(strata_[remaining_ - 1], strata_[other]);
            permutation_state_ = permutation.state;
            --remaining_;
        }
        if (remaining_ <= 1) {
            stage_ = Stage::Sample;
            cursor_ = 0;
        }
        break;
    }
    case Stage::Sample: {
        if (cursor_ == 0 && dimension_ == 0)
            sampled_values_.reserve(sample_count_ * dimensions_);
        const std::size_t sample = cursor_;
        const std::size_t condition = sampled_indices_[dimension_];
        const Distribution &distribution = spec_.conditions[condition].distribution;
        double u = 0.0;
        if (latin_hypercube_) {
            SplitMix64 jitter(deriveSeed(spec_.monte_carlo.seed, dimension_, sample + 1));
            u = (static_cast<double>(strata_[sample]) + jitter.uniform()) /
                static_cast<double>(sample_count_);
        } else {
            SplitMix64 rng(deriveSeed(spec_.monte_carlo.seed, dimension_, sample));
            u = rng.uniform();
        }
        const double value = sampleDistributionValue(distribution, u);
        sampled_values_.push_back(normalizeConditionSample(value, slot_kinds_[condition]));
        if (++cursor_ == sample_count_)
            finishDimension();
        break;
    }
    case Stage::Emit:
        emitOne();
        break;
    case Stage::Done:
        break;
    }
}

void FlowRowPlanner::finishDimension() {
    ++dimension_;
    cursor_ = 0;
    strata_ready_ = false;
    if (dimension_ == dimensions_)
        stage_ = Stage::Emit;
    else
        stage_ = latin_hypercube_ ? Stage::Permute : Stage::Sample;
}

void FlowRowPlanner::emitOne() {
    // Corners of the non-sampled conditions form the outer loop; every corner runs
    // all samples. A flow with no sampled conditions repeats its corner per sample.
    if (!corner_ready_) {
        corner_base_.assign(spec_.conditions.size(), 0.0);
        for (std::size_t position = 0; position < explicit_indices_.size(); ++position) {
            const std::size_t index = explicit_indices_[position];
            corner_base_[index] = spec_.conditions[index].values[counter_[position]];
        }
        corner_ready_ = true;
        emit_sample_ = 0;
    }

    FlowRowPlan row;
    row.sample = static_cast<std::uint32_t>(emit_sample_);
    row.values = corner_base_;
    for (std::size_t dimension = 0; dimension < dimensions_; ++dimension)
        row.values[sampled_indices_[dimension]] =
            sampled_values_[dimension * sample_count_ + emit_sample_];
    rows_.push_back(std::move(row));

    if (++emit_sample_ < sample_count_)
        return;
    corner_ready_ = false;
    if (explicit_indices_.empty()) {
        stage_ = Stage::Done;
        return;
    }
    for (std::size_t position = explicit_indices_.size(); position > 0;) {
        --position;
        ++counter_[position];
        if (counter_[position] < spec_.conditions[explicit_indices_[position]].values.size())
            return;
        counter_[position] = 0;
    }
    stage_ = Stage::Done;
}

bool buildFlowRows(const FlowSpec &spec, const std::vector<ConditionSlotKind> &slot_kinds,
                   std::vector<FlowRowPlan> *rows, std::string *error) {
    FlowRowPlanner planner(spec, slot_kinds);
    if (!planner.valid()) {
        if (error)
            *error = planner.error();
        return false;
    }
    planner.step(std::numeric_limits<std::size_t>::max());
    *rows = planner.takeRows();
    return true;
}
