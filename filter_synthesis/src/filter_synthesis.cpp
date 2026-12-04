#include "filter_synthesis.h"

#include "group_delay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

namespace filter_synthesis {
namespace {

constexpr double kMaxCutoff_Hz = 20e9;
constexpr double kMinRipple_dB = 0.01;
constexpr double kMaxRipple_dB = 3.0;
constexpr int kMetricsSamples = 2001;
constexpr double kS2pPassbandMultiple = 4.0;
constexpr int kS2pPassbandSamples = 401;
constexpr int kS2pStopbandSamples = 200;

// Normalized shunt-first prototype element values (1 ohm, 1 rad/s). Bessel values are the
// standard maximally-flat-group-delay prototypes, normalized to -3 dB at 1 rad/s; they are
// asymmetric, so unlike the odd-order Butterworth and Chebyshev cases the list cannot be
// mirrored.
const double kBesselValues[kMaxOrder][kMaxOrder] = {
    {2.0000},
    {0.5760, 2.1480},
    {0.3374, 0.9705, 2.2034},
    {0.2334, 0.6725, 1.0815, 2.2404},
    {0.1743, 0.5072, 0.8040, 1.1110, 2.2582},
    {0.1365, 0.4002, 0.6392, 0.8538, 1.1126, 2.2645},
    {0.1106, 0.3259, 0.5249, 0.7020, 0.8690, 1.1052, 2.2659},
    {0.0919, 0.2719, 0.4409, 0.5936, 0.7303, 0.8695, 1.0956, 2.2656},
    {0.0780, 0.2313, 0.3770, 0.5108, 0.6306, 0.7407, 0.8639, 1.0863, 2.2649},
    {0.0672, 0.1998, 0.3270, 0.4454, 0.5528, 0.6493, 0.7420, 0.8561, 1.0781, 2.2641},
};

std::vector<double> butterworthValues(int order) {
    std::vector<double> values(static_cast<std::size_t>(order));
    for (int k = 1; k <= order; ++k) {
        values[static_cast<std::size_t>(k - 1)] =
            2.0 * std::sin((2.0 * k - 1.0) * std::numbers::pi / (2.0 * order));
    }
    return values;
}

// Chebyshev type I prototype (Matthaei recurrence). Only odd orders are valid for an
// equal-termination lowpass ladder: at DC a lowpass ladder is a through connection, so
// |S11(0)| = 0, while an even-order equiripple Chebyshev passband has |S11(0)| > 0.
std::vector<double> chebyshevValues(int order, double ripple_db) {
    const double epsilon = std::sqrt(std::pow(10.0, ripple_db / 10.0) - 1.0);
    const double gamma = std::sinh(std::asinh(1.0 / epsilon) / order);
    std::vector<double> a(static_cast<std::size_t>(order));
    std::vector<double> b(static_cast<std::size_t>(std::max(0, order - 1)));
    for (int k = 1; k <= order; ++k) {
        a[static_cast<std::size_t>(k - 1)] =
            std::sin((2.0 * k - 1.0) * std::numbers::pi / (2.0 * order));
    }
    for (int k = 1; k <= order - 1; ++k) {
        const double s = std::sin(k * std::numbers::pi / order);
        b[static_cast<std::size_t>(k - 1)] = gamma * gamma + s * s;
    }
    // b_k = gamma^2 + sin^2(k*pi/n), with gamma = sinh(asinh(1/epsilon)/n).
    std::vector<double> g(static_cast<std::size_t>(order));
    g[0] = 2.0 * a[0] / gamma;
    for (int k = 2; k <= order; ++k) {
        g[static_cast<std::size_t>(k - 1)] =
            4.0 * a[static_cast<std::size_t>(k - 2)] * a[static_cast<std::size_t>(k - 1)] /
            (b[static_cast<std::size_t>(k - 2)] * g[static_cast<std::size_t>(k - 2)]);
    }
    return g;
}

double toDb(double magnitude) { return 20.0 * std::log10(std::max(magnitude, 1e-300)); }

std::vector<double> linearFrequencies(double stop_Hz, int points) {
    std::vector<double> frequencies(static_cast<std::size_t>(points));
    for (int i = 0; i < points; ++i) {
        frequencies[static_cast<std::size_t>(i)] = stop_Hz * i / (points - 1);
    }
    return frequencies;
}

// S2P grid: dense and linear through the passband and transition, then log-spaced so a
// placed filter keeps resolving the stopband all the way to the simulator's upper edge.
std::vector<double> s2pFrequencies(const Design &design, double max_Hz) {
    std::vector<double> frequencies;
    frequencies.reserve(kS2pPassbandSamples + kS2pStopbandSamples);
    const double pass_end = std::min(kS2pPassbandMultiple * design.cutoff_Hz, max_Hz);
    for (int i = 0; i < kS2pPassbandSamples; ++i) {
        frequencies.push_back(pass_end * i / (kS2pPassbandSamples - 1));
    }
    if (max_Hz > pass_end && pass_end > 0.0) {
        for (int i = 1; i <= kS2pStopbandSamples; ++i) {
            const double t = static_cast<double>(i) / kS2pStopbandSamples;
            frequencies.push_back(pass_end * std::pow(max_Hz / pass_end, t));
        }
        frequencies.back() = max_Hz;
    }
    return frequencies;
}

// Scattering matrix of a two-port. A series inductor and a shunt capacitor are reciprocal
// and symmetric, so their S12 equals their S21. Cascading scattering matrices keeps every
// intermediate bounded; an ABCD cascade lets A, B, C, and D grow without bound and then
// cancels them in S12 = 2(AD-BC)/denominator, which loses all significance for a high-order
// ladder far in the stopband.
struct Scatter {
    std::complex<double> s11{0.0, 0.0};
    std::complex<double> s12{0.0, 0.0};
    std::complex<double> s21{0.0, 0.0};
    std::complex<double> s22{0.0, 0.0};
};

Scatter cascade(const Scatter &left, const Scatter &right) {
    const std::complex<double> denominator = 1.0 - left.s22 * right.s11;
    if (std::abs(denominator) == 0.0)
        return {};
    Scatter out;
    out.s11 = left.s11 + left.s12 * right.s11 * left.s21 / denominator;
    out.s12 = left.s12 * right.s12 / denominator;
    out.s21 = right.s21 * left.s21 / denominator;
    out.s22 = right.s22 + right.s21 * left.s22 * right.s12 / denominator;
    return out;
}

Scatter cascade(const Design &design, double frequency_Hz) {
    const std::complex<double> jw{0.0, 2.0 * std::numbers::pi * frequency_Hz};
    const double z0 = design.impedance_ohm;
    // A through connection starts the chain.
    Scatter total;
    total.s12 = 1.0;
    total.s21 = 1.0;
    for (const LadderElement &element : design.elements) {
        const std::complex<double> impedance = jw * element.value;
        Scatter stage;
        if (element.kind == ElementKind::SeriesInductor) {
            stage.s11 = impedance / (2.0 * z0 + impedance);
            stage.s22 = stage.s11;
            stage.s12 = 2.0 * z0 / (2.0 * z0 + impedance);
            stage.s21 = stage.s12;
        } else {
            const std::complex<double> admittance = impedance;
            stage.s11 = -admittance * z0 / (2.0 + admittance * z0);
            stage.s22 = stage.s11;
            stage.s12 = 2.0 / (2.0 + admittance * z0);
            stage.s21 = stage.s12;
        }
        total = cascade(total, stage);
    }
    return total;
}

bool finitePositive(double value) { return std::isfinite(value) && value > 0.0; }

} // namespace

const char *familyName(FilterFamily family) {
    switch (family) {
    case FilterFamily::Butterworth:
        return "Butterworth";
    case FilterFamily::Chebyshev:
        return "Chebyshev";
    case FilterFamily::Bessel:
        return "Bessel";
    }
    return "Butterworth";
}

Design synthesize(const DesignRequest &request) {
    Design design;
    design.requested_order = request.order;
    design.family = request.family;
    design.cutoff_Hz = request.cutoff_Hz;
    design.impedance_ohm = request.impedance_ohm;
    design.passband_ripple_dB = request.passband_ripple_dB;

    if (!finitePositive(request.cutoff_Hz) || request.cutoff_Hz > kMaxCutoff_Hz) {
        design.error = "Cutoff must be greater than 0 Hz and at most 20 GHz.";
        return design;
    }
    if (!finitePositive(request.impedance_ohm)) {
        design.error = "Port impedance must be greater than 0 ohm.";
        return design;
    }
    if (request.order < 1 || request.order > kMaxOrder) {
        design.error = "Order must be between 1 and 10.";
        return design;
    }
    if (request.family == FilterFamily::Chebyshev &&
        (!std::isfinite(request.passband_ripple_dB) || request.passband_ripple_dB < kMinRipple_dB ||
         request.passband_ripple_dB > kMaxRipple_dB)) {
        design.error = "Chebyshev passband ripple must be between 0.01 and 3 dB.";
        return design;
    }

    int order = request.order;
    if (request.family == FilterFamily::Chebyshev && order % 2 == 0) {
        order = order < kMaxOrder ? order + 1 : order - 1;
        design.note = "Chebyshev order " + std::to_string(request.order) +
                      " is not supported: an equal-termination lowpass ladder cannot have an "
                      "even-order equiripple passband. Using order " +
                      std::to_string(order) + ".";
    }

    std::vector<double> values;
    switch (request.family) {
    case FilterFamily::Butterworth:
        values = butterworthValues(order);
        break;
    case FilterFamily::Chebyshev:
        values = chebyshevValues(order, request.passband_ripple_dB);
        break;
    case FilterFamily::Bessel:
        values.assign(kBesselValues[order - 1], kBesselValues[order - 1] + order);
        break;
    }

    const double omega_c = 2.0 * std::numbers::pi * request.cutoff_Hz;
    design.elements.reserve(values.size());
    for (int k = 0; k < order; ++k) {
        LadderElement element;
        element.normalized_value = values[static_cast<std::size_t>(k)];
        if (k % 2 == 0) {
            element.kind = ElementKind::ShuntCapacitor;
            element.value = element.normalized_value / (request.impedance_ohm * omega_c);
        } else {
            element.kind = ElementKind::SeriesInductor;
            element.value = element.normalized_value * request.impedance_ohm / omega_c;
        }
        design.elements.push_back(element);
    }

    design.order = order;
    design.valid = true;
    return design;
}

SParameters sParametersAt(const Design &design, double frequency_Hz) {
    SParameters result;
    if (!design.valid || !std::isfinite(frequency_Hz) || frequency_Hz < 0.0)
        return result;

    const Scatter scatter = cascade(design, frequency_Hz);
    result.s11 = scatter.s11;
    result.s12 = scatter.s12;
    result.s21 = scatter.s21;
    result.s22 = scatter.s22;
    return result;
}

std::vector<ResponsePoint> response(const Design &design, double stop_Hz, int points) {
    if (!design.valid || !finitePositive(stop_Hz) || points < 2)
        return {};

    const auto frequencies = linearFrequencies(stop_Hz, points);
    std::vector<ResponsePoint> out(static_cast<std::size_t>(points));
    std::vector<double> phase_deg(static_cast<std::size_t>(points), 0.0);
    for (int i = 0; i < points; ++i) {
        const SParameters s = sParametersAt(design, frequencies[static_cast<std::size_t>(i)]);
        auto &point = out[static_cast<std::size_t>(i)];
        point.frequency_Hz = frequencies[static_cast<std::size_t>(i)];
        point.s21_db = toDb(std::abs(s.s21));
        point.s11_db = std::abs(s.s11) > 0.0 ? toDb(std::abs(s.s11))
                                             : -std::numeric_limits<double>::infinity();
        phase_deg[static_cast<std::size_t>(i)] = std::arg(s.s21) * 180.0 / std::numbers::pi;
    }
    const auto delays = rf_dsp::groupDelaySeconds(frequencies, phase_deg);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i].group_delay_s = delays[i];
    return out;
}

Metrics metrics(const Design &design, double stopband_Hz) {
    Metrics out;
    if (!design.valid)
        return out;

    const auto passband = response(design, design.cutoff_Hz, kMetricsSamples);
    if (passband.empty())
        return out;

    std::vector<double> frequencies;
    std::vector<double> s21_db;
    std::vector<double> s11_db;
    frequencies.reserve(passband.size());
    s21_db.reserve(passband.size());
    s11_db.reserve(passband.size());
    double max_s11_db = -std::numeric_limits<double>::infinity();
    for (const auto &point : passband) {
        frequencies.push_back(point.frequency_Hz);
        s21_db.push_back(point.s21_db);
        s11_db.push_back(point.s11_db);
        if (std::isfinite(point.s11_db))
            max_s11_db = std::max(max_s11_db, point.s11_db);
    }
    // A lossless ladder reads 0 dB at DC; write +0 so the panel never shows "-0.000".
    out.dc_loss_db = 0.0 - s21_db.front();
    out.insertion_loss_db = -s21_db.back();
    out.passband_variation_db = rf_dsp::bandRippleDb(s21_db, frequencies, 0.0, design.cutoff_Hz);
    out.passband_ripple_db =
        design.family == FilterFamily::Chebyshev ? design.passband_ripple_dB : 0.0;
    out.min_return_loss_db = -max_s11_db;
    out.group_delay_s = passband.front().group_delay_s;

    if (stopband_Hz > 0.0 && std::isfinite(stopband_Hz)) {
        out.has_stopband = true;
        out.stopband_rejection_db = -toDb(std::abs(sParametersAt(design, stopband_Hz).s21));
    }
    return out;
}

int orderForRejection(const DesignRequest &request, double stopband_Hz, double rejection_db) {
    if (!finitePositive(stopband_Hz) || stopband_Hz <= request.cutoff_Hz ||
        !std::isfinite(rejection_db) || rejection_db <= 0.0) {
        return 0;
    }
    for (int order = 1; order <= kMaxOrder; ++order) {
        if (request.family == FilterFamily::Chebyshev && order % 2 == 0)
            continue;
        DesignRequest candidate = request;
        candidate.order = order;
        const Design design = synthesize(candidate);
        if (!design.valid)
            continue;
        const double rejection = -toDb(std::abs(sParametersAt(design, stopband_Hz).s21));
        if (rejection >= rejection_db)
            return order;
    }
    return 0;
}

std::string touchstoneS2P(const Design &design, double max_Hz) {
    if (!design.valid || !finitePositive(max_Hz))
        return {};

    std::string text;
    char line[512];
    std::snprintf(line, sizeof(line),
                  "! Synthesized %s lowpass, order %d, cutoff %.12g Hz, %.12g ohm\n",
                  familyName(design.family), design.order, design.cutoff_Hz, design.impedance_ohm);
    text += line;
    std::snprintf(line, sizeof(line), "# Hz S RI R %.12g\n", design.impedance_ohm);
    text += line;

    const auto frequencies = s2pFrequencies(design, max_Hz);
    for (const double frequency : frequencies) {
        const SParameters s = sParametersAt(design, frequency);
        std::snprintf(line, sizeof(line), "%.12g %.12g %.12g %.12g %.12g %.12g %.12g %.12g %.12g\n",
                      frequency, s.s11.real(), s.s11.imag(), s.s21.real(), s.s21.imag(),
                      s.s12.real(), s.s12.imag(), s.s22.real(), s.s22.imag());
        text += line;
    }
    return text;
}

} // namespace filter_synthesis
