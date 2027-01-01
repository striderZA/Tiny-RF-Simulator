#include "flow_statistics.h"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

constexpr int kMetricComponent = 102;
constexpr int kMetricPort = 0;
const std::string kMetricRef = "102:0:power_dBm";

FlowRow sensitivityRow(double x1, double x2, double y, bool valid = true,
                       std::uint32_t sample = 0) {
    FlowRow row;
    row.sample = sample;
    row.conditions = {{100, "p1", x1}, {101, "p2", x2}};
    MetricSample sample_value{"power_dBm", kMetricComponent, kMetricPort, y, "dBm", valid};
    row.metrics.push_back(sample_value);
    return row;
}

FlowResult resultOf(std::vector<FlowRow> rows) {
    FlowResult result;
    result.ok = true;
    result.rows = std::move(rows);
    return result;
}

} // namespace

TEST_CASE("sensitivity: correlations, standardized regression, and tornado order",
          "[statistics][sensitivity]") {
    // y = x1 - 2*x2 + 5 on orthogonal x1 = {-2,-1,0,1,2}, x2 = {1,-1,0,-1,1}.
    // sd_x1 = sqrt(2.5), sd_x2 = 1, sd_y = sqrt(6.5).
    // r1 = sqrt(2.5/6.5), r2 = -2/sqrt(6.5); standardized betas equal the
    // correlations for orthogonal parameters; effects per sigma are 1 and -2.
    const std::vector<double> x1 = {-2.0, -1.0, 0.0, 1.0, 2.0};
    const std::vector<double> x2 = {1.0, -1.0, 0.0, -1.0, 1.0};
    std::vector<FlowRow> rows;
    for (std::size_t i = 0; i < x1.size(); ++i)
        rows.push_back(sensitivityRow(x1[i], x2[i], x1[i] - 2.0 * x2[i] + 5.0, true,
                                      static_cast<std::uint32_t>(i)));
    const FlowResult result = resultOf(std::move(rows));
    const FlowSensitivity sensitivity = computeSensitivity(result);
    REQUIRE(sensitivity.metrics.size() == 1);
    const MetricSensitivity &metric = sensitivity.metrics[0];
    CHECK(metric.metric_ref == kMetricRef);
    CHECK(metric.sample_count == 5);
    CHECK(metric.ranking_uses_regression);
    REQUIRE(metric.parameters.size() == 2);
    // x2 has the larger effect, so it ranks first.
    CHECK(metric.parameters[0].condition_index == 1);
    CHECK(metric.parameters[0].component == 101);
    CHECK(metric.parameters[0].path == "p2");
    CHECK(metric.parameters[1].condition_index == 0);
    CHECK(metric.parameters[1].component == 100);
    CHECK(metric.parameters[1].path == "p1");

    const double r1 = std::sqrt(2.5 / 6.5);
    const double r2 = -2.0 / std::sqrt(6.5);
    const ParameterSensitivity &p1 = metric.parameters[1];
    const ParameterSensitivity &p2 = metric.parameters[0];
    REQUIRE(p1.correlation_valid);
    REQUIRE(p1.regression_valid);
    REQUIRE(p1.effect_valid);
    REQUIRE(p2.correlation_valid);
    REQUIRE(p2.regression_valid);
    REQUIRE(p2.effect_valid);
    CHECK(p1.correlation == Catch::Approx(r1).margin(1e-9));
    CHECK(p2.correlation == Catch::Approx(r2).margin(1e-9));
    CHECK(p1.standardized_coefficient == Catch::Approx(r1).margin(1e-9));
    CHECK(p2.standardized_coefficient == Catch::Approx(r2).margin(1e-9));
    CHECK(p1.effect_per_sigma == Catch::Approx(std::sqrt(2.5)).margin(1e-9));
    CHECK(p2.effect_per_sigma == Catch::Approx(-2.0).margin(1e-9));

    const nlohmann::json json = sensitivityToJson(sensitivity);
    REQUIRE(json["metrics"].size() == 1);
    REQUIRE(json["metrics"][0]["parameters"].size() == 2);
    CHECK(json["metrics"][0]["ranking_uses_regression"] == true);
    CHECK(json["metrics"][0]["parameters"][0]["path"] == "p2");
    CHECK(json["metrics"][0]["parameters"][0]["correlation"] == Catch::Approx(r2));
    CHECK(json["metrics"][0]["parameters"][1]["effect_per_sigma"] == Catch::Approx(std::sqrt(2.5)));
}

TEST_CASE("sensitivity: collinear parameters fall back to correlation ranking",
          "[statistics][sensitivity]") {
    std::vector<FlowRow> rows;
    for (int i = 0; i < 5; ++i) {
        const double x = static_cast<double>(i);
        rows.push_back(
            sensitivityRow(x, 2.0 * x, 3.0 * x + 1.0, true, static_cast<std::uint32_t>(i)));
    }
    const FlowResult result = resultOf(std::move(rows));
    const FlowSensitivity sensitivity = computeSensitivity(result);
    const MetricSensitivity &metric = sensitivity.metrics.at(0);
    CHECK_FALSE(metric.ranking_uses_regression);
    for (const ParameterSensitivity &parameter : metric.parameters) {
        CHECK(parameter.correlation_valid);
        CHECK_FALSE(parameter.regression_valid);
        CHECK(parameter.effect_valid);
        CHECK(parameter.effect_per_sigma ==
              Catch::Approx(parameter.correlation * 3.0 * std::sqrt(2.5)));
    }
}

TEST_CASE("sensitivity: unreadable readings are excluded and constant parameters are invalid",
          "[statistics][sensitivity]") {
    std::vector<FlowRow> rows = {
        sensitivityRow(1.0, 1.0, 2.0, true, 0),
        sensitivityRow(2.0, 1.0, 4.0, true, 1),
        sensitivityRow(3.0, 1.0, 6.0, false, 2),
        sensitivityRow(4.0, 1.0, std::numeric_limits<double>::quiet_NaN(), true, 3),
        sensitivityRow(5.0, 1.0, 10.0, true, 4),
    };
    const FlowResult result = resultOf(std::move(rows));
    const FlowSensitivity sensitivity = computeSensitivity(result);
    const MetricSensitivity &metric = sensitivity.metrics.at(0);
    CHECK(metric.sample_count == 3);
    REQUIRE(metric.parameters.size() == 2);
    // The constant parameter cannot be correlated or ranked.
    const auto constant = std::find_if(
        metric.parameters.begin(), metric.parameters.end(),
        [](const ParameterSensitivity &parameter) { return parameter.condition_index == 1; });
    REQUIRE(constant != metric.parameters.end());
    CHECK_FALSE(constant->correlation_valid);
    CHECK_FALSE(constant->regression_valid);
    CHECK_FALSE(constant->effect_valid);
    CHECK(constant->correlation == 0.0);
    // The varying parameter is a perfect linear predictor of the metric.
    const auto varying = std::find_if(
        metric.parameters.begin(), metric.parameters.end(),
        [](const ParameterSensitivity &parameter) { return parameter.condition_index == 0; });
    REQUIRE(varying != metric.parameters.end());
    CHECK(varying->correlation_valid);
    CHECK(varying->correlation == Catch::Approx(1.0));
    CHECK(varying->regression_valid);
    CHECK(varying->standardized_coefficient == Catch::Approx(1.0));
    CHECK(varying->effect_per_sigma == Catch::Approx(2.0 * std::sqrt(13.0 / 3.0)));

    const nlohmann::json json = sensitivityToJson(computeSensitivity(result));
    const auto &parameters = json["metrics"][0]["parameters"];
    const auto constant_json =
        std::find_if(parameters.begin(), parameters.end(), [](const nlohmann::json &parameter) {
            return parameter["condition_index"] == 1;
        });
    REQUIRE(constant_json != parameters.end());
    CHECK(constant_json->at("correlation_valid") == false);
    CHECK(constant_json->at("correlation").is_null());
    CHECK(constant_json->at("standardized_coefficient").is_null());
    CHECK(constant_json->at("effect_per_sigma").is_null());
}

TEST_CASE("sensitivity: a flow without conditions has no ranking and Monte Carlo export keeps it",
          "[statistics][sensitivity]") {
    FlowResult no_conditions = resultOf({sensitivityRow(1.0, 1.0, 2.0)});
    no_conditions.rows[0].conditions.clear();
    CHECK(computeSensitivity(no_conditions).metrics.empty());

    FlowResult monte_carlo =
        resultOf({sensitivityRow(1.0, 0.0, 2.0, true, 0), sensitivityRow(2.0, 1.0, 4.0, true, 1)});
    monte_carlo.monte_carlo = {true, 2, 7, MonteCarloSampling::Random};
    const nlohmann::json json = monte_carlo.toJson();
    REQUIRE(json.contains("sensitivity"));
    CHECK(json["sensitivity"]["metrics"].size() == 1);
    CHECK(json["sensitivity"]["metrics"][0]["metric_ref"] == kMetricRef);

    FlowResult corner_only =
        resultOf({sensitivityRow(1.0, 0.0, 2.0, true, 0), sensitivityRow(2.0, 1.0, 4.0, true, 1)});
    const nlohmann::json corner_json = corner_only.toJson();
    CHECK_FALSE(corner_json.contains("monte_carlo"));
    CHECK_FALSE(corner_json.contains("statistics"));
    CHECK_FALSE(corner_json.contains("sensitivity"));
}
