#include "flow_statistics.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

constexpr int kComponent = 100;
constexpr int kPort = 0;
const std::string kRef = "100:0:power_dBm";

MetricSample sample(double value, bool valid = true) {
    return MetricSample{"power_dBm", kComponent, kPort, value, "dBm", valid};
}

FlowRow rowWith(double value, bool valid = true, bool has_check = false, bool passed = true,
                std::uint32_t sample_index = 0) {
    FlowRow row;
    row.sample = sample_index;
    row.metrics.push_back(sample(value, valid));
    if (has_check) {
        CheckResult check;
        check.metric_ref = kRef;
        check.metric = "power_dBm";
        check.component = kComponent;
        check.port = kPort;
        check.unit = "dBm";
        check.value = value;
        check.valid = valid;
        check.has_min = true;
        check.min = 0.0;
        check.has_max = true;
        check.max = 6.0;
        check.passed = passed;
        row.checks.push_back(check);
    }
    return row;
}

FlowResult resultOf(std::vector<FlowRow> rows) {
    FlowResult result;
    result.ok = true;
    result.rows = std::move(rows);
    return result;
}

} // namespace

TEST_CASE("statistics: mean, sample SD, and interpolated percentiles", "[statistics]") {
    FlowResult result =
        resultOf({rowWith(1.0), rowWith(2.0), rowWith(3.0), rowWith(4.0), rowWith(5.0)});
    const FlowStatistics statistics = computeStatistics(result);
    REQUIRE(statistics.metrics.size() == 1);
    const MetricStatistics &metric = statistics.metrics[0];
    CHECK(metric.metric_ref == kRef);
    CHECK(metric.count == 5);
    CHECK(metric.valid_count == 5);
    CHECK(metric.mean == Catch::Approx(3.0));
    CHECK(metric.sd == Catch::Approx(std::sqrt(2.5)));
    CHECK(metric.min == Catch::Approx(1.0));
    CHECK(metric.max == Catch::Approx(5.0));
    CHECK(metric.p1 == Catch::Approx(1.04));
    CHECK(metric.p5 == Catch::Approx(1.2));
    CHECK(metric.p50 == Catch::Approx(3.0));
    CHECK(metric.p95 == Catch::Approx(4.8));
    CHECK(metric.p99 == Catch::Approx(4.96));
}

TEST_CASE("statistics: unreadable readings count but do not enter the moments", "[statistics]") {
    FlowResult result = resultOf({rowWith(1.0), rowWith(0.0, false), rowWith(3.0)});
    const FlowStatistics statistics = computeStatistics(result);
    const MetricStatistics &metric = statistics.metrics[0];
    CHECK(metric.count == 3);
    CHECK(metric.valid_count == 2);
    CHECK(metric.mean == Catch::Approx(2.0));
    CHECK(metric.sd == Catch::Approx(std::sqrt(2.0)));
}

TEST_CASE("statistics: a valid -inf reading is counted but excluded from moments", "[statistics]") {
    FlowResult result =
        resultOf({rowWith(1.0), rowWith(3.0), rowWith(-std::numeric_limits<double>::infinity())});
    const FlowStatistics statistics = computeStatistics(result);
    const MetricStatistics &metric = statistics.metrics[0];
    CHECK(metric.count == 3);
    CHECK(metric.valid_count == 2);
    CHECK(std::isfinite(metric.mean));
    CHECK(metric.mean == Catch::Approx(2.0));
    CHECK(std::isfinite(metric.sd));
    CHECK(std::isfinite(metric.p50));
}

TEST_CASE("statistics: yield counts rows whose check passed", "[statistics]") {
    FlowResult result =
        resultOf({rowWith(1.0, true, true, true), rowWith(2.0, true, true, true),
                  rowWith(7.0, true, true, false), rowWith(0.0, false, true, false)});
    const FlowStatistics statistics = computeStatistics(result);
    REQUIRE(statistics.has_yield);
    CHECK(statistics.rows == 4);
    CHECK(statistics.rows_with_checks == 4);
    CHECK(statistics.passed_rows == 2);
    CHECK(statistics.yield == Catch::Approx(0.5));
    const MetricStatistics &metric = statistics.metrics[0];
    CHECK(metric.checked_rows == 4);
    CHECK(metric.passed_rows == 2);
    CHECK(metric.has_yield);
    CHECK(metric.yield == Catch::Approx(0.5));
}

TEST_CASE("statistics: Cpk uses the checked limits", "[statistics]") {
    FlowResult result = resultOf({rowWith(1.0, true, true, true), rowWith(2.0, true, true, true),
                                  rowWith(3.0, true, true, true), rowWith(4.0, true, true, true),
                                  rowWith(5.0, true, true, true)});
    const FlowStatistics statistics = computeStatistics(result);
    const MetricStatistics &metric = statistics.metrics[0];
    REQUIRE(metric.cpk_valid);
    const double sd = std::sqrt(2.5);
    CHECK(metric.cpk == Catch::Approx(std::min(3.0, 3.0) / (3.0 * sd)));

    FlowResult one_sided = resultOf({rowWith(1.0, true, true, true), rowWith(2.0, true, true, true),
                                     rowWith(3.0, true, true, true)});
    one_sided.rows[0].checks[0].has_min = false;
    one_sided.rows[1].checks[0].has_min = false;
    one_sided.rows[2].checks[0].has_min = false;
    const FlowStatistics upper_statistics = computeStatistics(one_sided);
    const MetricStatistics &upper = upper_statistics.metrics[0];
    REQUIRE(upper.cpk_valid);
    CHECK(upper.cpk == Catch::Approx((6.0 - 2.0) / (3.0 * 1.0)));
}

TEST_CASE("statistics: a run without checks has no yield", "[statistics]") {
    FlowResult result = resultOf({rowWith(1.0), rowWith(2.0)});
    const FlowStatistics statistics = computeStatistics(result);
    CHECK_FALSE(statistics.has_yield);
    const MetricStatistics &metric = statistics.metrics[0];
    CHECK_FALSE(metric.has_yield);
    CHECK_FALSE(metric.has_limits);
    CHECK_FALSE(metric.cpk_valid);
    const nlohmann::json json = statisticsToJson(statistics);
    CHECK(json["has_yield"] == false);
    CHECK(json["yield"].is_null());
    CHECK(json["metrics"][0]["yield"].is_null());
}

TEST_CASE("statistics: histogram bins count every valid reading", "[statistics]") {
    FlowResult result = resultOf({rowWith(0.0), rowWith(1.0), rowWith(2.0), rowWith(3.0),
                                  rowWith(4.0), rowWith(5.0), rowWith(6.0), rowWith(7.0),
                                  rowWith(8.0), rowWith(9.0), rowWith(0.0, false)});
    const std::vector<HistogramBin> bins = metricHistogram(result, kRef, 5);
    REQUIRE(bins.size() == 5);
    for (const HistogramBin &bin : bins)
        CHECK(bin.count == 2);
    CHECK(bins.front().lower == Catch::Approx(0.0));
    CHECK(bins.back().upper == Catch::Approx(9.0));

    FlowResult flat = resultOf({rowWith(4.0), rowWith(4.0)});
    const std::vector<HistogramBin> one = metricHistogram(flat, kRef, 5);
    REQUIRE(one.size() == 1);
    CHECK(one[0].count == 2);
}

TEST_CASE("statistics: scatter carries the driving value, reading, and verdict", "[statistics]") {
    FlowResult result =
        resultOf({rowWith(1.0, true, true, true, 0), rowWith(7.0, true, true, false, 1)});
    result.rows[0].conditions.push_back({kComponent, "gain_dB", 10.0});
    result.rows[1].conditions.push_back({kComponent, "gain_dB", 20.0});
    const std::vector<ScatterPoint> points = metricScatter(result, 0, kRef);
    REQUIRE(points.size() == 2);
    CHECK(points[0].x == Catch::Approx(10.0));
    CHECK(points[0].y == Catch::Approx(1.0));
    CHECK(points[0].passed);
    CHECK(points[0].sample == 0);
    CHECK(points[1].x == Catch::Approx(20.0));
    CHECK_FALSE(points[1].passed);
    CHECK(points[1].sample == 1);
    CHECK(metricScatter(result, 9, kRef).empty());
}

TEST_CASE("statistics: JSON carries every metric summary", "[statistics]") {
    FlowResult result = resultOf({rowWith(1.0, true, true, true), rowWith(7.0, true, true, false)});
    const nlohmann::json json = statisticsToJson(computeStatistics(result));
    CHECK(json["rows"] == 2);
    CHECK(json["yield"] == Catch::Approx(0.5));
    REQUIRE(json["metrics"].size() == 1);
    CHECK(json["metrics"][0]["metric_ref"] == kRef);
    CHECK(json["metrics"][0]["mean"] == Catch::Approx(4.0));
    CHECK(json["metrics"][0]["has_yield"] == true);
    CHECK(json["metrics"][0]["yield"] == Catch::Approx(0.5));
}
