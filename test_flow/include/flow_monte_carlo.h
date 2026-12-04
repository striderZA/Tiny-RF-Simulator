#pragma once

#include "flow_params.h"
#include "flow_types.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Monte Carlo support for Test Flow: distribution validation, a deterministic
// sampler, and the expansion of a FlowSpec into the exact condition values of
// every row. The sampler is UI-free and does not use std:: distributions, so a
// seed produces the same values on every platform and every run.

// The most samples one flow may request. The GUI's synchronous row cap is
// kMaxRunRows (10000) and the agent's request cap is smaller.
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
