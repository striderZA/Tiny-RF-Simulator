#include "flow_monte_carlo.h"

#include "flow_sample_math.h"

#include <cstdint>
#include <limits>
#include <string>

namespace {

std::uint64_t saturatingMultiply(std::uint64_t left, std::uint64_t right) {
    constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
    if (left == 0 || right == 0)
        return 0;
    if (left > kMax / right)
        return kMax;
    return left * right;
}

} // namespace

bool validateDistribution(const Distribution &distribution, std::string *error) {
    const auto fail = [&](const std::string &message) {
        if (error)
            *error = "distribution: " + message;
        return false;
    };
    switch (distribution.kind) {
    case DistributionKind::None:
        return fail("type is required");
    case DistributionKind::Uniform:
        if (!distribution.has_min || !distribution.has_max)
            return fail("a uniform distribution needs 'min' and 'max'");
        if (!finiteValue(distribution.min) || !finiteValue(distribution.max))
            return fail("'min' and 'max' must be finite");
        if (!(distribution.min < distribution.max))
            return fail("'min' must be below 'max'");
        return true;
    case DistributionKind::Gaussian:
    case DistributionKind::LogNormal:
        if (!finiteValue(distribution.mean) || !finiteValue(distribution.sigma))
            return fail("'mean' and 'sigma' must be finite");
        if (!(distribution.sigma > 0.0))
            return fail("'sigma' must be positive");
        if (distribution.has_min && !finiteValue(distribution.min))
            return fail("'min' must be finite");
        if (distribution.has_max && !finiteValue(distribution.max))
            return fail("'max' must be finite");
        if (distribution.has_min && distribution.has_max && distribution.min > distribution.max)
            return fail("'min' must not exceed 'max'");
        if (distribution.kind == DistributionKind::LogNormal) {
            if (distribution.has_min && !(distribution.min > 0.0))
                return fail("a log-normal 'min' must be positive");
            if (distribution.has_max && !(distribution.max > 0.0))
                return fail("a log-normal 'max' must be positive");
        }
        return true;
    }
    return fail("unknown type");
}

bool validateMonteCarlo(const FlowSpec &spec, std::string *error) {
    const auto fail = [&](const std::string &message) {
        if (error)
            *error = message;
        return false;
    };

    if (spec.monte_carlo.enabled) {
        if (spec.monte_carlo.samples == 0)
            return fail("monte_carlo.samples must be at least 1");
        if (spec.monte_carlo.samples > kMaxMonteCarloSamples)
            return fail("monte_carlo.samples must be at most " +
                        std::to_string(kMaxMonteCarloSamples));
    } else if (spec.monte_carlo.samples != 0) {
        return fail("monte_carlo.samples is set but monte_carlo is not enabled");
    }

    for (std::size_t index = 0; index < spec.conditions.size(); ++index) {
        const Condition &condition = spec.conditions[index];
        const std::string where = "conditions[" + std::to_string(index) + "]";
        if (condition.sampled()) {
            if (!condition.values.empty())
                return fail(where + " has both 'values' and a 'distribution'");
            if (!spec.monte_carlo.enabled)
                return fail(where + " uses a distribution but the flow has no 'monte_carlo'");
            std::string distribution_error;
            if (!validateDistribution(condition.distribution, &distribution_error))
                return fail(where + ": " + distribution_error);
        } else if (condition.values.empty()) {
            return fail(where + " needs 'values' or a 'distribution'");
        }
    }
    return true;
}

std::uint64_t flowRowCount(const FlowSpec &spec) {
    std::uint64_t explicit_rows = 1;
    for (const Condition &condition : spec.conditions) {
        if (condition.sampled())
            continue;
        explicit_rows =
            saturatingMultiply(explicit_rows, static_cast<std::uint64_t>(condition.values.size()));
    }

    bool has_distribution = false;
    for (const Condition &condition : spec.conditions)
        has_distribution = has_distribution || condition.sampled();
    if (has_distribution && !spec.monte_carlo.enabled)
        return 0;

    const std::uint64_t samples =
        spec.monte_carlo.enabled ? static_cast<std::uint64_t>(spec.monte_carlo.samples) : 1;
    return saturatingMultiply(explicit_rows, samples);
}
