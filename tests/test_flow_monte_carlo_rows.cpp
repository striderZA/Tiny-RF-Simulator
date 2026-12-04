#include "flow_monte_carlo.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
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
