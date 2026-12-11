#include "ntprobe.h"
// mixer_alloc.cpp - steady-state heap-event counter for MixerEngine (no timing).
// Usage: mixer_alloc <real|complex> <tones> <aligned|half> <clean|dirty> <stages 1|2> <warmup>
// <iters> Prints warmup and steady-state exact integer counts per heap-event kind.
#include "heap_counter.h"
#include "mixer_engine.h"
#include "node_graph_engine.h"
#include "spectrum.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr size_t kBins = 4000;
constexpr double kStep = 1e6; // 1 MHz grid, -2 GHz .. +2 GHz (two-sided)

void buildGrid(Spectrum &s, bool complex_bb) {
    s.frequencies.resize(kBins);
    const double start = complex_bb ? -double(kBins / 2) * kStep : -2e9;
    for (size_t i = 0; i < kBins; ++i)
        s.frequencies[i] = start + double(i) * kStep;
    s.phase_deg.assign(kBins, 0.0);
    s.noise_W.assign(kBins, 0.0);
    s.noise_added_W.assign(kBins, 0.0);
    s.noise_total_W.assign(kBins, 1e-21);
    s.is_complex_baseband = complex_bb;
    s.fs_Hz = 4e9;
    s.tones.clear();
}

void addTones(Spectrum &s, int count, bool complex_bb) {
    for (int k = 0; k < count; ++k) {
        Spectrum::Tone t;
        t.freq_Hz = count == 1 ? 100e6 : (10.0 + 10.0 * k) * 1e6;
        if (complex_bb)
            t.freq_Hz -= 50e6;
        t.power_dBm = -20.0;
        t.phase_deg = 17.0 * k;
        s.tones.push_back(t);
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 8) {
        std::fprintf(stderr,
                     "usage: %s real|complex tones aligned|half clean|dirty stages warmup iters\n",
                     argv[0]);
        return 2;
    }
    const bool complex_bb = std::strcmp(argv[1], "complex") == 0;
    const int tones = std::atoi(argv[2]);
    const double lo = std::strcmp(argv[3], "half") == 0 ? 1e9 + 0.5e6 : 1e9;
    const bool dirty = std::strcmp(argv[4], "dirty") == 0;
    const int stages = std::atoi(argv[5]);
    const int warmup = std::atoi(argv[6]);
    const int iters = std::atoi(argv[7]);

    const char *why = nullptr;
    if (!ntprobe::install(&why)) {
        std::fprintf(stderr, "ntprobe install failed: %s\n", why);
        return 3;
    }

    NodeGraphEngine graph;
    Spectrum src;
    buildGrid(src, complex_bb);
    addTones(src, tones, complex_bb);
    src.bumpGeneration();

    MixerEngine m1(0, graph);
    m1.setLoFreq_Hz(lo);
    m1.setNF_dB(6.0);
    m1.node().inputs[0] = &src;
    MixerEngine m2(1, graph);
    m2.setLoFreq_Hz(lo / 2.0);
    m2.setNF_dB(3.0);
    if (stages == 2)
        m2.node().inputs[0] = &m1.node().outputs[0];

    auto step = [&]() {
        if (dirty)
            src.bumpGeneration();
        m1.update(0.0);
        if (stages == 2)
            m2.update(0.0);
    };

    const ntprobe::Snapshot n0 = ntprobe::snapshot();
    const heapcount::Snapshot w0 = heapcount::snapshot();
    for (int i = 0; i < warmup; ++i)
        step();
    const heapcount::Snapshot w1 = heapcount::snapshot();
    const ntprobe::Snapshot n1 = ntprobe::snapshot();
    for (int i = 0; i < iters; ++i)
        step();
    const heapcount::Snapshot s1 = heapcount::snapshot();
    const ntprobe::Snapshot ns1 = ntprobe::snapshot();

    const auto &out = (stages == 2 ? m2 : m1).node().outputs[0];
    std::printf(
        "warmup_allocs=%llu steady_allocs=%llu steady_bytes=%llu steady_frees=%llu iters=%d",
        (unsigned long long)heapcount::total(w1) - heapcount::total(w0),
        (unsigned long long)heapcount::total(s1) - heapcount::total(w1),
        (unsigned long long)(s1.bytes - w1.bytes), (unsigned long long)(s1.frees - w1.frees),
        iters);
    for (int k = 0; k < heapcount::kKinds; ++k)
        std::printf(" %s=%llu", heapcount::name(heapcount::Kind(k)),
                    (unsigned long long)(s1.count[k] - w1.count[k]));
    std::printf(
        " nt_warmup_alloc=%llu nt_warmup_realloc=%llu nt_warmup_free=%llu "
        "nt_steady_alloc=%llu nt_steady_realloc=%llu nt_steady_free=%llu",
        (unsigned long long)(n1.alloc - n0.alloc), (unsigned long long)(n1.realloc - n0.realloc),
        (unsigned long long)(n1.free - n0.free), (unsigned long long)(ns1.alloc - n1.alloc),
        (unsigned long long)(ns1.realloc - n1.realloc), (unsigned long long)(ns1.free - n1.free));
    std::printf(" in_tones=%d out_tones=%zu out_bins=%zu\n", tones, out.tones.size(),
                out.frequencies.size());
    return 0;
}
