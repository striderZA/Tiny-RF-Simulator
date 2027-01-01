#include "frequency_plan.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <vector>

using Catch::Approx;
using namespace frequency_plan;

namespace {

FrequencyBand band(double start_Hz, double stop_Hz) { return {start_Hz, stop_Hz}; }

ConversionPlan makePlan(double rf_start_Hz, double rf_stop_Hz, double lo_Hz, ConversionSide side,
                        double if_start_Hz, double if_stop_Hz) {
    ConversionPlan plan;
    plan.rf_band = band(rf_start_Hz, rf_stop_Hz);
    plan.lo_Hz = lo_Hz;
    plan.side = side;
    plan.if_band = band(if_start_Hz, if_stop_Hz);
    return plan;
}

bool near(double a, double b) { return std::abs(a - b) <= 1e-3; }

const SpurResponse *findResponse(const ConversionAnalysis &analysis, ResponseKind kind, int m,
                                 int n, double rf_Hz) {
    for (const auto &response : analysis.responses)
        if (response.kind == kind && response.lo_multiple == m && response.rf_multiple == n &&
            near(response.rf_Hz, rf_Hz))
            return &response;
    return nullptr;
}

const ChainResponse *findChainResponse(const ChainAnalysis &analysis, double rf_Hz) {
    for (const auto &response : analysis.responses)
        if (near(response.rf_Hz, rf_Hz))
            return &response;
    return nullptr;
}

} // namespace

TEST_CASE("a low-side plan reports the wanted, image, and half-IF responses", "[frequency_plan]") {
    // LO 2000 MHz, wanted RF 2400 MHz, IF 400 MHz.
    const auto plan = makePlan(2400e6, 2400e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6);
    const auto analysis = analyzeConversion(plan, 5);
    REQUIRE(analysis.valid);
    CHECK(analysis.error.empty());
    CHECK(analysis.wanted_rf_Hz == Approx(2400e6));
    CHECK(analysis.image_rf_Hz == Approx(1600e6));
    CHECK(analysis.wanted_in_band);

    const auto *wanted = findResponse(analysis, ResponseKind::Wanted, 1, 1, 2400e6);
    REQUIRE(wanted != nullptr);
    CHECK(wanted->if_Hz == Approx(400e6));
    CHECK(wanted->in_band);
    CHECK(wanted->rf_in_band);

    // The image lies at 2*LO - RF. It is reported even though the wanted band does not
    // contain it.
    const auto *image = findResponse(analysis, ResponseKind::Image, 1, 1, 1600e6);
    REQUIRE(image != nullptr);
    CHECK(image->if_Hz == Approx(400e6));
    CHECK(image->in_band);
    CHECK_FALSE(image->rf_in_band);

    // 2*RF - LO = IF, classified as a 1x2 (order 3) half-IF response.
    const auto *half_if = findResponse(analysis, ResponseKind::HalfIf, 1, 2, 1200e6);
    REQUIRE(half_if != nullptr);
    CHECK(half_if->if_Hz == Approx(400e6));
    CHECK(half_if->order() == 3);
    CHECK(findResponse(analysis, ResponseKind::HalfIf, 1, 2, 800e6) != nullptr);

    // Only the wanted conversion lies inside the RF band, so the plan has no in-band spur.
    CHECK_FALSE(analysis.has_spurious);
    CHECK(analysis.summary.find("No in-band") != std::string::npos);
}

TEST_CASE("a high-side plan mirrors the wanted and image frequencies", "[frequency_plan]") {
    const auto plan = makePlan(1600e6, 1600e6, 2000e6, ConversionSide::HighSide, 395e6, 405e6);
    const auto analysis = analyzeConversion(plan, 5);
    REQUIRE(analysis.valid);
    CHECK(analysis.wanted_rf_Hz == Approx(1600e6));
    CHECK(analysis.image_rf_Hz == Approx(2400e6));

    const auto *wanted = findResponse(analysis, ResponseKind::Wanted, 1, 1, 1600e6);
    REQUIRE(wanted != nullptr);
    CHECK(wanted->if_Hz == Approx(400e6));
    const auto *image = findResponse(analysis, ResponseKind::Image, 1, 1, 2400e6);
    REQUIRE(image != nullptr);
    CHECK(image->if_Hz == Approx(400e6));
}

TEST_CASE("an in-band spur summary names its order and RF frequency", "[frequency_plan]") {
    // The wide RF band contains both the wanted response and the image, so the image is an
    // in-band spur.
    const auto plan = makePlan(1500e6, 2500e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6);
    const auto analysis = analyzeConversion(plan, 5);
    REQUIRE(analysis.valid);
    CHECK(analysis.has_spurious);
    CHECK(analysis.summary.find("order 2") != std::string::npos);
    CHECK(analysis.summary.find("1600.000") != std::string::npos);
}

TEST_CASE("the order limit also bounds the named responses", "[frequency_plan]") {
    const auto plan = makePlan(1500e6, 2500e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6);

    // Order 1 has no mixer product (every product has m,n >= 1, so the lowest order is 2).
    const auto order1 = analyzeConversion(plan, 1);
    REQUIRE(order1.valid);
    CHECK(order1.responses.empty());

    // Order 2 keeps the wanted and image but drops the order-3 half-IF.
    const auto order2 = analyzeConversion(plan, 2);
    REQUIRE(order2.valid);
    CHECK_FALSE(order2.responses.empty());
    for (const auto &response : order2.responses)
        CHECK(response.order() <= 2);
    CHECK(findResponse(order2, ResponseKind::Image, 1, 1, 1600e6) != nullptr);
    CHECK(findResponse(order2, ResponseKind::HalfIf, 1, 2, 1200e6) == nullptr);

    // Order 3 brings the half-IF back.
    const auto order3 = analyzeConversion(plan, 3);
    REQUIRE(order3.valid);
    CHECK(findResponse(order3, ResponseKind::HalfIf, 1, 2, 1200e6) != nullptr);
}

TEST_CASE("the order limit is monotone and stable", "[frequency_plan]") {
    // A wide RF band lets order 4 and 5 products land in the IF passband.
    const auto plan = makePlan(1000e6, 3000e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6);
    const auto order3 = analyzeConversion(plan, 3);
    const auto order5 = analyzeConversion(plan, 5);
    REQUIRE(order3.valid);
    REQUIRE(order5.valid);

    int higher_order = 0;
    for (const auto &response : order5.responses)
        if (response.order() > 3)
            ++higher_order;
    CHECK(higher_order > 0);

    // Every order-3 response survives at order 5.
    for (const auto &response : order3.responses) {
        const auto *match = findResponse(order5, response.kind, response.lo_multiple,
                                         response.rf_multiple, response.rf_Hz);
        CHECK(match != nullptr);
    }
    // Every order-3 response actually obeys the limit.
    for (const auto &response : order3.responses)
        CHECK(response.order() <= 3);
    // The list is sorted by RF frequency (then order and multiples).
    for (std::size_t i = 1; i < order5.responses.size(); ++i)
        CHECK(order5.responses[i - 1].rf_Hz <= order5.responses[i].rf_Hz + 1e-3);
}

TEST_CASE("a narrow plan reports no in-band spurious response", "[frequency_plan]") {
    const auto plan = makePlan(2400e6, 2400e6, 2000e6, ConversionSide::LowSide, 399.9e6, 400.1e6);
    const auto analysis = analyzeConversion(plan, 5);
    REQUIRE(analysis.valid);
    CHECK_FALSE(analysis.has_spurious);
    CHECK(analysis.summary.find("No in-band spurious responses") != std::string::npos);

    // The named image and half-IF responses are still listed for reference.
    CHECK(findResponse(analysis, ResponseKind::Image, 1, 1, 1600e6) != nullptr);
    CHECK(findResponse(analysis, ResponseKind::HalfIf, 1, 2, 1200e6) != nullptr);
}

TEST_CASE("products at the wanted RF include in-band and out-of-band rows", "[frequency_plan]") {
    const auto products = productsAt(2400e6, 2000e6, band(395e6, 405e6), band(1500e6, 2500e6),
                                     ConversionSide::LowSide, 3);
    REQUIRE(!products.empty());
    bool has_wanted = false;
    bool has_out_of_band = false;
    for (const auto &product : products) {
        if (product.in_band && product.kind == ResponseKind::Wanted) {
            has_wanted = true;
            CHECK(product.if_Hz == Approx(400e6));
        }
        if (!product.in_band)
            has_out_of_band = true;
    }
    CHECK(has_wanted);
    CHECK(has_out_of_band);
    for (std::size_t i = 1; i < products.size(); ++i)
        CHECK(products[i - 1].order() <= products[i].order());
}

TEST_CASE("products are classified by their own IF, not just their multiples", "[frequency_plan]") {
    const auto products = productsAt(2400e6, 2000e6, band(395e6, 405e6), band(1500e6, 2500e6),
                                     ConversionSide::LowSide, 3);
    bool saw_unrelated_1x2 = false;
    for (const auto &product : products) {
        if (product.kind != ResponseKind::HalfIf)
            continue;
        // Only the 1x2 product that actually lands at the wanted IF is the half-IF response.
        CHECK(product.if_Hz == Approx(400e6));
    }
    for (const auto &product : products) {
        if (product.lo_multiple != 1 || product.rf_multiple != 2 || !product.difference)
            continue;
        if (std::abs(product.if_Hz - 2800e6) <= 1e3) {
            saw_unrelated_1x2 = true;
            CHECK(product.kind == ResponseKind::Spur);
        }
    }
    CHECK(saw_unrelated_1x2);
}

TEST_CASE("a product outside the RF band is flagged as such", "[frequency_plan]") {
    // Wanted RF is 2400 MHz, outside the 1500..2001 MHz receive band.
    const auto products = productsAt(2400e6, 2000e6, band(395e6, 405e6), band(1500e6, 2001e6),
                                     ConversionSide::LowSide, 3);
    REQUIRE(!products.empty());
    for (const auto &product : products)
        CHECK_FALSE(product.rf_in_band);
}

TEST_CASE("a clipped continuous half-IF band is listed once", "[frequency_plan]") {
    // LO 100 MHz, IF 195..205 MHz, RF 150..160 MHz. The (1,2) root band is 147.5..152.5 MHz;
    // clipping it to the RF band leaves 150..152.5 MHz, and the named root at 150 MHz lies
    // inside that interval.
    const auto plan = makePlan(150e6, 160e6, 100e6, ConversionSide::LowSide, 195e6, 205e6);
    const auto analysis = analyzeConversion(plan, 5);
    REQUIRE(analysis.valid);
    int half_if_rows = 0;
    for (const auto &response : analysis.responses)
        if (response.kind == ResponseKind::HalfIf && response.lo_multiple == 1 &&
            response.rf_multiple == 2)
            ++half_if_rows;
    CHECK(half_if_rows == 1);
}

TEST_CASE("a two-conversion chain carries the image through to the final IF", "[frequency_plan]") {
    // Stage 1: 1500..2500 MHz in, LO 2000 MHz, IF 400 MHz. Both the wanted 2400 MHz and the
    // image 1600 MHz lie inside the stage-1 RF band.
    // Stage 2: 390..410 MHz in, LO 300 MHz, IF 100 MHz.
    std::vector<ConversionPlan> stages = {
        makePlan(1500e6, 2500e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6),
        makePlan(390e6, 410e6, 300e6, ConversionSide::LowSide, 95e6, 105e6),
    };
    const auto chain = analyzeChain(stages, 5);
    REQUIRE(chain.valid);
    CHECK(chain.error.empty());

    const auto *wanted = findChainResponse(chain, 2400e6);
    REQUIRE(wanted != nullptr);
    CHECK(wanted->final_if_Hz == Approx(100e6));
    CHECK_FALSE(wanted->spurious);

    const auto *image = findChainResponse(chain, 1600e6);
    REQUIRE(image != nullptr);
    CHECK(image->final_if_Hz == Approx(100e6));
    CHECK(image->spurious);

    CHECK(chain.has_spurious);
    // Sorted by RF frequency.
    for (std::size_t i = 1; i < chain.responses.size(); ++i)
        CHECK(chain.responses[i - 1].rf_Hz <= chain.responses[i].rf_Hz + 1e-3);
}

TEST_CASE("a two-conversion chain evaluates the whole first IF band", "[frequency_plan]") {
    // Stage 1 IF1 390..410 MHz; stage 2 LO 300 MHz, IF2 85..95 MHz. The wanted path runs at
    // RF 2390..2395 -> IF1 390..395 -> IF2 90..95 MHz, away from the first IF centre (400).
    std::vector<ConversionPlan> stages = {
        makePlan(1500e6, 2500e6, 2000e6, ConversionSide::LowSide, 390e6, 410e6),
        makePlan(390e6, 410e6, 300e6, ConversionSide::LowSide, 85e6, 95e6),
    };
    const auto chain = analyzeChain(stages, 5);
    REQUIRE(chain.valid);
    CHECK_FALSE(chain.responses.empty());
    bool wanted_path = false;
    for (const auto &response : chain.responses) {
        if (response.spurious)
            continue;
        if (std::abs(response.rf_start_Hz - 2390e6) <= 1e3 &&
            std::abs(response.rf_stop_Hz - 2395e6) <= 1e3) {
            wanted_path = true;
            CHECK(response.final_if_Hz == Approx(92.5e6).margin(1e3));
        }
    }
    CHECK(wanted_path);
}

TEST_CASE("invalid plans are refused with a reason", "[frequency_plan]") {
    SECTION("inverted RF band") {
        const auto plan = makePlan(2500e6, 2400e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6);
        const auto analysis = analyzeConversion(plan, 5);
        CHECK_FALSE(analysis.valid);
        CHECK_FALSE(analysis.error.empty());
    }
    SECTION("low-side band entirely below the LO") {
        const auto plan = makePlan(1000e6, 1500e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6);
        const auto analysis = analyzeConversion(plan, 5);
        CHECK_FALSE(analysis.valid);
        CHECK(analysis.error.find("Low-side") != std::string::npos);
    }
    SECTION("high-side band entirely above the LO") {
        const auto plan = makePlan(2100e6, 2200e6, 2000e6, ConversionSide::HighSide, 395e6, 405e6);
        const auto analysis = analyzeConversion(plan, 5);
        CHECK_FALSE(analysis.valid);
        CHECK(analysis.error.find("High-side") != std::string::npos);
    }
    SECTION("bad order limit") {
        const auto plan = makePlan(2400e6, 2400e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6);
        const auto analysis = analyzeConversion(plan, 0);
        CHECK_FALSE(analysis.valid);
        CHECK_FALSE(analysis.error.empty());
    }
    SECTION("inverted IF band") {
        const auto plan = makePlan(2400e6, 2400e6, 2000e6, ConversionSide::LowSide, 405e6, 395e6);
        const auto analysis = analyzeConversion(plan, 5);
        CHECK_FALSE(analysis.valid);
        CHECK_FALSE(analysis.error.empty());
    }
    SECTION("high-side IF above the LO") {
        const auto plan = makePlan(50e6, 90e6, 100e6, ConversionSide::HighSide, 195e6, 205e6);
        const auto analysis = analyzeConversion(plan, 5);
        CHECK_FALSE(analysis.valid);
        CHECK(analysis.error.find("IF band") != std::string::npos);
    }
    SECTION("an empty chain") {
        const auto chain = analyzeChain({}, 5);
        CHECK_FALSE(chain.valid);
        CHECK_FALSE(chain.error.empty());
    }
}

TEST_CASE("the CSV export carries the table header and rows", "[frequency_plan]") {
    const auto plan = makePlan(2400e6, 2400e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6);
    const auto analysis = analyzeConversion(plan, 5);
    const auto csv = conversionCsv(analysis);
    CHECK(csv.rfind("table,kind,order", 0) == 0);
    std::size_t rows = 0;
    for (const char c : csv)
        if (c == '\n')
            ++rows;
    CHECK(rows > 1);

    std::vector<ConversionPlan> stages = {
        makePlan(1500e6, 2500e6, 2000e6, ConversionSide::LowSide, 395e6, 405e6),
        makePlan(390e6, 410e6, 300e6, ConversionSide::LowSide, 95e6, 105e6),
    };
    const auto chain = analyzeChain(stages, 5);
    const auto chain_csv = chainCsv(chain);
    CHECK(chain_csv.rfind("table,kind,total_order", 0) == 0);
}

TEST_CASE("candidate search ranks plans and matches analyzeConversion metrics",
          "[frequency_plan][search]") {
    SearchOptions options;
    options.rf_band = band(2400e6, 2500e6);
    options.lo_start_Hz = 1700e6;
    options.lo_stop_Hz = 2200e6;
    options.lo_step_Hz = 100e6;
    options.if_center_start_Hz = 390e6;
    options.if_center_stop_Hz = 410e6;
    options.if_center_step_Hz = 10e6;
    options.if_bandwidth_Hz = 10e6;
    options.side = ConversionSide::LowSide;
    options.max_order = 5;
    options.max_evaluations = 1000;

    const auto result = searchCandidates(options);
    REQUIRE(result.valid);
    CHECK(result.error.empty());
    CHECK_FALSE(result.cancelled);
    CHECK_FALSE(result.truncated);
    REQUIRE(result.evaluated == 18);
    REQUIRE(result.candidates.size() == 18);

    bool any_spur_free = false;
    for (std::size_t i = 0; i < result.candidates.size(); ++i) {
        const auto &candidate = result.candidates[i];
        const auto analysis = analyzeConversion(candidate.plan, options.max_order);
        REQUIRE(analysis.valid);
        int spurs = 0;
        int lowest = 0;
        for (const auto &response : analysis.responses) {
            if (response.kind == ResponseKind::Wanted || !response.rf_in_band || !response.in_band)
                continue;
            ++spurs;
            if (lowest == 0 || response.order() < lowest)
                lowest = response.order();
        }
        CHECK(candidate.in_band_spurs == spurs);
        CHECK(candidate.lowest_spur_order == lowest);
        CHECK(candidate.spur_free() == (spurs == 0));
        any_spur_free = any_spur_free || candidate.spur_free();
        // Every narrow-band candidate keeps the image band clear of the RF band.
        CHECK(candidate.image_distance_Hz > 0.0);
        if (i > 0) {
            const auto &previous = result.candidates[i - 1];
            CHECK(previous.in_band_spurs <= candidate.in_band_spurs);
            if (previous.in_band_spurs == candidate.in_band_spurs && previous.in_band_spurs > 0)
                CHECK(previous.lowest_spur_order >= candidate.lowest_spur_order);
            if (previous.in_band_spurs == candidate.in_band_spurs &&
                previous.lowest_spur_order == candidate.lowest_spur_order)
                CHECK(previous.image_distance_Hz >= candidate.image_distance_Hz - 1e-6);
        }
    }
    REQUIRE(any_spur_free);
    CHECK(result.candidates.front().spur_free());
    CHECK(result.candidates.front().lowest_spur_order == 0);
}

TEST_CASE("candidate search overlaps report zero image clearance", "[frequency_plan][search]") {
    SearchOptions options;
    options.rf_band = band(1500e6, 2500e6);
    options.lo_start_Hz = 2000e6;
    options.lo_stop_Hz = 2000e6;
    options.lo_step_Hz = 100e6;
    options.if_center_start_Hz = 400e6;
    options.if_center_stop_Hz = 400e6;
    options.if_center_step_Hz = 10e6;
    options.if_bandwidth_Hz = 10e6;
    options.side = ConversionSide::LowSide;
    options.max_order = 5;
    const auto result = searchCandidates(options);
    REQUIRE(result.valid);
    REQUIRE(result.candidates.size() == 1);
    CHECK(result.candidates.front().image_distance_Hz == Approx(0.0));
    CHECK(result.candidates.front().in_band_spurs > 0);
}

TEST_CASE("candidate search is bounded by the evaluation budget", "[frequency_plan][search]") {
    SearchOptions options;
    options.rf_band = band(2400e6, 2500e6);
    options.lo_start_Hz = 1700e6;
    options.lo_stop_Hz = 1900e6;
    options.lo_step_Hz = 100e6;
    options.if_center_start_Hz = 390e6;
    options.if_center_stop_Hz = 410e6;
    options.if_center_step_Hz = 10e6;
    options.if_bandwidth_Hz = 10e6;
    options.side = ConversionSide::LowSide;
    options.max_order = 5;

    options.max_evaluations = 7;
    auto result = searchCandidates(options);
    REQUIRE(result.valid);
    CHECK(result.truncated);
    CHECK(result.evaluated == 7);
    REQUIRE(result.candidates.size() == 7);

    options.max_evaluations = 9;
    result = searchCandidates(options);
    REQUIRE(result.valid);
    CHECK_FALSE(result.truncated);
    CHECK(result.evaluated == 9);
    REQUIRE(result.candidates.size() == 9);
}

TEST_CASE("candidate search stops promptly when cancelled", "[frequency_plan][search]") {
    SearchOptions options;
    options.rf_band = band(2400e6, 2500e6);
    options.lo_start_Hz = 1700e6;
    options.lo_stop_Hz = 1900e6;
    options.lo_step_Hz = 100e6;
    options.if_center_start_Hz = 390e6;
    options.if_center_stop_Hz = 410e6;
    options.if_center_step_Hz = 10e6;
    options.if_bandwidth_Hz = 10e6;
    options.side = ConversionSide::LowSide;
    options.max_order = 5;
    options.max_evaluations = 1000;

    int calls = 0;
    const auto result = searchCandidates(options, [&]() {
        ++calls;
        return calls >= 3;
    });
    REQUIRE(result.valid);
    CHECK(result.cancelled);
    CHECK_FALSE(result.truncated);
    CHECK(calls == 3);
    CHECK(result.evaluated == 2);
    CHECK(result.candidates.size() == 2);

    const auto pre_cancelled = searchCandidates(options, []() { return true; });
    REQUIRE(pre_cancelled.valid);
    CHECK(pre_cancelled.cancelled);
    CHECK(pre_cancelled.evaluated == 0);
    CHECK(pre_cancelled.candidates.empty());
}

TEST_CASE("candidate search skips invalid grid points and validates its options",
          "[frequency_plan][search]") {
    SearchOptions options;
    options.rf_band = band(2400e6, 2500e6);
    // Low-side needs the RF band above the LO: only LO 2400 MHz is valid here.
    options.lo_start_Hz = 2400e6;
    options.lo_stop_Hz = 2600e6;
    options.lo_step_Hz = 100e6;
    options.if_center_start_Hz = 400e6;
    options.if_center_stop_Hz = 400e6;
    options.if_center_step_Hz = 10e6;
    options.if_bandwidth_Hz = 10e6;
    options.side = ConversionSide::LowSide;
    options.max_order = 5;
    const auto skipped = searchCandidates(options);
    REQUIRE(skipped.valid);
    CHECK_FALSE(skipped.truncated);
    CHECK(skipped.evaluated == 1);
    REQUIRE(skipped.candidates.size() == 1);

    const auto expect_refused = [](const SearchOptions &bad) {
        const auto refused = searchCandidates(bad);
        CHECK_FALSE(refused.valid);
        CHECK_FALSE(refused.error.empty());
        CHECK(refused.candidates.empty());
    };
    SearchOptions bad = options;
    bad.rf_band = band(2500e6, 2400e6);
    expect_refused(bad);
    bad = options;
    bad.if_bandwidth_Hz = 0.0;
    expect_refused(bad);
    bad = options;
    bad.lo_step_Hz = 0.0;
    expect_refused(bad);
    bad = options;
    bad.lo_start_Hz = 2600e6;
    bad.lo_stop_Hz = 2400e6;
    expect_refused(bad);
    bad = options;
    bad.if_center_step_Hz = 0.0;
    expect_refused(bad);
    bad = options;
    bad.max_evaluations = 0;
    expect_refused(bad);
    bad = options;
    bad.max_order = 16;
    expect_refused(bad);
}

TEST_CASE("makeConversionPlan centres the IF band", "[frequency_plan]") {
    const auto plan =
        makeConversionPlan(band(2400e6, 2500e6), 2000e6, ConversionSide::LowSide, 400e6, 20e6);
    CHECK(plan.rf_band.start_Hz == Approx(2400e6));
    CHECK(plan.rf_band.stop_Hz == Approx(2500e6));
    CHECK(plan.lo_Hz == Approx(2000e6));
    CHECK(plan.side == ConversionSide::LowSide);
    CHECK(plan.if_band.start_Hz == Approx(390e6));
    CHECK(plan.if_band.stop_Hz == Approx(410e6));
}
