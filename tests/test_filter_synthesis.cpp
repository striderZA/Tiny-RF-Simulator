// UI-free filter synthesis: Butterworth, Chebyshev, and Bessel lowpass ladders,
// their S-parameters and metrics, order selection for a rejection target, and the
// S2P text that must reload through the project's Touchstone reader.
#include "filter_synthesis.h"

#include "s_parameter_data.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>

using Catch::Approx;
using namespace filter_synthesis;

namespace {

Design makeDesign(FilterFamily family, int order, double cutoff_Hz = 100e6,
                  double ripple_db = 0.5) {
    DesignRequest request;
    request.family = family;
    request.order = order;
    request.cutoff_Hz = cutoff_Hz;
    request.passband_ripple_dB = ripple_db;
    return synthesize(request);
}

double s21Db(const Design &design, double frequency_Hz) {
    return 20.0 * std::log10(std::abs(sParametersAt(design, frequency_Hz).s21));
}

double s11Db(const Design &design, double frequency_Hz) {
    return 20.0 * std::log10(std::abs(sParametersAt(design, frequency_Hz).s11));
}

} // namespace

TEST_CASE("a third-order Butterworth builds the classic shunt-first ladder", "[filter_synthesis]") {
    const Design design = makeDesign(FilterFamily::Butterworth, 3);
    REQUIRE(design.valid);
    CHECK(design.order == 3);
    REQUIRE(design.elements.size() == 3);
    const double omega_c = 2.0 * std::numbers::pi * 100e6;
    CHECK(design.elements[0].kind == ElementKind::ShuntCapacitor);
    CHECK(design.elements[0].value == Approx(1.0 / (50.0 * omega_c)).epsilon(1e-9));
    CHECK(design.elements[1].kind == ElementKind::SeriesInductor);
    CHECK(design.elements[1].value == Approx(2.0 * 50.0 / omega_c).epsilon(1e-9));
    CHECK(design.elements[2].kind == ElementKind::ShuntCapacitor);
    CHECK(design.elements[2].value == Approx(1.0 / (50.0 * omega_c)).epsilon(1e-9));

    CHECK(std::abs(sParametersAt(design, 0.0).s21) == Approx(1.0));
    CHECK(std::abs(sParametersAt(design, 0.0).s11) == Approx(0.0).margin(1e-12));
    CHECK(s21Db(design, 100e6) == Approx(-3.0103).margin(1e-3));

    // A lossless ladder reads +0 dB at DC, never negative zero.
    CHECK(metrics(design).dc_loss_db == 0.0);
    CHECK_FALSE(std::signbit(metrics(design).dc_loss_db));
}

TEST_CASE("a high-order exported S2P is physical at the top of the band", "[filter_synthesis]") {
    struct Case {
        FilterFamily family;
        int requested_order;
        double probe_Hz;
        bool exact_grid_point; // the probe is the file's last row (20 GHz)
    };
    for (const Case &test : {Case{FilterFamily::Butterworth, 10, 20e9, true},
                             Case{FilterFamily::Butterworth, 8, 15e9, false},
                             Case{FilterFamily::Chebyshev, 8, 18.9e9, false}}) {
        const Design design = makeDesign(test.family, test.requested_order);
        REQUIRE(design.valid);
        const auto path = test_temp_paths::kProcessTempRoot.root() / "filter_high_order.s2p";
        {
            std::ofstream out(path, std::ios::binary);
            REQUIRE(out.good());
            out << touchstoneS2P(design);
        }
        SParameterData data;
        REQUIRE(data.load(path.string()));
        // SParameterData is row-major: index 1 is S12, index 2 is S21.
        const double s12 = std::abs(data.interpolate(test.probe_Hz, 1));
        const double s21 = std::abs(data.interpolate(test.probe_Hz, 2));
        CHECK(s12 == Approx(s21).epsilon(1e-12));
        CHECK(s12 <= 1.0);
        CHECK(s21 < 1e-6);
        if (test.exact_grid_point) {
            // The reviewer's probe: a 10th-order Butterworth at 100 MHz read a
            // nonphysical |S12| of ~1.2e4 at 20 GHz before the scattering cascade.
            CHECK(s12 < 1e-20);
            CHECK(s21 < 1e-20);
            CHECK(s21 == Approx(std::abs(sParametersAt(design, test.probe_Hz).s21)).epsilon(1e-9));
        }
    }
}

TEST_CASE("every supported Butterworth order is -3 dB at the cutoff", "[filter_synthesis]") {
    for (int order = 1; order <= kMaxOrder; ++order) {
        const Design design = makeDesign(FilterFamily::Butterworth, order);
        REQUIRE(design.valid);
        CHECK(design.order == order);
        CHECK(s21Db(design, 100e6) == Approx(-3.0103).margin(2e-3));
    }
}

TEST_CASE("every supported odd Chebyshev order sits at its ripple at the cutoff",
          "[filter_synthesis]") {
    for (const int order : {1, 3, 5, 7, 9}) {
        const Design design = makeDesign(FilterFamily::Chebyshev, order, 100e6, 0.5);
        REQUIRE(design.valid);
        CHECK(design.order == order);
        CHECK(s21Db(design, 100e6) == Approx(-0.5).margin(2e-3));
    }
}

TEST_CASE("a Chebyshev design puts the passband edge at its ripple", "[filter_synthesis]") {
    const Design design = makeDesign(FilterFamily::Chebyshev, 3, 100e6, 0.5);
    REQUIRE(design.valid);
    CHECK(design.order == 3);
    CHECK(s21Db(design, 100e6) == Approx(-0.5).margin(1e-3));

    const Metrics m = metrics(design);
    CHECK(m.passband_ripple_db == Approx(0.5).margin(0.02));
    CHECK(m.min_return_loss_db == Approx(9.63).margin(0.15));
    // Odd-order Chebyshev passes DC at unity; the ripple peaks sit at the passband edges.
    CHECK(m.dc_loss_db == Approx(0.0).margin(1e-9));
}

TEST_CASE("an even Chebyshev order is rounded to an odd ladder order with a note",
          "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Chebyshev;
    request.order = 4;
    request.cutoff_Hz = 100e6;
    request.passband_ripple_dB = 0.5;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    CHECK(design.requested_order == 4);
    CHECK(design.order == 5);
    CHECK_FALSE(design.note.empty());
}

TEST_CASE("Bessel prototypes are normalized to -3 dB at the cutoff", "[filter_synthesis]") {
    for (int order = 1; order <= 10; ++order) {
        const Design design = makeDesign(FilterFamily::Bessel, order);
        REQUIRE(design.valid);
        CHECK(design.order == order);
        CHECK(s21Db(design, 100e6) == Approx(-3.0103).margin(2e-3));
    }
}

TEST_CASE("orderForRejection returns the first order that meets the target", "[filter_synthesis]") {
    DesignRequest base;
    base.family = FilterFamily::Butterworth;
    base.order = 1;
    base.cutoff_Hz = 100e6;
    const int order = orderForRejection(base, 200e6, 40.0);
    CHECK(order == 7);

    base.order = order;
    Design meeting = synthesize(base);
    REQUIRE(meeting.valid);
    CHECK(-s21Db(meeting, 200e6) >= 40.0);

    base.order = order - 1;
    const Design missing = synthesize(base);
    REQUIRE(missing.valid);
    CHECK(-s21Db(missing, 200e6) < 40.0);

    base.family = FilterFamily::Chebyshev;
    base.passband_ripple_dB = 0.5;
    const int cheby = orderForRejection(base, 200e6, 40.0);
    CHECK(cheby == 5);
}

TEST_CASE("metrics report the stopband rejection at the requested frequency",
          "[filter_synthesis]") {
    const Design design = makeDesign(FilterFamily::Butterworth, 7);
    REQUIRE(design.valid);
    const Metrics m = metrics(design, 200e6);
    CHECK(m.has_stopband);
    // Order 7 is the first Butterworth order over 40 dB at 2*fc (order 6 reads 36.1 dB).
    CHECK(m.stopband_rejection_db >= 40.0);
    CHECK(m.stopband_rejection_db == Approx(42.14).margin(0.1));
    CHECK_FALSE(metrics(design).has_stopband);
}

TEST_CASE("the exported S2P reloads as a two-port with the designed response",
          "[filter_synthesis]") {
    const Design design = makeDesign(FilterFamily::Chebyshev, 5, 200e6, 0.2);
    REQUIRE(design.valid);
    const std::string text = touchstoneS2P(design);
    REQUIRE(text.find("# Hz S RI R 50") != std::string::npos);

    const auto path = test_temp_paths::kProcessTempRoot.root() / "filter_synthesis.s2p";
    {
        std::ofstream out(path, std::ios::binary);
        REQUIRE(out.good());
        out << text;
    }

    SParameterData data;
    REQUIRE(data.load(path.string()));
    CHECK(data.numPorts() == 2);
    // 401 linear points from DC to 4*cutoff (800 MHz) plus 200 log-spaced points to 20 GHz.
    CHECK(data.freqs().size() == 601);
    CHECK(data.freqs().front() == Approx(0.0));
    CHECK(data.freqs().back() == Approx(20e9).margin(1.0));
    const auto passband_points =
        std::count_if(data.freqs().begin(), data.freqs().end(),
                      [&design](double f) { return f <= design.cutoff_Hz; });
    CHECK(passband_points >= 100);

    const SParameters designed = sParametersAt(design, 200e6);
    // SParameterData stores row-major S11, S12, S21, S22; S21 is index 2.
    const double loaded_s21 = std::abs(data.interpolate(200e6, 2));
    const double loaded_s12 = std::abs(data.interpolate(200e6, 1));
    const double loaded_s11 = std::abs(data.interpolate(200e6, 0));
    CHECK(loaded_s21 == Approx(std::abs(designed.s21)).epsilon(1e-6));
    CHECK(loaded_s12 == Approx(std::abs(designed.s12)).epsilon(1e-6));
    CHECK(loaded_s11 == Approx(std::abs(designed.s11)).epsilon(1e-5));

    // A library-placed filter reads the file's true stopband above 3* cutoff instead of the
    // nearest-edge clamp: 5* cutoff (1 GHz) matches the ladder within interpolation error.
    const double engine_5fc = std::abs(sParametersAt(design, 5.0 * design.cutoff_Hz).s21);
    const double loaded_5fc = std::abs(data.interpolate(5.0 * design.cutoff_Hz, 2));
    CHECK(20.0 * std::log10(loaded_5fc) == Approx(20.0 * std::log10(engine_5fc)).margin(1.0));
}

TEST_CASE("an S2P grid ends at the simulator band when 4*cutoff is above it",
          "[filter_synthesis]") {
    const Design design = makeDesign(FilterFamily::Butterworth, 3, 10e9);
    REQUIRE(design.valid);
    const auto path = test_temp_paths::kProcessTempRoot.root() / "filter_band_edge.s2p";
    {
        std::ofstream out(path, std::ios::binary);
        REQUIRE(out.good());
        out << touchstoneS2P(design);
    }
    SParameterData data;
    REQUIRE(data.load(path.string()));
    CHECK(data.freqs().size() == 401);
    CHECK(data.freqs().back() == Approx(20e9).margin(1.0));
}

TEST_CASE("S-parameters stay physical at the top of the simulator band", "[filter_synthesis]") {
    struct Case {
        FilterFamily family;
        int order;
    };
    for (const Case &test : {Case{FilterFamily::Butterworth, 10}, Case{FilterFamily::Chebyshev, 9},
                             Case{FilterFamily::Bessel, 10}}) {
        const Design design = makeDesign(test.family, test.order);
        REQUIRE(design.valid);
        for (const double frequency_Hz : {15e9, 18.9e9, 20e9}) {
            const SParameters s = sParametersAt(design, frequency_Hz);
            // The ladder is reciprocal: reverse transmission is forward transmission, and
            // neither column may grow beyond a passive network's bound.
            CHECK(std::abs(s.s12 - s.s21) < 1e-15);
            CHECK(std::abs(s.s12) <= 1.0 + 1e-12);
            CHECK(std::abs(s.s11) * std::abs(s.s11) + std::abs(s.s21) * std::abs(s.s21) ==
                  Approx(1.0).margin(1e-12));
            CHECK(std::abs(s.s12) * std::abs(s.s12) + std::abs(s.s22) * std::abs(s.s22) ==
                  Approx(1.0).margin(1e-12));
        }
    }
}

TEST_CASE("invalid requests are refused with a reason", "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Butterworth;
    request.order = 3;
    request.cutoff_Hz = 0.0;
    CHECK_FALSE(synthesize(request).valid);
    CHECK_FALSE(synthesize(request).error.empty());

    request.cutoff_Hz = 100e6;
    request.order = 0;
    CHECK_FALSE(synthesize(request).valid);

    request.order = 11;
    CHECK_FALSE(synthesize(request).valid);

    request.order = 3;
    request.family = FilterFamily::Chebyshev;
    request.passband_ripple_dB = 0.0;
    CHECK_FALSE(synthesize(request).valid);
}

TEST_CASE("the response sweep carries S21, S11, and a finite group delay", "[filter_synthesis]") {
    const Design design = makeDesign(FilterFamily::Bessel, 4);
    REQUIRE(design.valid);
    const auto points = response(design, 300e6, 101);
    REQUIRE(points.size() == 101);
    CHECK(points.front().frequency_Hz == Approx(0.0));
    CHECK(points.back().frequency_Hz == Approx(300e6));
    CHECK(points[50].s21_db < 0.0);
    CHECK(std::isfinite(points[50].group_delay_s));
    CHECK(points[50].group_delay_s > 0.0);
}
