// Standalone MixerEngine A/B timing harness (TRS-116). Built by build.sh
// against each tree under test; only the mixer source differs between trees.
//
// Usage: mixer_bench <real|complex> <tones> <aligned|half> <clean|dirty> <stages 1|2>
//                    <reps> <iters> [warmup_reps=2]
// Env:   MIXER_BENCH_CPU=<n>  logical CPU the timing thread is pinned to (default 2)
//
// Prints one line of key=value pairs. Times are per engine update() step.
// Heap counts cover the timed region only. C++ operator new/delete (throwing,
// aligned and sized variants) are replaced and always counted. The C heap
// (malloc/calloc/realloc/free and the _aligned_* family) is counted only when
// the call resolves to an undefined symbol that the linker's --wrap rewrites.
// Calls made through dllimport indirection (__imp_*) bypass --wrap and are NOT
// counted; _aligned_malloc is one such case. Treat c_allocs as a lower bound
// for the C heap, not a complete count.
#include "mixer_engine.h"
#include "node_graph_engine.h"
#include "spectrum.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

#include <windows.h>

#include <psapi.h>

namespace {
std::atomic<unsigned long long> g_cxx_allocs{0}, g_cxx_bytes{0}, g_cxx_frees{0};
std::atomic<unsigned long long> g_c_allocs{0}, g_c_bytes{0}, g_c_frees{0};
std::atomic<bool> g_counting{false};

inline bool counting() { return g_counting.load(std::memory_order_relaxed); }
} // namespace

// C heap calls resolved through linker-wrapped symbols land here.
extern "C" {
void *__real_malloc(std::size_t);
void *__real_calloc(std::size_t, std::size_t);
void *__real_realloc(void *, std::size_t);
void __real_free(void *);
void *__real__aligned_malloc(std::size_t, std::size_t);
void *__real__aligned_realloc(void *, std::size_t, std::size_t);
void __real__aligned_free(void *);

void *__wrap_malloc(std::size_t n) {
    if (counting()) {
        g_c_allocs.fetch_add(1, std::memory_order_relaxed);
        g_c_bytes.fetch_add(n, std::memory_order_relaxed);
    }
    return __real_malloc(n);
}
void *__wrap_calloc(std::size_t c, std::size_t n) {
    if (counting()) {
        g_c_allocs.fetch_add(1, std::memory_order_relaxed);
        g_c_bytes.fetch_add(c * n, std::memory_order_relaxed);
    }
    return __real_calloc(c, n);
}
void *__wrap_realloc(void *p, std::size_t n) {
    if (counting()) {
        g_c_allocs.fetch_add(1, std::memory_order_relaxed);
        g_c_bytes.fetch_add(n, std::memory_order_relaxed);
    }
    return __real_realloc(p, n);
}
void __wrap_free(void *p) {
    if (p && counting())
        g_c_frees.fetch_add(1, std::memory_order_relaxed);
    __real_free(p);
}
void *__wrap__aligned_malloc(std::size_t n, std::size_t a) {
    if (counting()) {
        g_c_allocs.fetch_add(1, std::memory_order_relaxed);
        g_c_bytes.fetch_add(n, std::memory_order_relaxed);
    }
    return __real__aligned_malloc(n, a);
}
void *__wrap__aligned_realloc(void *p, std::size_t n, std::size_t a) {
    if (counting()) {
        g_c_allocs.fetch_add(1, std::memory_order_relaxed);
        g_c_bytes.fetch_add(n, std::memory_order_relaxed);
    }
    return __real__aligned_realloc(p, n, a);
}
void __wrap__aligned_free(void *p) {
    if (p && counting())
        g_c_frees.fetch_add(1, std::memory_order_relaxed);
    __real__aligned_free(p);
}
}

// C++ heap: operator new calls the real C allocators directly, so each C++
// allocation is counted exactly once (on the cxx counters).
namespace {
void *cxxAlloc(std::size_t n) {
    if (counting()) {
        g_cxx_allocs.fetch_add(1, std::memory_order_relaxed);
        g_cxx_bytes.fetch_add(n, std::memory_order_relaxed);
    }
    if (void *p = __real_malloc(n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void *cxxAlignedAlloc(std::size_t n, std::align_val_t a) {
    if (counting()) {
        g_cxx_allocs.fetch_add(1, std::memory_order_relaxed);
        g_cxx_bytes.fetch_add(n, std::memory_order_relaxed);
    }
    if (void *p = __real__aligned_malloc(n ? n : 1, static_cast<std::size_t>(a)))
        return p;
    throw std::bad_alloc();
}
void cxxFree(void *p) noexcept {
    if (!p)
        return;
    if (counting())
        g_cxx_frees.fetch_add(1, std::memory_order_relaxed);
    __real_free(p);
}
void cxxAlignedFree(void *p) noexcept {
    if (!p)
        return;
    if (counting())
        g_cxx_frees.fetch_add(1, std::memory_order_relaxed);
    __real__aligned_free(p);
}
} // namespace

void *operator new(std::size_t n) { return cxxAlloc(n); }
void *operator new[](std::size_t n) { return cxxAlloc(n); }
void *operator new(std::size_t n, std::align_val_t a) { return cxxAlignedAlloc(n, a); }
void *operator new[](std::size_t n, std::align_val_t a) { return cxxAlignedAlloc(n, a); }
void operator delete(void *p) noexcept { cxxFree(p); }
void operator delete[](void *p) noexcept { cxxFree(p); }
void operator delete(void *p, std::size_t) noexcept { cxxFree(p); }
void operator delete[](void *p, std::size_t) noexcept { cxxFree(p); }
void operator delete(void *p, std::align_val_t) noexcept { cxxAlignedFree(p); }
void operator delete[](void *p, std::align_val_t) noexcept { cxxAlignedFree(p); }
void operator delete(void *p, std::size_t, std::align_val_t) noexcept { cxxAlignedFree(p); }
void operator delete[](void *p, std::size_t, std::align_val_t) noexcept { cxxAlignedFree(p); }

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
    s.noise_total_W.assign(kBins, 1e-21); // flat input density
    s.is_complex_baseband = complex_bb;
    s.fs_Hz = 4e9;
    s.tones.clear();
}

void addTones(Spectrum &s, int count, bool complex_bb) {
    for (int k = 0; k < count; ++k) {
        Spectrum::Tone t;
        // Single tone at 100 MHz; 16 tones spread over 10..160 MHz.
        t.freq_Hz = count == 1 ? 100e6 : (10.0 + 10.0 * k) * 1e6;
        if (complex_bb)
            t.freq_Hz -= 50e6; // keep within complex baseband span
        t.power_dBm = -20.0;
        t.phase_deg = 17.0 * k;
        s.tones.push_back(t);
    }
}

double sumDensity(const Spectrum &s) {
    double acc = 0.0;
    for (double v : s.noise_total_W)
        acc += v;
    return acc;
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 8 && argc != 9) {
        std::fprintf(
            stderr,
            "usage: %s real|complex tones aligned|half clean|dirty stages reps iters [warmup=2]\n",
            argv[0]);
        return 2;
    }
    const bool complex_bb = std::strcmp(argv[1], "complex") == 0;
    const int tones = std::atoi(argv[2]);
    const double lo = std::strcmp(argv[3], "half") == 0 ? 1e9 + 0.5e6 : 1e9;
    const bool dirty = std::strcmp(argv[4], "dirty") == 0;
    const int stages = std::atoi(argv[5]);
    const int reps = std::atoi(argv[6]);
    const int iters = std::atoi(argv[7]);
    const int warmup = argc == 9 ? std::atoi(argv[8]) : 2;
    if (reps < 1 || iters < 1 || warmup < 0 || (stages != 1 && stages != 2)) {
        std::fprintf(stderr, "invalid reps/iters/warmup/stages\n");
        return 2;
    }

    // Pin the timing thread and raise priority to limit scheduler noise.
    const char *cpu_env = std::getenv("MIXER_BENCH_CPU");
    const int cpu = cpu_env ? std::atoi(cpu_env) : 2;
    if (cpu < 0 || cpu >= int(sizeof(DWORD_PTR) * 8) ||
        !SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << cpu) ||
        !SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS) ||
        !SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST)) {
        std::fprintf(stderr, "failed to set benchmark affinity or priority\n");
        return 2;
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
            src.bumpGeneration(); // identical invalidation in both trees
        m1.update(0.0);
        if (stages == 2)
            m2.update(0.0);
    };

    // Prime: the first update always computes the output.
    step();
    volatile double sink = 0.0;
    for (int r = 0; r < warmup; ++r) {
        for (int i = 0; i < iters; ++i)
            step();
        sink = sink + sumDensity((stages == 2 ? m2 : m1).node().outputs[0]);
    }

    std::vector<double> ns_per;
    ns_per.reserve(reps);
    g_cxx_allocs = g_cxx_bytes = g_cxx_frees = 0;
    g_c_allocs = g_c_bytes = g_c_frees = 0;
    g_counting = true;
    for (int r = 0; r < reps; ++r) {
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < iters; ++i)
            step();
        auto t1 = std::chrono::steady_clock::now();
        ns_per.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count() / iters);
    }
    g_counting = false;
    sink = sink + sumDensity((stages == 2 ? m2 : m1).node().outputs[0]);

    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc));

    std::vector<double> sorted = ns_per;
    std::sort(sorted.begin(), sorted.end());
    const size_t h = sorted.size() / 2;
    const double med = sorted.size() % 2 ? sorted[h] : 0.5 * (sorted[h - 1] + sorted[h]);
    double mean = 0.0;
    for (double v : ns_per)
        mean += v;
    mean /= double(ns_per.size());
    double var = 0.0;
    for (double v : ns_per)
        var += (v - mean) * (v - mean);
    const double sd = ns_per.size() > 1 ? std::sqrt(var / double(ns_per.size() - 1)) : 0.0;

    const double total_iters = double(reps) * iters;
    const unsigned long long allocs = g_cxx_allocs + g_c_allocs;
    const unsigned long long bytes = g_cxx_bytes + g_c_bytes;
    const unsigned long long frees = g_cxx_frees + g_c_frees;
    const auto &out = (stages == 2 ? m2 : m1).node().outputs[0];
    std::printf("median_ns=%.3f min_ns=%.3f max_ns=%.3f mean_ns=%.3f sd_ns=%.3f cv_pct=%.3f "
                "allocs_total=%llu frees_total=%llu bytes_total=%llu "
                "allocs_per_iter=%.6f bytes_per_iter=%.3f cxx_allocs=%llu c_allocs=%llu "
                "peak_ws_MB=%.2f out_tones=%zu out_bins=%zu checksum=%.9e\n",
                med, sorted.front(), sorted.back(), mean, sd, mean > 0 ? sd / mean * 100.0 : 0.0,
                allocs, frees, bytes, double(allocs) / total_iters, double(bytes) / total_iters,
                g_cxx_allocs.load(), g_c_allocs.load(), double(pmc.PeakWorkingSetSize) / 1048576.0,
                out.tones.size(), out.frequencies.size(), sumDensity(out));
    return 0;
}
