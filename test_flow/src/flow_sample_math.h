#pragma once

#include "flow_monte_carlo.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

// Deterministic sampling primitives shared by the Monte Carlo modules. Not part
// of the public library surface: flow_monte_carlo.h is.

// SplitMix64: a tiny, fully specified 64-bit generator. Using our own engine and
// our own transformations (rather than std:: distributions) is what makes a seed
// reproduce across standard libraries and platforms.
struct SplitMix64 {
    std::uint64_t state = 0;

    explicit SplitMix64(std::uint64_t seed) : state(seed) {}

    std::uint64_t next() {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    // A uniform value in [0, 1), built from the top 53 bits so every representable
    // value is possible and 1.0 is not.
    double uniform() { return static_cast<double>(next() >> 11) * 0x1.0p-53; }

    std::size_t bounded(std::size_t bound) {
        return bound == 0 ? 0 : static_cast<std::size_t>(next() % bound);
    }
};

inline std::uint64_t deriveSeed(std::uint64_t seed, std::size_t dimension, std::size_t index) {
    // Mix the stream identity before seeding, so adjacent (dimension, index)
    // pairs do not produce correlated first draws.
    const std::uint64_t dim_salt =
        0x9E3779B97F4A7C15ULL * static_cast<std::uint64_t>(dimension + 1);
    const std::uint64_t index_salt = 0xD1B54A32D192ED03ULL * static_cast<std::uint64_t>(index + 1);
    SplitMix64 mixer(seed ^ dim_salt ^ index_salt);
    return mixer.next();
}

inline double clampProbability(double u) {
    // The inverse CDF is unbounded at the ends; keeping the draw strictly inside
    // (0, 1) avoids infinities while leaving the tails essentially untouched.
    constexpr double kEdge = 1e-15;
    return std::clamp(u, kEdge, 1.0 - kEdge);
}

inline double sampleDistributionValue(const Distribution &distribution, double u) {
    double value = 0.0;
    switch (distribution.kind) {
    case DistributionKind::None:
        return 0.0;
    case DistributionKind::Uniform:
        value = distribution.min + (distribution.max - distribution.min) * clampProbability(u);
        break;
    case DistributionKind::Gaussian:
        value = distribution.mean + distribution.sigma * inverseNormalCdf(clampProbability(u));
        break;
    case DistributionKind::LogNormal:
        value = std::exp(distribution.mean +
                         distribution.sigma * inverseNormalCdf(clampProbability(u)));
        break;
    }
    if (distribution.has_min)
        value = std::max(value, distribution.min);
    if (distribution.has_max)
        value = std::min(value, distribution.max);
    return value;
}

inline bool finiteValue(double value) { return std::isfinite(value); }
