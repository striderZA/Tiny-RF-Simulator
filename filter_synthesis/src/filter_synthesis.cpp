#include "filter_synthesis.h"

#include "group_delay.h"

#include <algorithm>
#include <cmath>
#include <complex>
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
constexpr double kMaxStopbandAttenuation_dB = 80.0;
constexpr int kMetricsSamples = 2001;
constexpr double kS2pPassbandMultiple = 4.0;
constexpr int kS2pPassbandSamples = 401;
constexpr int kS2pStopbandSamples = 200;
constexpr int kS2pBandpassLowerSamples = 100;
constexpr double kPi = std::numbers::pi;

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
            2.0 * std::sin((2.0 * k - 1.0) * kPi / (2.0 * order));
    }
    return values;
}

// Chebyshev type I prototype (Matthaei recurrence). Odd orders give the equal-termination
// shunt-first ladder. Even orders give the standard series-first ladder whose natural load
// resistance is g_{n+1} = (sqrt(1 + eps^2) + eps)^2; an ideal transformer at the load maps
// that unequal termination to the port impedance.
std::vector<double> chebyshevValues(int order, double ripple_db) {
    const double epsilon = std::sqrt(std::pow(10.0, ripple_db / 10.0) - 1.0);
    const double gamma = std::sinh(std::asinh(1.0 / epsilon) / order);
    std::vector<double> a(static_cast<std::size_t>(order));
    std::vector<double> b(static_cast<std::size_t>(std::max(0, order - 1)));
    for (int k = 1; k <= order; ++k) {
        a[static_cast<std::size_t>(k - 1)] = std::sin((2.0 * k - 1.0) * kPi / (2.0 * order));
    }
    for (int k = 1; k <= order - 1; ++k) {
        const double s = std::sin(k * kPi / order);
        b[static_cast<std::size_t>(k - 1)] = gamma * gamma + s * s;
    }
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
// Bandpass designs use a dense linear span around the passband and log-spaced stopbands.
std::vector<double> s2pFrequencies(const Design &design, double max_Hz) {
    if (design.response != FilterResponse::Bandpass) {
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

    std::vector<double> frequencies;
    const double low = design.low_cutoff_Hz;
    const double high = design.high_cutoff_Hz;
    const double center = std::sqrt(low * high);
    const double half = high - low;
    double dense_start = std::max(0.0, center - 2.0 * half);
    double dense_end = std::min(max_Hz, center + 2.0 * half);
    if (dense_end <= dense_start) {
        frequencies = linearFrequencies(max_Hz, kS2pPassbandSamples);
        return frequencies;
    }
    if (dense_start > 0.0) {
        frequencies.push_back(0.0);
        const double low_min = std::max(1.0, dense_start * 1e-3);
        if (dense_start > low_min) {
            for (int i = 0; i < kS2pBandpassLowerSamples; ++i) {
                const double t = static_cast<double>(i) / kS2pBandpassLowerSamples;
                frequencies.push_back(low_min * std::pow(dense_start / low_min, t));
            }
        }
    }
    for (int i = 0; i < kS2pPassbandSamples; ++i) {
        const double t = static_cast<double>(i) / (kS2pPassbandSamples - 1);
        frequencies.push_back(dense_start + (dense_end - dense_start) * t);
    }
    if (max_Hz > dense_end && dense_end > 0.0) {
        for (int i = 1; i <= kS2pStopbandSamples; ++i) {
            const double t = static_cast<double>(i) / kS2pStopbandSamples;
            frequencies.push_back(dense_end * std::pow(max_Hz / dense_end, t));
        }
        frequencies.back() = max_Hz;
    }
    return frequencies;
}

// ---------------------------------------------------------------------------------------
// Prototype branches (1 ohm / 1 rad/s) and elliptic prototype synthesis.
// ---------------------------------------------------------------------------------------

enum class ProtoKind { SeriesInductor, ShuntCapacitor, SeriesParallelTrap, Transformer };

struct ProtoBranch {
    ProtoKind kind = ProtoKind::ShuntCapacitor;
    double a = 0.0; // inductance/capacitance/turns ratio
    double b = 0.0; // capacitance for SeriesParallelTrap
};

// Elliptic synthesis uses extended precision: at low selectivity the elliptic modulus sits
// extremely close to 1, and double precision loses the small complement that places the
// poles, zeros, and reflection zeros near the cutoff.
using HighPrec = long double;
using hcd = std::complex<HighPrec>;
using Poly = std::vector<HighPrec>; // descending powers of s
using cd = std::complex<double>;
constexpr HighPrec kPiHigh = std::numbers::pi_v<HighPrec>;

void trimPoly(Poly &p) {
    HighPrec scale = 1.0L;
    for (HighPrec value : p)
        scale = std::max(scale, std::abs(value));
    const HighPrec tolerance = 1e-12L * scale;
    std::size_t start = 0;
    while (start + 1 < p.size() && std::abs(p[start]) <= tolerance)
        ++start;
    if (start > 0)
        p.erase(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(start));
}

Poly polyAdd(const Poly &a, const Poly &b, HighPrec b_scale = 1.0L) {
    const std::size_t n = std::max(a.size(), b.size());
    Poly out(n, 0.0L);
    for (std::size_t i = 0; i < a.size(); ++i)
        out[n - a.size() + i] += a[i];
    for (std::size_t i = 0; i < b.size(); ++i)
        out[n - b.size() + i] += b_scale * b[i];
    trimPoly(out);
    return out;
}

Poly polyMul(const Poly &a, const Poly &b) {
    if (a.empty() || b.empty())
        return {};
    Poly out(a.size() + b.size() - 1, 0.0L);
    for (std::size_t i = 0; i < a.size(); ++i) {
        for (std::size_t j = 0; j < b.size(); ++j)
            out[i + j] += a[i] * b[j];
    }
    trimPoly(out);
    return out;
}

Poly polyScale(const Poly &p, HighPrec scale) {
    Poly out = p;
    for (HighPrec &value : out)
        value *= scale;
    trimPoly(out);
    return out;
}

Poly polyTimesS(const Poly &p) {
    Poly out = p;
    out.push_back(0.0L);
    return out;
}

hcd polyEvalC(const Poly &p, hcd x) {
    hcd value(0.0L, 0.0L);
    for (HighPrec coeff : p)
        value = value * x + coeff;
    return value;
}

// Exact division by s^2 + w2. The remainder is ignored at the exact transmission zeros.
Poly divideByS2PlusW2(const Poly &num, HighPrec w2) {
    Poly rem = num;
    if (rem.size() < 3)
        return {};
    const std::size_t quotient_size = rem.size() - 2;
    Poly quotient(quotient_size, 0.0L);
    for (std::size_t i = 0; i < quotient_size; ++i) {
        const HighPrec coeff = rem[i];
        quotient[i] = coeff;
        rem[i] = 0.0L;
        if (i + 2 < rem.size())
            rem[i + 2] -= coeff * w2;
    }
    trimPoly(quotient);
    return quotient;
}

Poly buildMonicFromPoles(const std::vector<hcd> &poles) {
    Poly p{1.0L};
    for (const hcd &root : poles) {
        if (std::abs(root.imag()) < 1e-12L) {
            p = polyMul(p, Poly{1.0L, -root.real()});
        } else if (root.imag() > 0.0L) {
            p = polyMul(p, Poly{1.0L, -2.0L * root.real(), std::norm(root)});
        }
    }
    return p;
}

Poly buildMonicFromTransmissionZeros(const std::vector<HighPrec> &frequencies) {
    Poly p{1.0L};
    for (HighPrec frequency : frequencies) {
        if (frequency > 0.0L)
            p = polyMul(p, Poly{1.0L, 0.0L, frequency * frequency});
    }
    return p;
}

// Landen-transformed Jacobi elliptic functions with normalized argument u (u*K).
constexpr int kLandenSteps = 64;

int landenModuli(HighPrec k, HighPrec *v) {
    int count = 0;
    HighPrec kk = k;
    for (int i = 0; i < kLandenSteps && kk > 1e-24L; ++i) {
        const HighPrec kp = std::sqrt(std::max(0.0L, (1.0L - kk) * (1.0L + kk)));
        kk = kk / (1.0L + kp);
        kk *= kk;
        v[count++] = kk;
    }
    return count;
}

hcd cdeNormalized(hcd u, HighPrec k) {
    HighPrec v[kLandenSteps];
    const int n = landenModuli(k, v);
    hcd w = std::cos(u * (kPiHigh / 2.0L));
    for (int i = n - 1; i >= 0; --i)
        w = w * (1.0L + v[i]) / (1.0L + v[i] * w * w);
    return w;
}

hcd sneNormalized(hcd u, HighPrec k) {
    HighPrec v[kLandenSteps];
    const int n = landenModuli(k, v);
    hcd w = std::sin(u * (kPiHigh / 2.0L));
    for (int i = n - 1; i >= 0; --i)
        w = w * (1.0L + v[i]) / (1.0L + v[i] * w * w);
    return w;
}

hcd acdeNormalized(hcd w, HighPrec k) {
    HighPrec v[kLandenSteps];
    const int n = landenModuli(k, v);
    for (int i = 0; i < n; ++i) {
        const HighPrec v1 = (i == 0) ? k : v[i - 1];
        const hcd s = std::sqrt(hcd(1.0L, 0.0L) - w * w * (v1 * v1));
        w = w / (hcd(1.0L, 0.0L) + s) * (2.0L / (1.0L + v[i]));
    }
    return std::acos(w) * (2.0L / kPiHigh);
}

hcd asneNormalized(hcd w, HighPrec k) { return hcd(1.0L, 0.0L) - acdeNormalized(w, k); }

// K(k) via the arithmetic-geometric mean, written with (1-k)(1+k) so a modulus near 1
// keeps its small complement accurately.
HighPrec completeEllipticKByModulus(HighPrec k) {
    HighPrec a = 1.0L;
    HighPrec b = std::sqrt(std::max(0.0L, (1.0L - k) * (1.0L + k)));
    if (!(b > 0.0L))
        return std::numeric_limits<HighPrec>::infinity();
    for (int i = 0; i < 100 && std::abs(a - b) > 1e-18L * a; ++i) {
        const HighPrec next = 0.5L * (a + b);
        b = std::sqrt(a * b);
        a = next;
    }
    return kPiHigh / (2.0L * a);
}

// K'(k) = K(sqrt(1-k^2)) = K(1 - k^2) written with k directly.
HighPrec completeEllipticKComplementByModulus(HighPrec k) {
    HighPrec a = 1.0L;
    HighPrec b = k;
    if (!(b > 0.0L))
        return kPiHigh / 2.0L;
    for (int i = 0; i < 100 && std::abs(a - b) > 1e-18L * a; ++i) {
        const HighPrec next = 0.5L * (a + b);
        b = std::sqrt(a * b);
        a = next;
    }
    return kPiHigh / (2.0L * a);
}

// Solve the elliptic degree equation N*K'(k)/K(k) = K'(k1)/K(k1) for modulus k.
HighPrec ellipticDegreeModulus(int order, HighPrec k1) {
    const HighPrec K1 = completeEllipticKByModulus(k1);
    const HighPrec K1p = completeEllipticKComplementByModulus(k1);
    const HighPrec target = K1p / (static_cast<HighPrec>(order) * K1);
    HighPrec low = 0.0L;
    HighPrec high = 1.0L;
    for (int i = 0; i < 100; ++i) {
        const HighPrec mid = 0.5L * (low + high);
        const HighPrec ratio =
            completeEllipticKComplementByModulus(mid) / completeEllipticKByModulus(mid);
        if (ratio > target)
            low = mid;
        else
            high = mid;
    }
    return 0.5L * (low + high);
}

struct EllipticRoots {
    HighPrec k = 0.0L;
    std::vector<hcd> poles;                 // all n roots, left half plane
    std::vector<HighPrec> zeros;            // positive transmission-zero frequencies
    std::vector<HighPrec> reflection_zeros; // positive passband reflection-zero frequencies
};

bool computeEllipticRoots(int order, double ripple_db, double stopband_db, EllipticRoots &out,
                          std::string &error) {
    const HighPrec epsilon = std::sqrt(std::pow(10.0L, ripple_db / 10.0L) - 1.0L);
    const HighPrec epsilon_s = std::sqrt(std::pow(10.0L, stopband_db / 10.0L) - 1.0L);
    if (!(epsilon > 0.0L) || !(epsilon_s > epsilon)) {
        error = "Elliptic synthesis could not resolve the ripple and stopband attenuation.";
        return false;
    }
    const HighPrec k1 = epsilon / epsilon_s;
    out.k = ellipticDegreeModulus(order, k1);
    if (!(out.k > 0.0L) || !std::isfinite(out.k)) {
        error = "Elliptic synthesis produced an invalid selectivity.";
        return false;
    }

    const int pairs = order / 2;
    const hcd a = asneNormalized(hcd(0.0L, 1.0L / epsilon), k1);
    const hcd v0 = hcd(a.imag(), -a.real()) / static_cast<HighPrec>(order);
    for (int i = 1; i <= pairs; ++i) {
        const HighPrec u = (2.0L * i - 1.0L) / static_cast<HighPrec>(order);
        const hcd zeta = cdeNormalized(hcd(u, 0.0L), out.k);
        const HighPrec zeta_real = std::abs(zeta.real());
        if (!(zeta_real > 0.0L) || !std::isfinite(zeta_real)) {
            error = "Elliptic synthesis produced an invalid reflection zero.";
            return false;
        }
        out.reflection_zeros.push_back(zeta_real);
        const hcd zero = hcd(0.0L, 1.0L) / (out.k * zeta);
        const HighPrec zero_frequency = std::abs(zero.imag());
        if (!(zero_frequency > 0.0L) || !std::isfinite(zero_frequency)) {
            error = "Elliptic synthesis produced an invalid transmission zero.";
            return false;
        }
        out.zeros.push_back(zero_frequency);

        const hcd c = cdeNormalized(hcd(u, 0.0L) - hcd(0.0L, 1.0L) * v0, out.k);
        hcd pole = hcd(0.0L, 1.0L) * c;
        pole = hcd(-std::abs(pole.real()), pole.imag());
        out.poles.push_back(pole);
        out.poles.push_back(std::conj(pole));
    }
    if (order % 2 == 1) {
        const hcd s = sneNormalized(hcd(0.0L, 1.0L) * v0, out.k);
        const hcd pole0 = hcd(0.0L, 1.0L) * s;
        out.poles.push_back(hcd(-std::abs(pole0.real()), 0.0L));
    }
    std::sort(out.zeros.begin(), out.zeros.end());
    std::sort(out.reflection_zeros.begin(), out.reflection_zeros.end());
    return true;
}

std::vector<ProtoBranch> prototypeButterworth(int order) {
    const auto values = butterworthValues(order);
    std::vector<ProtoBranch> branches;
    branches.reserve(values.size());
    for (int k = 0; k < order; ++k) {
        if (k % 2 == 0)
            branches.push_back(
                {ProtoKind::ShuntCapacitor, values[static_cast<std::size_t>(k)], 0.0});
        else
            branches.push_back(
                {ProtoKind::SeriesInductor, values[static_cast<std::size_t>(k)], 0.0});
    }
    return branches;
}

std::vector<ProtoBranch> prototypeChebyshev(int order, double ripple_db, std::string &note) {
    const auto values = chebyshevValues(order, ripple_db);
    std::vector<ProtoBranch> branches;
    branches.reserve(values.size() + 1);
    if (order % 2 == 0) {
        // Standard Chebyshev even-order ladder: series-first with unequal terminations.
        for (int k = 0; k < order; ++k) {
            if (k % 2 == 0)
                branches.push_back(
                    {ProtoKind::SeriesInductor, values[static_cast<std::size_t>(k)], 0.0});
            else
                branches.push_back(
                    {ProtoKind::ShuntCapacitor, values[static_cast<std::size_t>(k)], 0.0});
        }
        const double epsilon = std::sqrt(std::pow(10.0, ripple_db / 10.0) - 1.0);
        const double turns_ratio = std::sqrt(1.0 + epsilon * epsilon) + epsilon;
        branches.push_back({ProtoKind::Transformer, turns_ratio, 0.0});
        note = "Even-order Chebyshev has unequal terminations: an ideal transformer is placed "
               "at the load.";
    } else {
        for (int k = 0; k < order; ++k) {
            if (k % 2 == 0)
                branches.push_back(
                    {ProtoKind::ShuntCapacitor, values[static_cast<std::size_t>(k)], 0.0});
            else
                branches.push_back(
                    {ProtoKind::SeriesInductor, values[static_cast<std::size_t>(k)], 0.0});
        }
    }
    return branches;
}

std::vector<ProtoBranch> prototypeBessel(int order) {
    std::vector<ProtoBranch> branches;
    branches.reserve(static_cast<std::size_t>(order));
    for (int k = 0; k < order; ++k) {
        const double value = kBesselValues[order - 1][k];
        if (k % 2 == 0)
            branches.push_back({ProtoKind::ShuntCapacitor, value, 0.0});
        else
            branches.push_back({ProtoKind::SeriesInductor, value, 0.0});
    }
    return branches;
}

// Synthesize the normalized Cauer ladder from the elliptic poles, reflection polynomial, and
// finite transmission zeros. Extraction order is searched so every element is positive.
bool ellipticPrototype(int order, double ripple_db, double stopband_db,
                       std::vector<ProtoBranch> &branches, std::string &note, std::string &error) {
    EllipticRoots roots;
    if (!computeEllipticRoots(order, ripple_db, stopband_db, roots, error))
        return false;

    std::vector<hcd> poles = roots.poles;
    std::vector<HighPrec> transmission_zeros = roots.zeros;
    Poly pref{1.0L};

    if (order % 2 == 0) {
        // Modified equal-termination response: Möbius map the elliptic roots so the lowest
        // reflection zero lands at DC and the highest transmission zero lands at infinity.
        const HighPrec a = roots.reflection_zeros.front() * roots.reflection_zeros.front();
        const HighPrec b = roots.zeros.back() * roots.zeros.back();
        const HighPrec scale = (b - 1.0L) / (1.0L - a);
        const auto map = [&](hcd u) { return scale * (u + a) / (u + b); };

        std::vector<hcd> mapped_poles;
        mapped_poles.reserve(roots.poles.size());
        for (const hcd &pole : roots.poles) {
            if (std::abs(pole.imag()) < 1e-12L) {
                hcd mapped = std::sqrt(map(hcd(pole.real() * pole.real(), 0.0L)));
                if (mapped.real() > 0.0L)
                    mapped = -mapped;
                mapped_poles.push_back(mapped);
            } else if (pole.imag() > 0.0L) {
                hcd mapped = std::sqrt(map(pole * pole));
                if (mapped.real() > 0.0L)
                    mapped = -mapped;
                mapped_poles.push_back(mapped);
                mapped_poles.push_back(std::conj(mapped));
            }
        }
        poles = mapped_poles;

        std::vector<HighPrec> mapped_zeros;
        mapped_zeros.reserve(roots.zeros.size() > 0 ? roots.zeros.size() - 1 : 0);
        for (std::size_t i = 0; i + 1 < roots.zeros.size(); ++i) {
            const HighPrec r = roots.zeros[i];
            const hcd mapped = map(hcd(-r * r, 0.0L));
            const HighPrec mapped_frequency = std::sqrt(std::max(0.0L, -mapped.real()));
            if (mapped_frequency > 0.0L)
                mapped_zeros.push_back(mapped_frequency);
        }
        transmission_zeros = mapped_zeros;

        pref = {1.0L};
        for (HighPrec zeta : roots.reflection_zeros) {
            const hcd mapped = map(hcd(-zeta * zeta, 0.0L));
            HighPrec u_value = mapped.real();
            if (u_value > 0.0L)
                u_value = 0.0L;
            pref = polyMul(pref, Poly{1.0L, 0.0L, -u_value});
        }
        note = "Even-order elliptic uses the modified equal-termination response: the lowest "
               "reflection zero is at DC and the highest transmission zero is at infinity.";
    } else {
        for (HighPrec zeta : roots.reflection_zeros)
            pref = polyMul(pref, Poly{1.0L, 0.0L, zeta * zeta});
        pref = polyMul(Poly{1.0L, 0.0L}, pref); // factor s for the odd-order reflection zero
    }

    const Poly A = buildMonicFromPoles(poles);
    const Poly B = buildMonicFromTransmissionZeros(transmission_zeros);
    if (A.empty() || B.empty() || !(std::abs(A.back()) > 0.0L) || !(std::abs(B.back()) > 0.0L)) {
        error = "Elliptic synthesis produced an invalid transfer function.";
        return false;
    }

    const auto positiveDouble = [](HighPrec value) {
        const double narrowed = static_cast<double>(value);
        return narrowed > 0.0 && std::isfinite(narrowed);
    };

    // Each finite transmission zero is the resonance of one series parallel-LC trap. Cauer
    // pole removal can visit them in any order; a specification can have an order that
    // leaves a negative remainder element, while another order gives the physical all-positive
    // ladder. The largest order 10 has at most four finite transmission zeros, so trying every
    // order (at most 24) is cheap and deterministic.
    const auto extractWithOrder = [&](const std::vector<HighPrec> &ordered_zeros,
                                      std::vector<ProtoBranch> &out, std::string &attempt_error) {
        // Y_in = (A - N)/(A + N) with N = -Pref gives the positive-real input admittance that
        // starts with the shunt capacitor of the Cauer ladder.
        Poly Yn = polyAdd(A, pref, 1.0L);
        Poly Yd = polyAdd(A, pref, -1.0L);
        trimPoly(Yn);
        trimPoly(Yd);
        out.clear();

        for (HighPrec w : ordered_zeros) {
            if (!(w > 0.0L) || !std::isfinite(w))
                continue;
            const hcd s0(0.0L, w);
            const hcd Yvalue = polyEvalC(Yn, s0) / polyEvalC(Yd, s0);
            const HighPrec C = Yvalue.imag() / w;
            if (!(C > 0.0L) || !std::isfinite(C) || !positiveDouble(C)) {
                attempt_error = "Elliptic synthesis could not extract a positive shunt capacitor.";
                return false;
            }
            const Poly numerator = polyAdd(Yn, polyTimesS(Yd), -C);
            const Poly Qn = divideByS2PlusW2(numerator, w * w);
            if (Qn.empty()) {
                attempt_error = "Elliptic synthesis could not factor a transmission zero.";
                return false;
            }
            const HighPrec Acoef = std::real(polyEvalC(Yd, s0) / (s0 * polyEvalC(Qn, s0)));
            if (!(Acoef > 0.0L) || !std::isfinite(Acoef)) {
                attempt_error = "Elliptic synthesis could not extract a positive resonator.";
                return false;
            }
            const HighPrec L = Acoef / (w * w);
            const HighPrec C_trap = 1.0L / Acoef;
            if (!positiveDouble(L) || !positiveDouble(C_trap)) {
                attempt_error = "Elliptic synthesis extracted an out-of-range resonator.";
                return false;
            }
            out.push_back({ProtoKind::ShuntCapacitor, static_cast<double>(C), 0.0});
            out.push_back({ProtoKind::SeriesParallelTrap, static_cast<double>(L),
                           static_cast<double>(C_trap)});

            const Poly numz = polyAdd(Yd, polyTimesS(polyScale(Qn, Acoef)), -1.0L);
            const Poly Prem = divideByS2PlusW2(numz, w * w);
            if (Prem.empty()) {
                attempt_error = "Elliptic synthesis could not remove a resonator pole.";
                return false;
            }
            Yn = Qn;
            Yd = Prem;
            trimPoly(Yn);
            trimPoly(Yd);
        }

        // Finish the all-pole remainder with simple shunt capacitors and series inductors.
        bool is_admittance = true;
        Poly P = Yn;
        Poly Q = Yd;
        trimPoly(P);
        trimPoly(Q);
        HighPrec load_resistance = 0.0L;
        bool terminated = false;
        for (int iteration = 0; iteration < 2 * kMaxOrder + 4; ++iteration) {
            trimPoly(P);
            trimPoly(Q);
            if (P.size() == 1 && Q.size() == 1) {
                if (!(std::abs(P[0]) > 0.0L) || !(std::abs(Q[0]) > 0.0L)) {
                    attempt_error = "Elliptic synthesis produced a degenerate load.";
                    return false;
                }
                load_resistance = is_admittance ? Q[0] / P[0] : P[0] / Q[0];
                terminated = true;
                break;
            }
            if (P.size() != Q.size() + 1) {
                attempt_error = "Elliptic synthesis could not complete the ladder.";
                return false;
            }
            const HighPrec value = P.front() / Q.front();
            if (!(value > 0.0L) || !std::isfinite(value) || !positiveDouble(value)) {
                attempt_error = "Elliptic synthesis extracted a non-positive element.";
                return false;
            }
            const Poly remainder = polyAdd(P, polyTimesS(Q), -value);
            if (is_admittance)
                out.push_back({ProtoKind::ShuntCapacitor, static_cast<double>(value), 0.0});
            else
                out.push_back({ProtoKind::SeriesInductor, static_cast<double>(value), 0.0});
            P = Q;
            Q = remainder;
            is_admittance = !is_admittance;
        }
        if (!terminated) {
            attempt_error = "Elliptic synthesis could not complete the ladder.";
            return false;
        }
        if (!(std::abs(load_resistance - 1.0L) < 1e-5L)) {
            attempt_error = "Elliptic synthesis did not terminate in the expected 1 ohm load.";
            return false;
        }
        return true;
    };

    std::vector<HighPrec> ordered_zeros = transmission_zeros;
    std::sort(ordered_zeros.begin(), ordered_zeros.end());
    do {
        std::vector<ProtoBranch> attempt;
        std::string attempt_error;
        if (extractWithOrder(ordered_zeros, attempt, attempt_error)) {
            branches = std::move(attempt);
            return true;
        }
    } while (std::next_permutation(ordered_zeros.begin(), ordered_zeros.end()));
    error = "No positive-valued elliptic LC ladder exists for this passband ripple and "
            "stopband attenuation.";
    return false;
}

// ---------------------------------------------------------------------------------------
// Lowpass prototype to requested response transformation and denormalization.
// ---------------------------------------------------------------------------------------

bool transformPrototype(const DesignRequest &request, const std::vector<ProtoBranch> &proto,
                        std::vector<LadderElement> &out, std::string &error) {
    const double z0 = request.impedance_ohm;
    out.clear();
    if (request.response == FilterResponse::Lowpass) {
        const double omega_c = 2.0 * kPi * request.cutoff_Hz;
        for (const ProtoBranch &branch : proto) {
            LadderElement element;
            element.normalized_value = branch.a;
            switch (branch.kind) {
            case ProtoKind::SeriesInductor:
                element.kind = ElementKind::SeriesInductor;
                element.value = branch.a * z0 / omega_c;
                break;
            case ProtoKind::ShuntCapacitor:
                element.kind = ElementKind::ShuntCapacitor;
                element.value = branch.a / (z0 * omega_c);
                break;
            case ProtoKind::SeriesParallelTrap:
                element.kind = ElementKind::SeriesParallelTrap;
                element.value = branch.a * z0 / omega_c;
                element.secondary_value = branch.b / (z0 * omega_c);
                break;
            case ProtoKind::Transformer:
                element.kind = ElementKind::Transformer;
                element.value = branch.a;
                break;
            }
            out.push_back(element);
        }
        return true;
    }

    if (request.response == FilterResponse::Highpass) {
        const double omega_c = 2.0 * kPi * request.cutoff_Hz;
        for (const ProtoBranch &branch : proto) {
            LadderElement element;
            element.normalized_value = branch.a;
            switch (branch.kind) {
            case ProtoKind::SeriesInductor:
                element.kind = ElementKind::SeriesCapacitor;
                element.value = 1.0 / (omega_c * z0 * branch.a);
                break;
            case ProtoKind::ShuntCapacitor:
                element.kind = ElementKind::ShuntInductor;
                element.value = z0 / (omega_c * branch.a);
                break;
            case ProtoKind::SeriesParallelTrap:
                element.kind = ElementKind::SeriesParallelTrap;
                element.value = z0 / (omega_c * branch.b);
                element.secondary_value = 1.0 / (omega_c * z0 * branch.a);
                break;
            case ProtoKind::Transformer:
                element.kind = ElementKind::Transformer;
                element.value = branch.a;
                break;
            }
            out.push_back(element);
        }
        return true;
    }

    // Bandpass: each prototype element becomes a resonator; an elliptic series trap becomes
    // the series connection of two parallel LC traps around the band center.
    const double f0 = std::sqrt(request.low_cutoff_Hz * request.high_cutoff_Hz);
    const double omega0 = 2.0 * kPi * f0;
    const double W = (request.high_cutoff_Hz - request.low_cutoff_Hz) / f0;
    if (!(omega0 > 0.0) || !(W > 0.0) || !std::isfinite(W)) {
        error = "Bandpass transformation could not resolve the passband.";
        return false;
    }
    for (const ProtoBranch &branch : proto) {
        switch (branch.kind) {
        case ProtoKind::SeriesInductor: {
            LadderElement element;
            element.kind = ElementKind::SeriesResonator;
            element.normalized_value = branch.a;
            element.value = branch.a * z0 / (W * omega0);
            element.secondary_value = W / (branch.a * z0 * omega0);
            out.push_back(element);
            break;
        }
        case ProtoKind::ShuntCapacitor: {
            LadderElement element;
            element.kind = ElementKind::ShuntResonator;
            element.normalized_value = branch.a;
            element.value = z0 * W / (branch.a * omega0);
            element.secondary_value = branch.a / (z0 * W * omega0);
            out.push_back(element);
            break;
        }
        case ProtoKind::SeriesParallelTrap: {
            const double L0 = branch.a;
            const double C0 = branch.b;
            const double R = W * W / (L0 * C0) + 2.0;
            const double root = std::sqrt(std::max(0.0, (R - 2.0) * (R + 2.0)));
            const double u = 2.0 / (R + root);
            const double omega1_sq = omega0 * omega0 * u;
            const double omega2_sq = omega0 * omega0 / u;
            const double K = z0 * W * omega0 / C0;
            const double A1 = K * (omega0 * omega0 - omega1_sq) / (omega2_sq - omega1_sq);
            const double A2 = K * (omega2_sq - omega0 * omega0) / (omega2_sq - omega1_sq);
            if (!(A1 > 0.0) || !(A2 > 0.0) || !(omega1_sq > 0.0) || !(omega2_sq > 0.0)) {
                error = "Bandpass transformation produced a non-positive resonator.";
                return false;
            }
            LadderElement first;
            first.kind = ElementKind::SeriesParallelTrap;
            first.normalized_value = branch.a;
            first.value = A1 / omega1_sq;
            first.secondary_value = 1.0 / A1;
            out.push_back(first);
            LadderElement second;
            second.kind = ElementKind::SeriesParallelTrap;
            second.normalized_value = branch.a;
            second.value = A2 / omega2_sq;
            second.secondary_value = 1.0 / A2;
            out.push_back(second);
            break;
        }
        case ProtoKind::Transformer: {
            LadderElement element;
            element.kind = ElementKind::Transformer;
            element.normalized_value = branch.a;
            element.value = branch.a;
            out.push_back(element);
            break;
        }
        }
    }
    return true;
}

// ---------------------------------------------------------------------------------------
// Scattering-parameter cascade of the physical ladder.
// ---------------------------------------------------------------------------------------

// Scattering matrix of a two-port. A series branch and a shunt branch are reciprocal
// (S12 = S21); an ideal transformer is reciprocal but asymmetric. Cascading scattering
// matrices keeps every intermediate bounded; an ABCD cascade lets A, B, C, and D grow
// without bound and then cancels them in S12 = 2(AD-BC)/denominator, which loses all
// significance for a high-order ladder far in the stopband.
struct Scatter {
    cd s11{0.0, 0.0};
    cd s12{0.0, 0.0};
    cd s21{0.0, 0.0};
    cd s22{0.0, 0.0};
};

Scatter cascade(const Scatter &left, const Scatter &right) {
    const cd denominator = 1.0 - left.s22 * right.s11;
    if (denominator == cd(0.0, 0.0)) {
        // Two perfectly reflecting, non-transmitting sub-networks have no internal
        // interaction: the external ports see only their respective reflections. This is the
        // regular DC limit of the cascade (for example, a highpass elliptic input short and
        // output short with every series trap shorted between them).
        if (left.s12 == cd(0.0, 0.0) && right.s12 == cd(0.0, 0.0)) {
            Scatter out;
            out.s11 = left.s11;
            out.s22 = right.s22;
            return out;
        }
        return {};
    }
    Scatter out;
    out.s11 = left.s11 + left.s12 * right.s11 * left.s21 / denominator;
    out.s12 = left.s12 * right.s12 / denominator;
    out.s21 = right.s21 * left.s21 / denominator;
    out.s22 = right.s22 + right.s21 * left.s22 * right.s12 / denominator;
    return out;
}

Scatter seriesScatter(cd impedance, double z0) {
    Scatter stage;
    stage.s11 = impedance / (2.0 * z0 + impedance);
    stage.s22 = stage.s11;
    stage.s12 = 2.0 * z0 / (2.0 * z0 + impedance);
    stage.s21 = stage.s12;
    return stage;
}

Scatter shuntScatter(cd admittance, double z0) {
    Scatter stage;
    stage.s11 = -admittance * z0 / (2.0 + admittance * z0);
    stage.s22 = stage.s11;
    stage.s12 = 2.0 / (2.0 + admittance * z0);
    stage.s21 = stage.s12;
    return stage;
}

Scatter cascade(const Design &design, double frequency_Hz) {
    const cd s(0.0, 2.0 * kPi * frequency_Hz);
    const double z0 = design.impedance_ohm;
    Scatter total;
    total.s12 = 1.0;
    total.s21 = 1.0;
    const bool at_dc = frequency_Hz == 0.0;
    for (const LadderElement &element : design.elements) {
        Scatter stage;
        switch (element.kind) {
        case ElementKind::Transformer: {
            const double n = element.value;
            const double denom = n * n + 1.0;
            stage.s11 = (n * n - 1.0) / denom;
            stage.s22 = -stage.s11;
            stage.s12 = 2.0 * n / denom;
            stage.s21 = stage.s12;
            break;
        }
        case ElementKind::SeriesInductor:
            stage = seriesScatter(s * element.value, z0);
            break;
        case ElementKind::SeriesCapacitor:
            if (at_dc) {
                stage.s11 = 1.0;
                stage.s22 = 1.0;
            } else {
                stage = seriesScatter(1.0 / (s * element.value), z0);
            }
            break;
        case ElementKind::SeriesResonator:
            if (at_dc) {
                stage.s11 = 1.0;
                stage.s22 = 1.0;
            } else {
                stage = seriesScatter(s * element.value + 1.0 / (s * element.secondary_value), z0);
            }
            break;
        case ElementKind::SeriesParallelTrap: {
            const cd denominator = 1.0 + s * s * element.value * element.secondary_value;
            if (std::abs(denominator) < 1e-300) {
                stage.s11 = 1.0;
                stage.s22 = 1.0;
            } else {
                stage = seriesScatter(s * element.value / denominator, z0);
            }
            break;
        }
        case ElementKind::ShuntCapacitor:
            stage = shuntScatter(s * element.value, z0);
            break;
        case ElementKind::ShuntInductor:
            if (at_dc) {
                stage.s11 = -1.0;
                stage.s22 = -1.0;
            } else {
                stage = shuntScatter(1.0 / (s * element.value), z0);
            }
            break;
        case ElementKind::ShuntResonator:
            if (at_dc) {
                stage.s11 = -1.0;
                stage.s22 = -1.0;
            } else {
                stage = shuntScatter(s * element.secondary_value + 1.0 / (s * element.value), z0);
            }
            break;
        }
        total = cascade(total, stage);
    }
    return total;
}

bool finitePositive(double value) { return std::isfinite(value) && value > 0.0; }

double groupDelayAtFrequency(const Design &design, double frequency_Hz) {
    if (!finitePositive(frequency_Hz) || !design.valid)
        return 0.0;
    const double step = std::max(frequency_Hz * 1e-6, 1.0);
    const double low = std::max(1.0, frequency_Hz - step);
    const double high = frequency_Hz + step;
    const cd s_low = sParametersAt(design, low).s21;
    const cd s_high = sParametersAt(design, high).s21;
    const double phase_low = std::arg(s_low) * 180.0 / kPi;
    const double phase_high = std::arg(s_high) * 180.0 / kPi;
    const double delta = std::remainder(phase_high - phase_low, 360.0);
    return -(delta / (high - low)) / 360.0;
}

} // namespace

const char *familyName(FilterFamily family) {
    switch (family) {
    case FilterFamily::Butterworth:
        return "Butterworth";
    case FilterFamily::Chebyshev:
        return "Chebyshev";
    case FilterFamily::Bessel:
        return "Bessel";
    case FilterFamily::Elliptic:
        return "Elliptic";
    }
    return "Butterworth";
}

const char *responseName(FilterResponse response) {
    switch (response) {
    case FilterResponse::Lowpass:
        return "lowpass";
    case FilterResponse::Highpass:
        return "highpass";
    case FilterResponse::Bandpass:
        return "bandpass";
    }
    return "lowpass";
}

namespace {

// Defense in depth for low-selectivity elliptic requests: the realized ladder must still show
// the requested equiripple passband (cutoff attenuation and passband variation). If a
// numerically fragile request cannot meet it, report an invalid design rather than a valid one
// with the wrong response.
bool ellipticPassbandMatches(const Design &design) {
    const auto loss_db = [&](double frequency) {
        return -toDb(std::abs(sParametersAt(design, frequency).s21));
    };
    const double ripple = design.passband_ripple_dB;
    const double low_edge_Hz =
        design.response == FilterResponse::Bandpass ? design.low_cutoff_Hz : design.cutoff_Hz;
    const double edge_low = loss_db(low_edge_Hz);
    if (!std::isfinite(edge_low) || std::abs(edge_low - ripple) > 0.03)
        return false;
    if (design.response == FilterResponse::Bandpass) {
        const double edge_high = loss_db(design.high_cutoff_Hz);
        if (!std::isfinite(edge_high) || std::abs(edge_high - ripple) > 0.03)
            return false;
    }

    constexpr int kSamples = 401;
    double minimum_gain_db = std::numeric_limits<double>::infinity();
    double maximum_gain_db = -std::numeric_limits<double>::infinity();
    const auto sample = [&](double frequency) {
        const double gain = -loss_db(frequency);
        minimum_gain_db = std::min(minimum_gain_db, gain);
        maximum_gain_db = std::max(maximum_gain_db, gain);
    };
    if (design.response == FilterResponse::Lowpass) {
        for (int i = 0; i < kSamples; ++i)
            sample(design.cutoff_Hz * static_cast<double>(i) / (kSamples - 1));
    } else if (design.response == FilterResponse::Highpass) {
        constexpr double kOmegaFloor = 1e-4;
        for (int i = 0; i < kSamples; ++i) {
            const double t = static_cast<double>(i) / (kSamples - 1);
            const double omega = kOmegaFloor + (1.0 - kOmegaFloor) * t;
            sample(design.cutoff_Hz / omega);
        }
    } else {
        const double f1 = design.low_cutoff_Hz;
        const double f2 = design.high_cutoff_Hz;
        const double f0 = std::sqrt(f1 * f2);
        const double bandwidth = (f2 - f1) / f0;
        for (int i = 0; i < kSamples; ++i) {
            const double omega = -1.0 + 2.0 * static_cast<double>(i) / (kSamples - 1);
            const double x =
                0.5 * (bandwidth * omega + std::sqrt(bandwidth * bandwidth * omega * omega + 4.0));
            sample(f0 * x);
        }
    }
    if (!std::isfinite(minimum_gain_db) || !std::isfinite(maximum_gain_db))
        return false;
    const double variation = maximum_gain_db - minimum_gain_db;
    if (std::abs(maximum_gain_db) > 0.05)
        return false;
    if (std::abs(-minimum_gain_db - ripple) > 0.05)
        return false;
    return std::abs(variation - ripple) <= 0.05;
}

} // namespace

Design synthesize(const DesignRequest &request) {
    Design design;
    design.requested_order = request.order;
    design.family = request.family;
    design.response = request.response;
    design.impedance_ohm = request.impedance_ohm;
    design.passband_ripple_dB = request.passband_ripple_dB;
    design.stopband_attenuation_dB = request.stopband_attenuation_dB;
    if (request.response == FilterResponse::Bandpass) {
        design.low_cutoff_Hz = request.low_cutoff_Hz;
        design.high_cutoff_Hz = request.high_cutoff_Hz;
        if (finitePositive(request.low_cutoff_Hz) && finitePositive(request.high_cutoff_Hz))
            design.cutoff_Hz = std::sqrt(request.low_cutoff_Hz * request.high_cutoff_Hz);
    } else {
        design.cutoff_Hz = request.cutoff_Hz;
    }

    if (request.response == FilterResponse::Bandpass) {
        if (!finitePositive(request.low_cutoff_Hz) || !finitePositive(request.high_cutoff_Hz) ||
            request.low_cutoff_Hz > kMaxCutoff_Hz || request.high_cutoff_Hz > kMaxCutoff_Hz) {
            design.error = "Bandpass cutoffs must be greater than 0 Hz and at most 20 GHz.";
            return design;
        }
        if (request.low_cutoff_Hz >= request.high_cutoff_Hz) {
            design.error = "Bandpass low cutoff must be below the high cutoff.";
            return design;
        }
    } else if (!finitePositive(request.cutoff_Hz) || request.cutoff_Hz > kMaxCutoff_Hz) {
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
    if ((request.family == FilterFamily::Chebyshev || request.family == FilterFamily::Elliptic) &&
        (!std::isfinite(request.passband_ripple_dB) || request.passband_ripple_dB < kMinRipple_dB ||
         request.passband_ripple_dB > kMaxRipple_dB)) {
        design.error = request.family == FilterFamily::Chebyshev
                           ? "Chebyshev passband ripple must be between 0.01 and 3 dB."
                           : "Elliptic passband ripple must be between 0.01 and 3 dB.";
        return design;
    }
    if (request.family == FilterFamily::Elliptic &&
        (!std::isfinite(request.stopband_attenuation_dB) ||
         request.stopband_attenuation_dB <= request.passband_ripple_dB ||
         request.stopband_attenuation_dB > kMaxStopbandAttenuation_dB)) {
        design.error = "Elliptic stopband attenuation must be greater than the passband ripple "
                       "and at most 80 dB.";
        return design;
    }

    std::vector<ProtoBranch> prototype;
    switch (request.family) {
    case FilterFamily::Butterworth:
        prototype = prototypeButterworth(request.order);
        break;
    case FilterFamily::Chebyshev:
        prototype = prototypeChebyshev(request.order, request.passband_ripple_dB, design.note);
        break;
    case FilterFamily::Bessel:
        prototype = prototypeBessel(request.order);
        break;
    case FilterFamily::Elliptic: {
        std::string note;
        if (!ellipticPrototype(request.order, request.passband_ripple_dB,
                               request.stopband_attenuation_dB, prototype, note, design.error)) {
            if (design.error.empty())
                design.error = "Elliptic synthesis failed.";
            return design;
        }
        design.note = note;
        break;
    }
    }

    if (!transformPrototype(request, prototype, design.elements, design.error)) {
        if (design.error.empty())
            design.error = "The response transformation failed.";
        design.elements.clear();
        return design;
    }

    design.order = request.order;
    design.valid = true;
    if (request.family == FilterFamily::Elliptic && !ellipticPassbandMatches(design)) {
        design.valid = false;
        design.elements.clear();
        design.error = "Elliptic synthesis could not match the requested passband ripple at "
                       "this specification.";
        return design;
    }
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
        phase_deg[static_cast<std::size_t>(i)] = std::arg(s.s21) * 180.0 / kPi;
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

    out.passband_ripple_db =
        (design.family == FilterFamily::Chebyshev || design.family == FilterFamily::Elliptic)
            ? design.passband_ripple_dB
            : 0.0;
    out.group_delay_frequency_Hz = 0.0;

    if (design.response == FilterResponse::Lowpass) {
        const auto passband = response(design, design.cutoff_Hz, kMetricsSamples);
        if (passband.empty())
            return out;

        std::vector<double> frequencies;
        std::vector<double> s21_db;
        frequencies.reserve(passband.size());
        s21_db.reserve(passband.size());
        double max_s11_db = -std::numeric_limits<double>::infinity();
        for (const auto &point : passband) {
            frequencies.push_back(point.frequency_Hz);
            s21_db.push_back(point.s21_db);
            if (std::isfinite(point.s11_db))
                max_s11_db = std::max(max_s11_db, point.s11_db);
        }
        // A lossless ladder reads 0 dB at DC; write +0 so the panel never shows "-0.000".
        out.dc_loss_db = 0.0 - s21_db.front();
        out.insertion_loss_db = -s21_db.back();
        out.passband_variation_db =
            rf_dsp::bandRippleDb(s21_db, frequencies, 0.0, design.cutoff_Hz);
        out.min_return_loss_db = -max_s11_db;
        out.group_delay_s = passband.front().group_delay_s;
        out.group_delay_frequency_Hz = 0.0;

        if (stopband_Hz > 0.0 && std::isfinite(stopband_Hz)) {
            out.has_stopband = true;
            out.stopband_rejection_db = -toDb(std::abs(sParametersAt(design, stopband_Hz).s21));
        }
        return out;
    }

    // Highpass and bandpass passband metrics sample the prototype coordinate so the equiripple
    // extrema are captured at highpass frequencies approaching infinity and across the band.
    const int samples = kMetricsSamples;
    double max_s11_db = -std::numeric_limits<double>::infinity();
    double min_s21 = std::numeric_limits<double>::infinity();
    double max_s21 = -std::numeric_limits<double>::infinity();
    auto accumulate = [&](double frequency) {
        const SParameters s = sParametersAt(design, frequency);
        const double s21 = toDb(std::abs(s.s21));
        const double s11 = std::abs(s.s11) > 0.0 ? toDb(std::abs(s.s11))
                                                 : -std::numeric_limits<double>::infinity();
        min_s21 = std::min(min_s21, s21);
        max_s21 = std::max(max_s21, s21);
        if (std::isfinite(s11))
            max_s11_db = std::max(max_s11_db, s11);
    };

    if (design.response == FilterResponse::Highpass) {
        constexpr double omega_floor = 1e-4;
        for (int i = 0; i < samples; ++i) {
            const double omega = static_cast<double>(i) / (samples - 1);
            const double mapped = std::max(omega, omega_floor);
            accumulate(design.cutoff_Hz / mapped);
        }
        out.dc_loss_db = std::numeric_limits<double>::infinity();
        out.insertion_loss_db = -toDb(std::abs(sParametersAt(design, design.cutoff_Hz).s21));
        out.group_delay_s = groupDelayAtFrequency(design, design.cutoff_Hz);
        out.group_delay_frequency_Hz = design.cutoff_Hz;
    } else {
        const double f1 = design.low_cutoff_Hz;
        const double f2 = design.high_cutoff_Hz;
        const double f0 = std::sqrt(f1 * f2);
        const double W = (f2 - f1) / f0;
        for (int i = 0; i < samples; ++i) {
            const double omega = static_cast<double>(i) / (samples - 1); // 0..1 upper half
            const double x = 0.5 * (W * omega + std::sqrt(W * W * omega * omega + 4.0));
            accumulate(f0 * x);
        }
        out.dc_loss_db = std::numeric_limits<double>::infinity();
        out.insertion_loss_db = -toDb(std::abs(sParametersAt(design, design.low_cutoff_Hz).s21));
        out.group_delay_s = groupDelayAtFrequency(design, f0);
        out.group_delay_frequency_Hz = f0;
    }
    out.passband_variation_db = max_s21 - min_s21;
    out.min_return_loss_db = -max_s11_db;

    if (stopband_Hz > 0.0 && std::isfinite(stopband_Hz)) {
        out.has_stopband = true;
        out.stopband_rejection_db = -toDb(std::abs(sParametersAt(design, stopband_Hz).s21));
    }
    return out;
}

bool isStopbandFrequency(const Design &design, double frequency_Hz) {
    if (!design.valid || !finitePositive(frequency_Hz))
        return false;
    switch (design.response) {
    case FilterResponse::Lowpass:
        return frequency_Hz > design.cutoff_Hz;
    case FilterResponse::Highpass:
        return frequency_Hz < design.cutoff_Hz;
    case FilterResponse::Bandpass:
        return frequency_Hz < design.low_cutoff_Hz || frequency_Hz > design.high_cutoff_Hz;
    }
    return false;
}

int orderForRejection(const DesignRequest &request, double stopband_Hz, double rejection_db) {
    if (!finitePositive(stopband_Hz) || !std::isfinite(rejection_db) || rejection_db <= 0.0)
        return 0;
    if (request.response == FilterResponse::Lowpass) {
        if (!finitePositive(request.cutoff_Hz) || stopband_Hz <= request.cutoff_Hz)
            return 0;
    } else if (request.response == FilterResponse::Highpass) {
        if (!finitePositive(request.cutoff_Hz) || stopband_Hz >= request.cutoff_Hz)
            return 0;
    } else {
        if (!finitePositive(request.low_cutoff_Hz) || !finitePositive(request.high_cutoff_Hz) ||
            request.low_cutoff_Hz >= request.high_cutoff_Hz)
            return 0;
        if (stopband_Hz >= request.low_cutoff_Hz && stopband_Hz <= request.high_cutoff_Hz)
            return 0;
    }
    for (int order = 1; order <= kMaxOrder; ++order) {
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
    if (design.response == FilterResponse::Lowpass) {
        std::snprintf(
            line, sizeof(line), "! Synthesized %s lowpass, order %d, cutoff %.12g Hz, %.12g ohm\n",
            familyName(design.family), design.order, design.cutoff_Hz, design.impedance_ohm);
    } else if (design.response == FilterResponse::Highpass) {
        std::snprintf(
            line, sizeof(line), "! Synthesized %s highpass, order %d, cutoff %.12g Hz, %.12g ohm\n",
            familyName(design.family), design.order, design.cutoff_Hz, design.impedance_ohm);
    } else {
        std::snprintf(line, sizeof(line),
                      "! Synthesized %s bandpass, order %d, %.12g-%.12g Hz, %.12g ohm\n",
                      familyName(design.family), design.order, design.low_cutoff_Hz,
                      design.high_cutoff_Hz, design.impedance_ohm);
    }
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
