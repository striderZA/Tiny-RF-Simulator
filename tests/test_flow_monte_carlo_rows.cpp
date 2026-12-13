#include "flow_monte_carlo.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

Condition gaussianCondition(double mean, double sigma) {
    Condition condition;
    condition.component = 100;
    condition.path = "gain_dB";
    condition.distribution.kind = DistributionKind::Gaussian;
    condition.distribution.mean = mean;
    condition.distribution.sigma = sigma;
    return condition;
}

} // namespace

TEST_CASE("monte carlo: latin hypercube fills every stratum once per dimension", "[monte_carlo]") {
    constexpr std::size_t kSamples = 100;
    FlowSpec spec;
    spec.monte_carlo = {true, kSamples, 11, MonteCarloSampling::LatinHypercube};
    Condition first;
    first.component = 100;
    first.path = "value";
    first.distribution.kind = DistributionKind::Uniform;
    first.distribution.has_min = true;
    first.distribution.min = 0.0;
    first.distribution.has_max = true;
    first.distribution.max = 1.0;
    Condition second = first;
    second.component = 101;
    second.distribution.kind = DistributionKind::Gaussian;
    second.distribution.mean = 0.0;
    second.distribution.sigma = 1.0;
    spec.conditions = {first, second};

    std::vector<FlowRowPlan> rows;
    std::string error;
    REQUIRE(
        buildFlowRows(spec, {ConditionSlotKind::Float, ConditionSlotKind::Float}, &rows, &error));
    REQUIRE(rows.size() == kSamples);

    std::vector<int> strata(kSamples, 0);
    for (const FlowRowPlan &row : rows) {
        const double value = row.values[0];
        REQUIRE((value >= 0.0 && value < 1.0));
        const auto stratum = static_cast<std::size_t>(value * static_cast<double>(kSamples));
        ++strata[stratum];
    }
    for (int count : strata)
        CHECK(count == 1);

    std::vector<FlowRowPlan> again;
    REQUIRE(
        buildFlowRows(spec, {ConditionSlotKind::Float, ConditionSlotKind::Float}, &again, &error));
    REQUIRE(rows.size() == again.size());
    for (std::size_t i = 0; i < rows.size(); ++i)
        CHECK(rows[i].values == again[i].values);
}

TEST_CASE("monte carlo: integer slots are rounded and unsigned slots clamp at zero",
          "[monte_carlo]") {
    FlowSpec spec;
    spec.monte_carlo = {true, 3, 5, MonteCarloSampling::Random};
    Condition signed_condition;
    signed_condition.component = 100;
    signed_condition.path = "count";
    signed_condition.distribution.kind = DistributionKind::Uniform;
    signed_condition.distribution.has_min = true;
    signed_condition.distribution.min = -1.4;
    signed_condition.distribution.has_max = true;
    signed_condition.distribution.max = 1.4;
    Condition unsigned_condition = signed_condition;
    unsigned_condition.component = 101;
    spec.conditions = {signed_condition, unsigned_condition};

    std::vector<FlowRowPlan> rows;
    std::string error;
    REQUIRE(buildFlowRows(spec, {ConditionSlotKind::Signed, ConditionSlotKind::Unsigned}, &rows,
                          &error));
    REQUIRE(rows.size() == 3);
    for (const FlowRowPlan &row : rows) {
        CHECK(row.values[0] == std::round(row.values[0]));
        CHECK(row.values[1] >= 0.0);
        CHECK(row.values[1] == std::round(row.values[1]));
    }
}

TEST_CASE("monte carlo: corner values multiply with samples", "[monte_carlo]") {
    FlowSpec spec;
    spec.monte_carlo = {true, 4, 1, MonteCarloSampling::Random};
    Condition corner;
    corner.component = 100;
    corner.path = "atten_dB";
    corner.values = {1.0, 2.0};
    spec.conditions = {corner, gaussianCondition(0.0, 1.0)};

    CHECK(flowRowCount(spec) == 8);
    std::vector<FlowRowPlan> rows;
    std::string error;
    REQUIRE(
        buildFlowRows(spec, {ConditionSlotKind::Float, ConditionSlotKind::Float}, &rows, &error));
    REQUIRE(rows.size() == 8);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        CHECK(rows[i].values[0] == (i < 4 ? 1.0 : 2.0));
        CHECK(rows[i].sample == i % 4);
    }
}

TEST_CASE("monte carlo: invalid distributions and missing monte_carlo are refused",
          "[monte_carlo]") {
    std::string error;
    Distribution uniform;
    uniform.kind = DistributionKind::Uniform;
    CHECK_FALSE(validateDistribution(uniform, &error));
    uniform.has_min = uniform.has_max = true;
    uniform.min = 2.0;
    uniform.max = 1.0;
    CHECK_FALSE(validateDistribution(uniform, &error));

    Distribution gaussian;
    gaussian.kind = DistributionKind::Gaussian;
    gaussian.mean = 0.0;
    gaussian.sigma = 0.0;
    CHECK_FALSE(validateDistribution(gaussian, &error));

    FlowSpec spec;
    spec.conditions.push_back(gaussianCondition(20.0, 2.0));
    CHECK_FALSE(validateMonteCarlo(spec, &error));
    CHECK(error.find("monte_carlo") != std::string::npos);

    spec.monte_carlo = {true, 0, 0, MonteCarloSampling::Random};
    CHECK_FALSE(validateMonteCarlo(spec, &error));

    spec.monte_carlo.samples = kMaxMonteCarloSamples + 1;
    CHECK_FALSE(validateMonteCarlo(spec, &error));

    spec.monte_carlo.samples = 10;
    spec.conditions[0].values = {1.0};
    CHECK_FALSE(validateMonteCarlo(spec, &error));

    std::vector<FlowRowPlan> rows;
    CHECK_FALSE(buildFlowRows(spec, {ConditionSlotKind::Float}, &rows, &error));

    FlowSpec corner_only;
    Condition corner;
    corner.component = 100;
    corner.path = "value";
    corner.values = {1.0};
    corner_only.conditions.push_back(corner);
    CHECK(validateMonteCarlo(corner_only, &error));
    CHECK(flowRowCount(corner_only) == 1);
}

namespace {

FlowSpec mixedSpec(MonteCarloSampling sampling, std::size_t samples) {
    FlowSpec spec;
    spec.monte_carlo = {true, samples, 2024, sampling};
    Condition corner;
    corner.component = 100;
    corner.path = "atten_dB";
    corner.values = {1.0, 2.0, 3.0};
    Condition uniform;
    uniform.component = 101;
    uniform.path = "count";
    uniform.distribution.kind = DistributionKind::Uniform;
    uniform.distribution.has_min = uniform.distribution.has_max = true;
    uniform.distribution.min = -2.4;
    uniform.distribution.max = 5.6;
    spec.conditions = {corner, gaussianCondition(10.0, 2.0), uniform};
    return spec;
}

const std::vector<ConditionSlotKind> kSlots = {ConditionSlotKind::Float, ConditionSlotKind::Float,
                                               ConditionSlotKind::Signed};

std::vector<FlowRowPlan> plannedRows(const FlowSpec &spec) {
    std::vector<FlowRowPlan> rows;
    std::string error;
    REQUIRE(buildFlowRows(spec, kSlots, &rows, &error));
    return rows;
}

void requireSameRows(const std::vector<FlowRowPlan> &actual,
                     const std::vector<FlowRowPlan> &expected) {
    REQUIRE(actual.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(actual[i].sample == expected[i].sample);
        CHECK(actual[i].values == expected[i].values);
    }
}

} // namespace

TEST_CASE("monte carlo planner: every step budget reproduces buildFlowRows", "[monte_carlo]") {
    const std::vector<FlowSpec> specs = {
        mixedSpec(MonteCarloSampling::LatinHypercube, 37),
        mixedSpec(MonteCarloSampling::Random, 23),
        mixedSpec(MonteCarloSampling::LatinHypercube, 1),
    };
    FlowSpec corner_only;
    Condition corner;
    corner.component = 100;
    corner.path = "value";
    corner.values = {1.0, 4.0};
    corner_only.conditions = {corner};
    const std::vector<FlowSpec> all = {specs[0], specs[1], specs[2], corner_only};

    for (const FlowSpec &spec : all) {
        const std::vector<ConditionSlotKind> slots(spec.conditions.size(),
                                                   ConditionSlotKind::Float);
        std::vector<FlowRowPlan> expected;
        std::string error;
        REQUIRE(buildFlowRows(spec, slots, &expected, &error));
        for (std::size_t budget : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7},
                                   std::size_t{64}, std::size_t{1} << 20}) {
            FlowRowPlanner planner(spec, slots);
            REQUIRE(planner.valid());
            while (!planner.done())
                planner.step(budget);
            CHECK(planner.completedUnits() == planner.totalUnits());
            requireSameRows(planner.takeRows(), expected);
        }
    }
}

TEST_CASE("monte carlo planner preserves seeded samples from the original sampler",
          "[monte_carlo]") {
    const std::vector<std::vector<double>> expected = {
        {10.303600796742604, 8.130355088176895, 10.915098818986204, 13.824006908951651,
         9.008337327180195},
        {7.603398087166918, 11.694980784823469, 12.29778177570873, 9.398536393435286,
         12.163431944307774}};
    const std::vector<std::vector<double>> integers = {{2, 4, 3, -1, -2}, {-1, 1, 0, 2, -1}};
    for (size_t mode = 0; mode < 2; ++mode) {
        FlowSpec spec = mixedSpec(
            mode == 0 ? MonteCarloSampling::LatinHypercube : MonteCarloSampling::Random, 5);
        spec.conditions.erase(spec.conditions.begin());
        const std::vector<ConditionSlotKind> slots = {ConditionSlotKind::Float,
                                                      ConditionSlotKind::Signed};
        for (size_t budget : {size_t{1}, size_t{7}, size_t{64}}) {
            FlowRowPlanner planner(spec, slots);
            REQUIRE(planner.valid());
            while (!planner.done())
                planner.step(budget);
            const auto rows = planner.takeRows();
            REQUIRE(rows.size() == 5);
            for (size_t i = 0; i < rows.size(); ++i) {
                CHECK(rows[i].sample == i);
                CHECK(rows[i].values[0] == Catch::Approx(expected[mode][i]).margin(1e-11));
                CHECK(rows[i].values[1] == integers[mode][i]);
            }
        }
    }
}

TEST_CASE("monte carlo planner: a zero budget does nothing and partial rows are a prefix",
          "[monte_carlo]") {
    const FlowSpec spec = mixedSpec(MonteCarloSampling::LatinHypercube, 20);
    const std::vector<FlowRowPlan> expected = plannedRows(spec);

    FlowRowPlanner planner(spec, kSlots);
    CHECK(planner.step(0) == 0);
    CHECK(planner.completedUnits() == 0);
    CHECK(planner.rows().empty());

    CHECK(planner.step(5) == 5);
    CHECK(planner.completedUnits() == 5);
    CHECK_FALSE(planner.done());

    while (planner.rows().size() < 4 && !planner.done())
        planner.step(3);
    REQUIRE(planner.rows().size() >= 4);
    REQUIRE_FALSE(planner.done());
    for (std::size_t i = 0; i < planner.rows().size(); ++i) {
        CHECK(planner.rows()[i].sample == expected[i].sample);
        CHECK(planner.rows()[i].values == expected[i].values);
    }
}

TEST_CASE("monte carlo planner: a past deadline does no work and abandoning cancels cleanly",
          "[monte_carlo]") {
    const FlowSpec spec = mixedSpec(MonteCarloSampling::Random, 15);
    const std::vector<FlowRowPlan> expected = plannedRows(spec);

    FlowRowPlanner expired(spec, kSlots);
    CHECK(expired.step(100, FlowRowPlanner::Clock::now() - std::chrono::seconds(1)) == 0);
    CHECK(expired.completedUnits() == 0);

    {
        FlowRowPlanner abandoned(spec, kSlots);
        abandoned.step(expired.totalUnits() / 2);
        CHECK_FALSE(abandoned.done());
    }

    FlowRowPlanner fresh(spec, kSlots);
    while (!fresh.done())
        fresh.step(4, FlowRowPlanner::Clock::now() + std::chrono::hours(1));
    requireSameRows(fresh.takeRows(), expected);
}

TEST_CASE("monte carlo planner: invalid specs are reported and produce no rows", "[monte_carlo]") {
    FlowSpec spec = mixedSpec(MonteCarloSampling::Random, 5);
    spec.monte_carlo.samples = 0;
    FlowRowPlanner planner(spec, kSlots);
    CHECK_FALSE(planner.valid());
    CHECK_FALSE(planner.error().empty());
    CHECK(planner.done());
    CHECK(planner.step(10) == 0);
    CHECK(planner.rows().empty());

    FlowRowPlanner mismatched(mixedSpec(MonteCarloSampling::Random, 5), {ConditionSlotKind::Float});
    CHECK_FALSE(mismatched.valid());
}
