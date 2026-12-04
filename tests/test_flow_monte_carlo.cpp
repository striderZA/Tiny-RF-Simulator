#include "flow_monte_carlo.h"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

Condition gaussianCondition(double mean, double sigma, bool clamp = false, double min = 0.0,
                            double max = 0.0) {
    Condition condition;
    condition.component = 100;
    condition.path = "gain_dB";
    condition.distribution.kind = DistributionKind::Gaussian;
    condition.distribution.mean = mean;
    condition.distribution.sigma = sigma;
    condition.distribution.has_min = clamp;
    condition.distribution.min = min;
    condition.distribution.has_max = clamp;
    condition.distribution.max = max;
    return condition;
}

FlowSpec monteCarloFlow(double mean, double sigma, std::size_t samples, std::uint64_t seed,
                        MonteCarloSampling sampling = MonteCarloSampling::Random) {
    FlowSpec spec;
    spec.monte_carlo = {true, samples, seed, sampling};
    spec.conditions.push_back(gaussianCondition(mean, sigma));
    return spec;
}

std::vector<double> valuesOf(const std::vector<FlowRowPlan> &rows) {
    std::vector<double> values;
    values.reserve(rows.size());
    for (const FlowRowPlan &row : rows)
        values.push_back(row.values.at(0));
    return values;
}

double meanOf(const std::vector<double> &values) {
    double total = 0.0;
    for (double value : values)
        total += value;
    return total / static_cast<double>(values.size());
}

double sampleSdOf(const std::vector<double> &values, double mean) {
    double total = 0.0;
    for (double value : values)
        total += (value - mean) * (value - mean);
    return std::sqrt(total / static_cast<double>(values.size() - 1));
}

} // namespace

TEST_CASE("monte carlo: a gaussian reaches its analytic mean and standard deviation",
          "[monte_carlo]") {
    const FlowSpec spec = monteCarloFlow(20.0, 2.0, 10000, 1234);
    std::vector<FlowRowPlan> rows;
    std::string error;
    REQUIRE(buildFlowRows(spec, {ConditionSlotKind::Float}, &rows, &error));
    REQUIRE(rows.size() == 10000);
    const std::vector<double> values = valuesOf(rows);
    const double mean = meanOf(values);
    CHECK(mean == Catch::Approx(20.0).margin(0.08));
    CHECK(sampleSdOf(values, mean) == Catch::Approx(2.0).margin(0.08));
}

TEST_CASE("monte carlo: a uniform reaches its analytic mean and standard deviation",
          "[monte_carlo]") {
    FlowSpec spec;
    spec.monte_carlo = {true, 10000, 7, MonteCarloSampling::Random};
    Condition condition;
    condition.component = 100;
    condition.path = "value";
    condition.distribution.kind = DistributionKind::Uniform;
    condition.distribution.has_min = true;
    condition.distribution.min = 10.0;
    condition.distribution.has_max = true;
    condition.distribution.max = 20.0;
    spec.conditions.push_back(condition);

    std::vector<FlowRowPlan> rows;
    std::string error;
    REQUIRE(buildFlowRows(spec, {ConditionSlotKind::Float}, &rows, &error));
    const std::vector<double> values = valuesOf(rows);
    const double mean = meanOf(values);
    CHECK(mean == Catch::Approx(15.0).margin(0.12));
    CHECK(sampleSdOf(values, mean) == Catch::Approx(10.0 / std::sqrt(12.0)).margin(0.12));
    CHECK(*std::min_element(values.begin(), values.end()) >= 10.0);
    CHECK(*std::max_element(values.begin(), values.end()) < 20.0);
}

TEST_CASE("monte carlo: a log-normal reaches its analytic mean", "[monte_carlo]") {
    FlowSpec spec;
    spec.monte_carlo = {true, 10000, 99, MonteCarloSampling::Random};
    Condition condition;
    condition.component = 100;
    condition.path = "value";
    condition.distribution.kind = DistributionKind::LogNormal;
    condition.distribution.mean = 0.0;
    condition.distribution.sigma = 0.25;
    spec.conditions.push_back(condition);

    std::vector<FlowRowPlan> rows;
    std::string error;
    REQUIRE(buildFlowRows(spec, {ConditionSlotKind::Float}, &rows, &error));
    const std::vector<double> values = valuesOf(rows);
    const double expected_mean = std::exp(0.25 * 0.25 / 2.0);
    CHECK(meanOf(values) == Catch::Approx(expected_mean).margin(0.015));
    CHECK(*std::min_element(values.begin(), values.end()) > 0.0);
}

TEST_CASE("monte carlo: the same seed reproduces every row and a new seed changes them",
          "[monte_carlo]") {
    const FlowSpec spec = monteCarloFlow(20.0, 2.0, 500, 4242);
    std::vector<FlowRowPlan> first;
    std::vector<FlowRowPlan> second;
    std::vector<FlowRowPlan> changed;
    std::string error;
    REQUIRE(buildFlowRows(spec, {ConditionSlotKind::Float}, &first, &error));
    REQUIRE(buildFlowRows(spec, {ConditionSlotKind::Float}, &second, &error));
    FlowSpec other = spec;
    other.monte_carlo.seed = 4243;
    REQUIRE(buildFlowRows(other, {ConditionSlotKind::Float}, &changed, &error));

    REQUIRE(first.size() == second.size());
    bool differs = false;
    for (std::size_t i = 0; i < first.size(); ++i) {
        CHECK(first[i].sample == i);
        CHECK(first[i].values == second[i].values);
        if (first[i].values != changed[i].values)
            differs = true;
    }
    CHECK(differs);
}
TEST_CASE("monte carlo: the inverse normal CDF is symmetric and accurate", "[monte_carlo]") {
    CHECK(inverseNormalCdf(0.5) == Catch::Approx(0.0).margin(1e-12));
    CHECK(inverseNormalCdf(0.975) == Catch::Approx(1.959963984540054).margin(1e-8));
    CHECK(inverseNormalCdf(0.025) == Catch::Approx(-1.959963984540054).margin(1e-8));
    CHECK(inverseNormalCdf(0.001) == Catch::Approx(-3.090232306167813).margin(1e-7));
}

TEST_CASE("monte carlo: three Gaussian stages sum to the analytic mean and SD", "[monte_carlo]") {
    FlowSpec spec;
    spec.monte_carlo = {true, 10000, 314, MonteCarloSampling::Random};
    for (int stage = 0; stage < 3; ++stage) {
        Condition condition = gaussianCondition(10.0, 1.0);
        condition.component = 100 + stage;
        spec.conditions.push_back(condition);
    }
    std::vector<FlowRowPlan> rows;
    std::string error;
    REQUIRE(buildFlowRows(
        spec, {ConditionSlotKind::Float, ConditionSlotKind::Float, ConditionSlotKind::Float}, &rows,
        &error));
    std::vector<double> sums;
    sums.reserve(rows.size());
    for (const FlowRowPlan &row : rows)
        sums.push_back(row.values[0] + row.values[1] + row.values[2]);
    const double mean = meanOf(sums);
    CHECK(mean == Catch::Approx(30.0).margin(0.1));
    CHECK(sampleSdOf(sums, mean) == Catch::Approx(std::sqrt(3.0)).margin(0.1));
}
