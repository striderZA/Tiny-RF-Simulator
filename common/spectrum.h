#pragma once

#include "common.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <utility>
#include <vector>

// Identity of one Spectrum object, for caches keyed on its address. Storage can be reused by
// a later object at the same address, so an address alone does not identify an object.
// Construction and copy-construction take a new value; assignment keeps this object's value,
// so state keyed on it survives upstream recomputes that assign new contents.
struct SpectrumIdentity {
    static inline std::atomic<uint64_t> s_next{1};
    uint64_t value = s_next.fetch_add(1, std::memory_order_relaxed);

    SpectrumIdentity() = default;
    SpectrumIdentity(const SpectrumIdentity &)
        : value(s_next.fetch_add(1, std::memory_order_relaxed)) {}
    SpectrumIdentity(SpectrumIdentity &&) : value(s_next.fetch_add(1, std::memory_order_relaxed)) {}
    SpectrumIdentity &operator=(const SpectrumIdentity &) { return *this; }
    SpectrumIdentity &operator=(SpectrumIdentity &&) { return *this; }
};

struct Spectrum {
    struct Tone {
        double freq_Hz = 0.0;
        double power_dBm = -174;
        double phase_deg = 0.0;
        // True when an S-parameter component held an edge value for this tone (freq outside
        // the file band). Copied with the tone through downstream components.
        bool out_of_band = false;
        // Generated harmonic or intermodulation product; analog transfer preserves this flag.
        bool is_distortion = false;
    };

    std::vector<double> frequencies;
    std::vector<Tone> tones;
    // Per-bin twin of Tone::out_of_band, same size as frequencies when set. Empty when no
    // S-parameter component has flagged the bins. Only the flagging component sets it.
    std::vector<bool> out_of_band;

    // Source-vs-added invariant: noise_W holds density that entered through an
    // RF input and passed through to the output; noise_added_W holds density
    // the component generated itself. A source with no RF input (e.g. the
    // signal generator) must keep noise_W zero and report its thermal floor in
    // noise_added_W. Consumers read noise_total_W. When signed noise terms
    // nearly cancel, an engine may compute that equivalent total directly to
    // retain precision instead of re-summing the two fields.
    std::vector<double> noise_W;       // input noise density (W/Hz)
    std::vector<double> noise_added_W; // added noise density (W/Hz)
    std::vector<double> noise_total_W; // total output noise density (W/Hz)

    // Phase (degrees) per frequency bin, same size as frequencies.
    std::vector<double> phase_deg;

    // Sample rate of the signal this spectrum represents (Hz).
    // Set by ADCs, propagated through most components, read by PFB channelizer.
    double fs_Hz = 0.0;

    // True for spectra downstream of an ADC's DDC (complex baseband/IQ). False (default) for
    // real-domain (analog) spectra. Set only by AdcEngine's output; propagated downstream from
    // there exactly like fs_Hz already is. Determines whether the spectrum-analyzer render path
    // needs to apply conjugateSymmetricExpand() before binning tone power (see that function).
    bool is_complex_baseband = false;

    // Generation counter for dirty-flag tracking. Producers call bumpGeneration()
    // after recomputation so consumers can detect upstream changes. Values come
    // from one process-wide sequence: a downstream cache keys on (input address,
    // generation), and a Spectrum rebuilt at a reused address must not repeat the
    // generation the cache recorded for its predecessor.
    uint64_t generation = 0;

    // Per-object identity; see SpectrumIdentity.
    SpectrumIdentity identity;

    void bumpGeneration() { generation = nextGeneration(); }

    static uint64_t nextGeneration() {
        static std::atomic<uint64_t> counter{0};
        return ++counter;
    }

    void computeTotalNoise() {
        size_t n = frequencies.size();
        noise_total_W.assign(n, 0.0);
        if (n < 2) {
            return;
        }
        for (size_t i = 0; i < n; ++i) {
            double noise_input = (i < noise_W.size()) ? noise_W[i] : 0.0;
            double noise_added = (i < noise_added_W.size()) ? noise_added_W[i] : 0.0;
            noise_total_W[i] = noise_input + noise_added;
        }
    }
};

// Relative cancellation tolerance for coherent tone sums: a resultant within this fraction of the
// summed amplitudes is exact cancellation, not a residue from rounding (e.g. cos/sin of 180 deg).
inline constexpr double kCoherentCancelRelTol = 1e-12;
// Copies closer than kCoherentFreqUlps ulps of the largest tone frequency in the list are one tone.
// Copies formed as tone ± LO round at the ulp of their operands, which is set by the LO scale; the
// list carries the upper sidebands at about LO, so its largest frequency sets that scale.
inline constexpr double kCoherentFreqUlps = 4.0;

// Combines tones into (freq_Hz, watts) pairs, one per distinct frequency (copies within the
// tolerance share a group, keyed by the first frequency seen). Copies at one frequency
// are coherent: their RMS-voltage phasors (sqrt(W) at phase_deg) add, so in-phase copies give
// +6.02 dB and opposite-phase copies cancel to zero. Distinct frequencies add as power. Shared by
// the analyzer and power meter so both use one duplicate-tone model.
inline std::vector<std::pair<double, double>>
coherentToneWatts(const std::vector<Spectrum::Tone> &tones) {
    struct Group {
        std::complex<double> phasor{0.0, 0.0};
        double amplitude_sum = 0.0;
    };
    double scale_Hz = 0.0;
    for (const auto &t : tones)
        scale_Hz = std::max(scale_Hz, std::abs(t.freq_Hz));
    const double tol_Hz =
        kCoherentFreqUlps *
        (std::nextafter(scale_Hz, std::numeric_limits<double>::infinity()) - scale_Hz);
    std::map<double, Group> groups;
    for (const auto &t : tones) {
        const double amplitude = std::sqrt(std::pow(10.0, (t.power_dBm - 30.0) / 10.0));
        const double phase = t.phase_deg * std::numbers::pi / 180.0;
        auto it = groups.lower_bound(t.freq_Hz - tol_Hz);
        if (it == groups.end() || it->first > t.freq_Hz + tol_Hz)
            it = groups.emplace(t.freq_Hz, Group{}).first;
        Group &group = it->second;
        group.phasor +=
            std::complex<double>(amplitude * std::cos(phase), amplitude * std::sin(phase));
        group.amplitude_sum += amplitude;
    }
    std::vector<std::pair<double, double>> out;
    out.reserve(groups.size());
    for (const auto &[freq, group] : groups) {
        const double resultant = std::abs(group.phasor);
        const bool cancelled = resultant <= kCoherentCancelRelTol * group.amplitude_sum;
        out.emplace_back(freq, cancelled ? 0.0 : resultant * resultant);
    }
    return out;
}

// Expands real-domain tones into their conjugate-symmetric (+-fc) representation per Euler's
// formula: cos(2*pi*fc*t) = 0.5*(exp(j*2*pi*fc*t) + exp(-j*2*pi*fc*t)). Each non-DC tone becomes
// two entries at +freq_Hz and -freq_Hz, each at half the linear power (-3.0103 dB = 10*log10(2)
// below the input). The negative-frequency phase is the complex conjugate (-phase_deg). DC tones
// (freq_Hz == 0) are self-conjugate and pass through unchanged (no mirror, no power split).
//
// Used only where +-fc content is physically meaningful: rendering a real-domain (pre-ADC)
// spectrum. NOT used by interior DSP (generator, nonlinear_model.h, gain/filter/S-param stages,
// mixer), which must stay on the collapsed single-entry-per-tone representation — splitting there
// would corrupt nonlinear_model.h's harmonic/IM math (calibrated against full real-tone power).
inline std::vector<Spectrum::Tone>
conjugateSymmetricExpand(const std::vector<Spectrum::Tone> &tones) {
    std::vector<Spectrum::Tone> out;
    out.reserve(tones.size() * 2);
    for (const auto &t : tones) {
        if (t.freq_Hz == 0.0) {
            out.push_back(t);
            continue;
        }
        Spectrum::Tone half = t;
        half.power_dBm = t.power_dBm - 10.0 * std::log10(2.0);
        Spectrum::Tone at_f = half;
        at_f.freq_Hz = t.freq_Hz;
        Spectrum::Tone at_negf = half;
        at_negf.phase_deg = -t.phase_deg;
        at_negf.freq_Hz = -t.freq_Hz;
        out.push_back(at_f);
        out.push_back(at_negf);
    }
    return out;
}

struct Peak {
    int index;
    double freq_Hz;
    double power_dBm;
};
