#include "flow_monte_carlo.h"

#include "flow_sample_math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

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

bool buildFlowRows(const FlowSpec &spec, const std::vector<ConditionSlotKind> &slot_kinds,
                   std::vector<FlowRowPlan> *rows, std::string *error) {
    if (slot_kinds.size() != spec.conditions.size()) {
        if (error)
            *error = "one slot kind is required per condition";
        return false;
    }
    if (!validateMonteCarlo(spec, error))
        return false;

    const bool monte_carlo = spec.monte_carlo.enabled;
    const std::size_t sample_count =
        monte_carlo ? spec.monte_carlo.samples : static_cast<std::size_t>(1);
    if (sample_count == 0) {
        if (error)
            *error = "monte_carlo.samples must be at least 1";
        return false;
    }

    std::vector<std::size_t> sampled_indices;
    std::vector<const Distribution *> distributions;
    for (std::size_t index = 0; index < spec.conditions.size(); ++index) {
        if (!spec.conditions[index].sampled())
            continue;
        sampled_indices.push_back(index);
        distributions.push_back(&spec.conditions[index].distribution);
    }
    const std::size_t dimensions = sampled_indices.size();

    // One sampled value per (sample, dimension). Latin hypercube assigns each
    // dimension a permutation of the strata, so every stratum is used once;
    // random sampling draws an independent uniform per cell.
    std::vector<double> sampled_values(sample_count * dimensions, 0.0);
    for (std::size_t dimension = 0; dimension < dimensions; ++dimension) {
        const Distribution &distribution = *distributions[dimension];
        if (spec.monte_carlo.sampling == MonteCarloSampling::LatinHypercube) {
            std::vector<std::size_t> strata(sample_count);
            for (std::size_t i = 0; i < sample_count; ++i)
                strata[i] = i;
            SplitMix64 permutation(deriveSeed(spec.monte_carlo.seed, dimension, 0));
            for (std::size_t i = sample_count; i > 1; --i) {
                const std::size_t other = permutation.bounded(i);
                std::swap(strata[i - 1], strata[other]);
            }
            for (std::size_t sample = 0; sample < sample_count; ++sample) {
                SplitMix64 jitter(deriveSeed(spec.monte_carlo.seed, dimension, sample + 1));
                const double u = (static_cast<double>(strata[sample]) + jitter.uniform()) /
                                 static_cast<double>(sample_count);
                const double value = sampleDistributionValue(distribution, u);
                sampled_values[sample * dimensions + dimension] =
                    normalizeConditionSample(value, slot_kinds[sampled_indices[dimension]]);
            }
        } else {
            for (std::size_t sample = 0; sample < sample_count; ++sample) {
                SplitMix64 rng(deriveSeed(spec.monte_carlo.seed, dimension, sample));
                const double value = sampleDistributionValue(distribution, rng.uniform());
                sampled_values[sample * dimensions + dimension] =
                    normalizeConditionSample(value, slot_kinds[sampled_indices[dimension]]);
            }
        }
    }

    // The corners of the non-sampled conditions are the outer loop; every corner
    // runs all Monte Carlo samples. A flow with no sampled conditions and Monte
    // Carlo enabled repeats its corner rows once per sample, which keeps the row
    // count honest instead of silently ignoring the sample count.
    std::vector<std::size_t> explicit_indices;
    for (std::size_t index = 0; index < spec.conditions.size(); ++index) {
        if (!spec.conditions[index].sampled())
            explicit_indices.push_back(index);
    }

    std::vector<std::size_t> counter(explicit_indices.size(), 0);
    rows->clear();
    while (true) {
        std::vector<double> base(spec.conditions.size(), 0.0);
        for (std::size_t position = 0; position < explicit_indices.size(); ++position) {
            const std::size_t condition_index = explicit_indices[position];
            base[condition_index] = spec.conditions[condition_index].values[counter[position]];
        }

        for (std::size_t sample = 0; sample < sample_count; ++sample) {
            FlowRowPlan row;
            row.sample = static_cast<std::uint32_t>(sample);
            row.values = base;
            for (std::size_t dimension = 0; dimension < dimensions; ++dimension) {
                row.values[sampled_indices[dimension]] =
                    sampled_values[sample * dimensions + dimension];
            }
            rows->push_back(std::move(row));
        }

        if (explicit_indices.empty())
            break;

        bool wrapped = false;
        for (std::size_t position = explicit_indices.size(); position > 0;) {
            --position;
            ++counter[position];
            if (counter[position] < spec.conditions[explicit_indices[position]].values.size())
                break;
            counter[position] = 0;
            if (position == 0)
                wrapped = true;
        }
        if (wrapped)
            break;
    }

    return true;
}
