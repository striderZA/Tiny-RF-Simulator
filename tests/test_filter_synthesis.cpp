// UI-free filter synthesis: Butterworth, Chebyshev, and Bessel lowpass ladders,
// their S-parameters and metrics, order selection for a rejection target, and the
// S2P text that must reload through the project's Touchstone reader.
#include "filter_synthesis.h"

#include "s_parameter_data.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <sstream>
#include <string>
#include <utility>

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

TEST_CASE("every supported Chebyshev order sits at its ripple at the cutoff",
          "[filter_synthesis]") {
    for (int order = 1; order <= kMaxOrder; ++order) {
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

TEST_CASE("an even Chebyshev order builds a series-first ladder with an ideal transformer",
          "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Chebyshev;
    request.order = 4;
    request.cutoff_Hz = 100e6;
    request.passband_ripple_dB = 0.5;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    CHECK(design.requested_order == 4);
    CHECK(design.order == 4);
    REQUIRE(design.elements.size() == 5);
    CHECK(design.elements.front().kind == ElementKind::SeriesInductor);
    CHECK(design.elements.back().kind == ElementKind::Transformer);
    const double epsilon = std::sqrt(std::pow(10.0, 0.05) - 1.0);
    CHECK(design.elements.back().value ==
          Approx(std::sqrt(1.0 + epsilon * epsilon) + epsilon).epsilon(1e-9));
    CHECK_FALSE(design.note.empty());

    // Standard even-order Chebyshev: DC and cutoff sit at the ripple bottom, and the
    // stopband follows T_4(Omega) (at Omega=2: 10*log10(1 + eps^2*T_4(2)^2) = -30.6 dB).
    CHECK(s21Db(design, 0.0) == Approx(-0.5).margin(2e-3));
    CHECK(s21Db(design, 100e6) == Approx(-0.5).margin(2e-3));
    CHECK(s21Db(design, 200e6) == Approx(-30.6035).margin(0.05));
    CHECK(metrics(design).passband_variation_db == Approx(0.5).margin(0.03));
    CHECK(metrics(design).dc_loss_db == Approx(0.5).margin(0.01));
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

TEST_CASE("an odd-order elliptic design is equiripple and meets its stopband attenuation",
          "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Elliptic;
    request.order = 5;
    request.cutoff_Hz = 100e6;
    request.passband_ripple_dB = 0.5;
    request.stopband_attenuation_dB = 40.0;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    CHECK(design.order == 5);
    CHECK(design.note.empty());
    REQUIRE_FALSE(design.elements.empty());
    CHECK(design.elements.front().kind == ElementKind::ShuntCapacitor);
    CHECK(std::count_if(design.elements.begin(), design.elements.end(),
                        [](const LadderElement &element) {
                            return element.kind == ElementKind::SeriesParallelTrap;
                        }) == 2);

    CHECK(s21Db(design, 0.0) == Approx(0.0).margin(1e-6));
    CHECK(s21Db(design, 100e6) == Approx(-0.5).margin(2e-3));
    const Metrics m = metrics(design);
    CHECK(m.dc_loss_db == Approx(0.0).margin(1e-9));
    CHECK(m.passband_ripple_db == Approx(0.5));
    CHECK(m.passband_variation_db == Approx(0.5).margin(0.05));
    for (int i = 0; i <= 120; ++i) {
        const double frequency = (1.6e8 + (1.0e9 - 1.6e8) * i / 120.0);
        CHECK(-s21Db(design, frequency) >= 39.8);
    }
}

TEST_CASE("an even-order elliptic design uses the modified equal-termination ladder",
          "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Elliptic;
    request.order = 4;
    request.cutoff_Hz = 100e6;
    request.passband_ripple_dB = 0.5;
    request.stopband_attenuation_dB = 40.0;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    CHECK(design.order == 4);
    CHECK_FALSE(design.note.empty());
    REQUIRE_FALSE(design.elements.empty());
    CHECK(design.elements.front().kind == ElementKind::ShuntCapacitor);
    CHECK(std::count_if(design.elements.begin(), design.elements.end(),
                        [](const LadderElement &element) {
                            return element.kind == ElementKind::Transformer;
                        }) == 0);

    CHECK(s21Db(design, 0.0) == Approx(0.0).margin(1e-6));
    CHECK(s21Db(design, 100e6) == Approx(-0.5).margin(2e-3));
    const Metrics m = metrics(design);
    CHECK(m.dc_loss_db == Approx(0.0).margin(1e-9));
    CHECK(m.passband_ripple_db == Approx(0.5));
    CHECK(m.passband_variation_db == Approx(0.5).margin(0.05));
    for (int i = 0; i <= 120; ++i) {
        const double frequency = (2.0e8 + (1.0e9 - 2.0e8) * i / 120.0);
        CHECK(-s21Db(design, frequency) >= 39.5);
    }
}

TEST_CASE("elliptic requests validate ripple and stopband attenuation", "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Elliptic;
    request.order = 3;
    request.cutoff_Hz = 100e6;
    request.passband_ripple_dB = 0.5;
    request.stopband_attenuation_dB = 40.0;
    CHECK(synthesize(request).valid);

    request.stopband_attenuation_dB = 0.5;
    CHECK_FALSE(synthesize(request).valid);
    request.stopband_attenuation_dB = 0.4;
    CHECK_FALSE(synthesize(request).valid);
    request.stopband_attenuation_dB = 81.0;
    CHECK_FALSE(synthesize(request).valid);
    request.stopband_attenuation_dB = 80.0;
    CHECK(synthesize(request).valid);
    request.stopband_attenuation_dB = 40.0;
    request.passband_ripple_dB = 3.5;
    CHECK_FALSE(synthesize(request).valid);
}

TEST_CASE("every family builds every order for each supported response", "[filter_synthesis]") {
    for (const FilterFamily family : {FilterFamily::Butterworth, FilterFamily::Chebyshev,
                                      FilterFamily::Bessel, FilterFamily::Elliptic}) {
        for (const FilterResponse response :
             {FilterResponse::Lowpass, FilterResponse::Highpass, FilterResponse::Bandpass}) {
            for (int order = 1; order <= kMaxOrder; ++order) {
                DesignRequest request;
                request.family = family;
                request.response = response;
                request.order = order;
                request.cutoff_Hz = 100e6;
                request.low_cutoff_Hz = 100e6;
                request.high_cutoff_Hz = 200e6;
                request.passband_ripple_dB = 0.5;
                request.stopband_attenuation_dB = 40.0;
                const Design design = synthesize(request);
                INFO("family=" << familyName(family) << " response=" << responseName(response)
                               << " order=" << order);
                REQUIRE(design.valid);
                CHECK(design.order == order);
                CHECK_FALSE(design.elements.empty());
                for (const LadderElement &element : design.elements) {
                    CHECK(std::isfinite(element.value));
                    CHECK(element.value > 0.0);
                    if (element.kind == ElementKind::SeriesResonator ||
                        element.kind == ElementKind::ShuntResonator ||
                        element.kind == ElementKind::SeriesParallelTrap) {
                        CHECK(element.secondary_value > 0.0);
                        CHECK(std::isfinite(element.secondary_value));
                    }
                }
                const double probe =
                    response == FilterResponse::Bandpass ? std::sqrt(100e6 * 200e6) : 100e6;
                const SParameters s = sParametersAt(design, probe);
                CHECK(std::abs(s.s12 - s.s21) < 1e-12);
                CHECK(std::abs(s.s21) <= 1.0 + 1e-9);
                CHECK(std::abs(s.s11) * std::abs(s.s11) + std::abs(s.s21) * std::abs(s.s21) ==
                      Approx(1.0).margin(1e-9));
            }
        }
    }
}

TEST_CASE("a highpass Butterworth swaps series and shunt elements", "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Butterworth;
    request.response = FilterResponse::Highpass;
    request.order = 3;
    request.cutoff_Hz = 100e6;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    CHECK(design.response == FilterResponse::Highpass);
    CHECK(design.cutoff_Hz == Approx(100e6));
    REQUIRE(design.elements.size() == 3);
    CHECK(design.elements[0].kind == ElementKind::ShuntInductor);
    CHECK(design.elements[1].kind == ElementKind::SeriesCapacitor);
    CHECK(design.elements[2].kind == ElementKind::ShuntInductor);

    const double omega_c = 2.0 * std::numbers::pi * 100e6;
    CHECK(design.elements[0].value == Approx(50.0 / omega_c).epsilon(1e-9));
    CHECK(design.elements[1].value == Approx(1.0 / (omega_c * 50.0 * 2.0)).epsilon(1e-9));
    CHECK(design.elements[2].value == Approx(50.0 / omega_c).epsilon(1e-9));

    CHECK(std::abs(sParametersAt(design, 0.0).s21) < 1e-12);
    CHECK(s21Db(design, 100e6) == Approx(-3.0103).margin(2e-3));
    CHECK(s21Db(design, 10e9) == Approx(0.0).margin(0.05));

    const Metrics m = metrics(design, 50e6);
    CHECK(std::isinf(m.dc_loss_db));
    CHECK(m.insertion_loss_db == Approx(3.0103).margin(2e-3));
    CHECK(m.passband_variation_db == Approx(3.0103).margin(0.03));
    CHECK(m.min_return_loss_db == Approx(3.0103).margin(0.1));
    CHECK(m.group_delay_frequency_Hz == Approx(100e6));
    CHECK(std::isfinite(m.group_delay_s));
    CHECK(m.group_delay_s > 0.0);
    CHECK(m.has_stopband);
    CHECK(m.stopband_rejection_db == Approx(18.06).margin(0.1));
}

TEST_CASE("a highpass Chebyshev design keeps its passband ripple", "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Chebyshev;
    request.response = FilterResponse::Highpass;
    request.order = 3;
    request.cutoff_Hz = 100e6;
    request.passband_ripple_dB = 0.5;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    CHECK(s21Db(design, 100e6) == Approx(-0.5).margin(2e-3));
    const Metrics m = metrics(design, 50e6);
    CHECK(m.passband_variation_db == Approx(0.5).margin(0.04));
    CHECK(m.min_return_loss_db == Approx(9.63).margin(0.2));
    CHECK(m.stopband_rejection_db > 10.0);
}

TEST_CASE("orderForRejection honours the stopband side of each response", "[filter_synthesis]") {
    DesignRequest base;
    base.family = FilterFamily::Butterworth;
    base.order = 1;
    base.cutoff_Hz = 100e6;

    base.response = FilterResponse::Lowpass;
    CHECK(orderForRejection(base, 200e6, 40.0) == 7);
    CHECK(orderForRejection(base, 50e6, 40.0) == 0);

    base.response = FilterResponse::Highpass;
    CHECK(orderForRejection(base, 50e6, 40.0) == 7);
    CHECK(orderForRejection(base, 200e6, 40.0) == 0);

    base.response = FilterResponse::Bandpass;
    base.low_cutoff_Hz = 100e6;
    base.high_cutoff_Hz = 200e6;
    CHECK(orderForRejection(base, 150e6, 40.0) == 0);
    const int band_order = orderForRejection(base, 50e6, 40.0);
    // 50 MHz is Omega = 3.5 in the 100-200 MHz band; Butterworth order 4 is the first
    // over 40 dB there (order 3 reads 32.6 dB).
    CHECK(band_order == 4);
    base.order = band_order;
    const Design meeting = synthesize(base);
    REQUIRE(meeting.valid);
    CHECK(-s21Db(meeting, 50e6) >= 40.0);
}

TEST_CASE("a bandpass Butterworth builds resonators and is -3 dB at both band edges",
          "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Butterworth;
    request.response = FilterResponse::Bandpass;
    request.order = 3;
    request.low_cutoff_Hz = 100e6;
    request.high_cutoff_Hz = 200e6;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    CHECK(design.response == FilterResponse::Bandpass);
    CHECK(design.low_cutoff_Hz == Approx(100e6));
    CHECK(design.high_cutoff_Hz == Approx(200e6));
    const double f0 = std::sqrt(100e6 * 200e6);
    const double omega0 = 2.0 * std::numbers::pi * f0;
    const double W = (200e6 - 100e6) / f0;
    CHECK(design.cutoff_Hz == Approx(f0));
    REQUIRE(design.elements.size() == 3);
    CHECK(design.elements[0].kind == ElementKind::ShuntResonator);
    CHECK(design.elements[1].kind == ElementKind::SeriesResonator);
    CHECK(design.elements[2].kind == ElementKind::ShuntResonator);
    CHECK(design.elements[0].value == Approx(50.0 * W / omega0).epsilon(1e-9));
    CHECK(design.elements[0].secondary_value == Approx(1.0 / (50.0 * W * omega0)).epsilon(1e-9));
    CHECK(design.elements[1].value == Approx(2.0 * 50.0 / (W * omega0)).epsilon(1e-9));
    CHECK(design.elements[1].secondary_value == Approx(W / (2.0 * 50.0 * omega0)).epsilon(1e-9));

    CHECK(s21Db(design, f0) == Approx(0.0).margin(0.05));
    CHECK(s21Db(design, 100e6) == Approx(-3.0103).margin(3e-3));
    CHECK(s21Db(design, 200e6) == Approx(-3.0103).margin(3e-3));
    CHECK(s21Db(design, 10e6) < -35.0);
    CHECK(s21Db(design, 1e9) < -35.0);

    const Metrics m = metrics(design, 50e6);
    CHECK(std::isinf(m.dc_loss_db));
    CHECK(m.insertion_loss_db == Approx(3.0103).margin(3e-3));
    CHECK(m.passband_variation_db == Approx(3.0103).margin(0.03));
    CHECK(m.min_return_loss_db == Approx(3.0103).margin(0.1));
    CHECK(m.group_delay_frequency_Hz == Approx(f0));
    CHECK(std::isfinite(m.group_delay_s));
    CHECK(m.group_delay_s > 0.0);
    CHECK(m.has_stopband);
    CHECK(m.stopband_rejection_db == Approx(32.646).margin(0.05));
}

TEST_CASE("a bandpass elliptic design transforms its series traps", "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Elliptic;
    request.response = FilterResponse::Bandpass;
    request.order = 3;
    request.low_cutoff_Hz = 100e6;
    request.high_cutoff_Hz = 200e6;
    request.passband_ripple_dB = 0.5;
    request.stopband_attenuation_dB = 40.0;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    REQUIRE(design.elements.size() == 4);
    CHECK(design.elements[0].kind == ElementKind::ShuntResonator);
    CHECK(design.elements[1].kind == ElementKind::SeriesParallelTrap);
    CHECK(design.elements[2].kind == ElementKind::SeriesParallelTrap);
    CHECK(design.elements[3].kind == ElementKind::ShuntResonator);
    for (const LadderElement &element : design.elements) {
        CHECK(std::isfinite(element.value));
        CHECK(std::isfinite(element.secondary_value));
        CHECK(element.value > 0.0);
        CHECK(element.secondary_value > 0.0);
    }
    const double f0 = std::sqrt(100e6 * 200e6);
    CHECK(s21Db(design, f0) == Approx(0.0).margin(0.05));
    CHECK(s21Db(design, 100e6) == Approx(-0.5).margin(3e-3));
    CHECK(s21Db(design, 200e6) == Approx(-0.5).margin(3e-3));
    CHECK(metrics(design, 500e6).stopband_rejection_db >= 35.0);
    CHECK(metrics(design, 20e6).stopband_rejection_db >= 35.0);
}

TEST_CASE("highpass and bandpass S2P exports reload with the designed response",
          "[filter_synthesis]") {
    struct Case {
        FilterFamily family;
        FilterResponse response;
        int order;
    };
    for (const Case &test : {Case{FilterFamily::Butterworth, FilterResponse::Highpass, 3},
                             Case{FilterFamily::Chebyshev, FilterResponse::Highpass, 4},
                             Case{FilterFamily::Butterworth, FilterResponse::Bandpass, 3},
                             Case{FilterFamily::Elliptic, FilterResponse::Bandpass, 4}}) {
        DesignRequest request;
        request.family = test.family;
        request.response = test.response;
        request.order = test.order;
        request.cutoff_Hz = 100e6;
        request.low_cutoff_Hz = 100e6;
        request.high_cutoff_Hz = 200e6;
        request.passband_ripple_dB = 0.5;
        request.stopband_attenuation_dB = 40.0;
        const Design design = synthesize(request);
        REQUIRE(design.valid);
        const std::string text = touchstoneS2P(design);
        REQUIRE(text.find("# Hz S RI R 50") != std::string::npos);

        const auto path = test_temp_paths::kProcessTempRoot.root() /
                          ("filter_synthesis_" + std::string(responseName(test.response)) + ".s2p");
        {
            std::ofstream out(path, std::ios::binary);
            REQUIRE(out.good());
            out << text;
        }
        SParameterData data;
        REQUIRE(data.load(path.string()));
        CHECK(data.numPorts() == 2);
        CHECK(data.freqs().front() == Approx(0.0));
        CHECK(data.freqs().back() == Approx(20e9).margin(1.0));
        CHECK(data.freqs().size() > 401);
        const double probe =
            test.response == FilterResponse::Bandpass ? std::sqrt(100e6 * 200e6) : 100e6;
        const SParameters designed = sParametersAt(design, probe);
        const double loaded_s21 = std::abs(data.interpolate(probe, 2));
        const double loaded_s12 = std::abs(data.interpolate(probe, 1));
        const double loaded_s11 = std::abs(data.interpolate(probe, 0));
        CHECK(loaded_s21 == Approx(std::abs(designed.s21)).epsilon(2e-3));
        CHECK(loaded_s12 == Approx(std::abs(designed.s12)).epsilon(2e-3));
        CHECK(loaded_s11 == Approx(std::abs(designed.s11)).margin(5e-3));
    }
}

TEST_CASE("elliptic synthesis holds its ripple and DC across orders and specifications",
          "[filter_synthesis]") {
    for (int order = 1; order <= kMaxOrder; ++order) {
        for (const double ripple : {0.1, 1.0, 2.0}) {
            for (const double attenuation : {30.0, 80.0}) {
                if (attenuation <= ripple + 1.0)
                    continue;
                DesignRequest request;
                request.family = FilterFamily::Elliptic;
                request.order = order;
                request.cutoff_Hz = 100e6;
                request.passband_ripple_dB = ripple;
                request.stopband_attenuation_dB = attenuation;
                const Design design = synthesize(request);
                INFO("order=" << order << " ripple=" << ripple << " As=" << attenuation
                              << " error=" << design.error);
                REQUIRE(design.valid);
                CHECK(s21Db(design, 0.0) == Approx(0.0).margin(1e-6));
                CHECK(s21Db(design, 100e6) == Approx(-ripple).margin(2e-3));
                const Metrics m = metrics(design);
                CHECK(m.passband_variation_db == Approx(ripple).margin(0.05));
                CHECK(m.passband_ripple_db == Approx(ripple));
            }
        }
    }
}

TEST_CASE("a narrow bandpass S2P is dense enough to keep its passband edges",
          "[filter_synthesis]") {
    DesignRequest request;
    request.family = FilterFamily::Butterworth;
    request.response = FilterResponse::Bandpass;
    request.order = 4;
    request.low_cutoff_Hz = 1.0e9;
    request.high_cutoff_Hz = 1.01e9;
    const Design design = synthesize(request);
    REQUIRE(design.valid);
    const std::string text = touchstoneS2P(design);
    const auto path = test_temp_paths::kProcessTempRoot.root() / "filter_synthesis_narrow_bpf.s2p";
    {
        std::ofstream out(path, std::ios::binary);
        REQUIRE(out.good());
        out << text;
    }
    SParameterData data;
    REQUIRE(data.load(path.string()));
    std::size_t in_band = 0;
    for (double frequency : data.freqs()) {
        if (frequency >= 1.0e9 && frequency <= 1.01e9)
            ++in_band;
    }
    CHECK(in_band >= 80);
    for (const double edge : {1.0e9, 1.01e9}) {
        const double loaded_s21 = std::abs(data.interpolate(edge, 2));
        CHECK(loaded_s21 == Approx(std::abs(sParametersAt(design, edge).s21)).epsilon(1e-3));
        CHECK(20.0 * std::log10(loaded_s21) == Approx(-3.0103).margin(0.05));
    }
}

TEST_CASE("highpass and bandpass metrics match the prototype passband", "[filter_synthesis]") {
    for (const FilterFamily family : {FilterFamily::Butterworth, FilterFamily::Chebyshev,
                                      FilterFamily::Bessel, FilterFamily::Elliptic}) {
        const double ripple =
            (family == FilterFamily::Chebyshev || family == FilterFamily::Elliptic) ? 0.5 : 0.0;
        const double expected_variation = ripple > 0.0 ? ripple : 3.0103;
        const double expected_edge_loss = ripple > 0.0 ? ripple : 3.0103;
        for (const FilterResponse response : {FilterResponse::Highpass, FilterResponse::Bandpass}) {
            for (int order = 1; order <= kMaxOrder; ++order) {
                DesignRequest request;
                request.family = family;
                request.response = response;
                request.order = order;
                request.cutoff_Hz = 100e6;
                request.low_cutoff_Hz = 100e6;
                request.high_cutoff_Hz = 200e6;
                request.passband_ripple_dB = 0.5;
                request.stopband_attenuation_dB = 40.0;
                const Design design = synthesize(request);
                INFO("family=" << familyName(family) << " response=" << responseName(response)
                               << " order=" << order << " error=" << design.error);
                REQUIRE(design.valid);
                const Metrics m = metrics(design);
                CHECK(m.insertion_loss_db == Approx(expected_edge_loss).margin(0.03));
                CHECK(m.passband_variation_db == Approx(expected_variation).margin(0.08));
                CHECK(m.min_return_loss_db > 0.0);
                CHECK(std::isfinite(m.group_delay_s));
                CHECK(m.group_delay_s > 0.0);
            }
        }
    }
}

TEST_CASE("elliptic highpass and bandpass designs have a passive DC reflection",
          "[filter_synthesis]") {
    for (const FilterResponse filter_response :
         {FilterResponse::Highpass, FilterResponse::Bandpass}) {
        for (int order = 1; order <= kMaxOrder; ++order) {
            DesignRequest request;
            request.family = FilterFamily::Elliptic;
            request.response = filter_response;
            request.order = order;
            request.cutoff_Hz = 100e6;
            request.low_cutoff_Hz = 100e6;
            request.high_cutoff_Hz = 200e6;
            request.passband_ripple_dB = 0.5;
            request.stopband_attenuation_dB = 40.0;
            const Design design = synthesize(request);
            INFO("response=" << responseName(filter_response) << " order=" << order
                             << " error=" << design.error);
            REQUIRE(design.valid);

            const SParameters dc = sParametersAt(design, 0.0);
            CHECK(std::abs(dc.s21) == Approx(0.0).margin(1e-12));
            CHECK(std::abs(dc.s12) == Approx(0.0).margin(1e-12));
            CHECK(std::abs(dc.s11) == Approx(1.0).margin(1e-9));
            CHECK(std::abs(dc.s11) * std::abs(dc.s11) + std::abs(dc.s21) * std::abs(dc.s21) ==
                  Approx(1.0).margin(1e-9));

            const auto points = response(design, 3.0 * design.cutoff_Hz, 401);
            REQUIRE(points.size() == 401);
            CHECK(std::isfinite(points.front().s11_db));
            CHECK(points.front().s11_db == Approx(0.0).margin(1e-6));

            const std::string text = touchstoneS2P(design, 1e9);
            std::istringstream in(text);
            std::string line;
            while (std::getline(in, line)) {
                if (line.empty() || line[0] == '!' || line[0] == '#')
                    continue;
                break;
            }
            std::istringstream row(line);
            double fields[9] = {};
            for (double &field : fields)
                row >> field;
            CHECK(fields[0] == Approx(0.0));
            CHECK(std::hypot(fields[1], fields[2]) == Approx(1.0).margin(1e-9));
            CHECK(std::hypot(fields[3], fields[4]) == Approx(0.0).margin(1e-12));
        }
    }
}

TEST_CASE("valid elliptic designs meet their requested passband ripple", "[filter_synthesis]") {
    for (const int order : {7, 8, 9, 10}) {
        for (const auto [ripple, attenuation] :
             {std::pair{3.0, 10.0}, std::pair{3.0, 4.0}, std::pair{0.5, 3.0}, std::pair{1.0, 4.0},
              std::pair{2.0, 10.0}, std::pair{2.0, 3.0}}) {
            if (attenuation <= ripple)
                continue;
            DesignRequest request;
            request.family = FilterFamily::Elliptic;
            request.order = order;
            request.cutoff_Hz = 100e6;
            request.passband_ripple_dB = ripple;
            request.stopband_attenuation_dB = attenuation;
            const Design design = synthesize(request);
            INFO("order=" << order << " ripple=" << ripple << " As=" << attenuation
                          << " error=" << design.error);
            if (!design.valid)
                continue;
            const Metrics m = metrics(design);
            CHECK(m.insertion_loss_db == Approx(ripple).margin(0.03));
            CHECK(m.passband_variation_db == Approx(ripple).margin(0.05));
        }
    }

    // Broader grid: every valid lowpass design keeps its cutoff loss and passband
    // variation at the requested ripple.
    for (int order = 1; order <= kMaxOrder; ++order) {
        for (const double ripple : {0.01, 0.1, 0.5, 1.0, 2.0, 3.0}) {
            for (const double attenuation : {1.0, 2.0, 3.0, 4.5, 10.0, 20.0, 40.0, 80.0}) {
                if (attenuation <= ripple)
                    continue;
                DesignRequest request;
                request.family = FilterFamily::Elliptic;
                request.order = order;
                request.cutoff_Hz = 100e6;
                request.passband_ripple_dB = ripple;
                request.stopband_attenuation_dB = attenuation;
                const Design design = synthesize(request);
                if (!design.valid)
                    continue;
                const auto points = response(design, design.cutoff_Hz, 401);
                double low = points.front().s21_db;
                double high = points.front().s21_db;
                for (const auto &point : points) {
                    low = std::min(low, point.s21_db);
                    high = std::max(high, point.s21_db);
                }
                INFO("order=" << order << " ripple=" << ripple << " As=" << attenuation);
                CHECK(-points.back().s21_db == Approx(ripple).margin(0.03));
                CHECK(high - low == Approx(ripple).margin(0.05));
                CHECK(high == Approx(0.0).margin(0.05));
            }
        }
    }
}
