// heap_controls.cpp - positive controls for heap_counter: each block performs a
// known number of operations of one kind and must report exactly that count.
#include "heap_counter.h"

#include <cstdio>
#include <cstdlib>
// Declared by hand: the MinGW <malloc.h> marks _aligned_* dllimport, which makes the
// compiler reference __imp__aligned_malloc and bypass the --wrap of _aligned_malloc.
extern "C" {
void *_aligned_malloc(std::size_t, std::size_t);
void *_aligned_realloc(void *, std::size_t, std::size_t);
}
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

using namespace heapcount;

namespace {
// Keeps every pointer alive and escaped so the optimizer cannot elide the calls.
void *volatile g_keep[64];
int g_n = 0;
void keep(void *p) { g_keep[g_n++] = p; }

struct Check {
    const char *name;
    Snapshot before;
    Snapshot after;
    std::uint64_t expect[kKinds];
};

int failures = 0;

void report(const char *name, const Snapshot &a, const Snapshot &b,
            const std::uint64_t (&expect)[kKinds]) {
    bool ok = true;
    std::printf("%-26s", name);
    for (int k = 0; k < kKinds; ++k) {
        std::uint64_t got = b.count[k] - a.count[k];
        if (got || expect[k])
            std::printf(" %s=%llu(exp %llu)", heapcount::name(Kind(k)), (unsigned long long)got,
                        (unsigned long long)expect[k]);
        ok = ok && got == expect[k];
    }
    std::printf("  %s\n", ok ? "PASS" : "FAIL");
    if (!ok)
        ++failures;
}

// Expected-count initializer: list of (kind, count) pairs.
struct Exp {
    std::uint64_t v[kKinds]{};
    Exp &set(Kind k, std::uint64_t n) {
        v[k] = n;
        return *this;
    }
};

void freeAll() {
    for (int i = 0; i < g_n; ++i)
        g_keep[i] = nullptr;
    g_n = 0;
}
} // namespace

int main() {
    // Each control: operations inside the window, then cleanup outside it.
    {
        Snapshot a = snapshot();
        for (int i = 0; i < 3; ++i)
            keep(::operator new(64));
        Snapshot b = snapshot();
        Exp e;
        e.set(NEW, 3);
        report("scalar new x3", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        keep(::operator new[](128));
        keep(::operator new[](256));
        Snapshot b = snapshot();
        Exp e;
        e.set(NEW_ARRAY, 2);
        report("new[] x2", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        keep(::operator new(32, std::nothrow));
        Snapshot b = snapshot();
        Exp e;
        e.set(NEW, 1);
        report("nothrow new x1", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        void *p = ::operator new(100, std::align_val_t(64));
        void *q = ::operator new(100, std::align_val_t(64));
        Snapshot b = snapshot();
        bool aligned = (reinterpret_cast<std::uintptr_t>(p) % 64) == 0 &&
                       (reinterpret_cast<std::uintptr_t>(q) % 64) == 0;
        keep(p);
        keep(q);
        Exp e;
        e.set(NEW_ALIGNED, 2);
        report("aligned new(64) x2", a, b, e.v);
        if (!aligned) {
            std::printf("  alignment check FAIL\n");
            ++failures;
        }
    }
    {
        Snapshot a = snapshot();
        keep(::operator new[](200, std::align_val_t(128)));
        Snapshot b = snapshot();
        Exp e;
        e.set(NEW_ARRAY_ALIGNED, 1);
        report("aligned new[](128) x1", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        keep(std::malloc(10));
        keep(std::malloc(20));
        Snapshot b = snapshot();
        Exp e;
        e.set(MALLOC, 2);
        report("malloc x2", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        keep(std::calloc(4, 8));
        keep(std::calloc(1, 16));
        Snapshot b = snapshot();
        Exp e;
        e.set(CALLOC, 2);
        report("calloc x2", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        void *p = std::malloc(16);
        void *r1 = std::realloc(p, 1024);     // grow
        void *r2 = std::realloc(nullptr, 32); // acts as malloc
        Snapshot b = snapshot();
        keep(r1);
        keep(r2);
        Exp e;
        e.set(MALLOC, 1).set(REALLOC, 2);
        report("malloc + realloc x2", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        void *p = ::_aligned_malloc(100, 64);
        void *q = ::_aligned_malloc(100, 64);
        Snapshot b = snapshot();
        bool aligned = (reinterpret_cast<std::uintptr_t>(p) % 64) == 0 &&
                       (reinterpret_cast<std::uintptr_t>(q) % 64) == 0;
        keep(p);
        keep(q);
        Exp e;
        e.set(ALIGNED_MALLOC, 2);
        report("_aligned_malloc(64) x2", a, b, e.v);
        if (!aligned) {
            std::printf("  alignment check FAIL\n");
            ++failures;
        }
    }
    {
        Snapshot a = snapshot();
        void *p = ::_aligned_malloc(64, 32);
        void *r = ::_aligned_realloc(p, 512, 32);
        Snapshot b = snapshot();
        keep(r);
        Exp e;
        e.set(ALIGNED_MALLOC, 1).set(ALIGNED_REALLOC, 1);
        report("_aligned_malloc+realloc", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        std::vector<int> v;
        v.reserve(1000);
        Snapshot b = snapshot();
        Exp e;
        e.set(NEW, 1);
        report("vector<int>.reserve", a, b, e.v);
    }
    {
        Snapshot a = snapshot();
        auto sp = std::make_shared<int>(5); // one allocation: control block + object
        Snapshot b = snapshot();
        Exp e;
        e.set(NEW, 1);
        report("make_shared<int>", a, b, e.v);
        (void)sp;
    }
    {
        Snapshot a = snapshot();
        std::string small = "short"; // SSO: no heap
        Snapshot b = snapshot();
        Exp e;
        report("std::string SSO (0)", a, b, e.v);
        (void)small;
    }
    {
        Snapshot a = snapshot();
        std::string big(200, 'x'); // heap
        Snapshot b = snapshot();
        Exp e;
        e.set(NEW, 1);
        report("std::string 200 chars", a, b, e.v);
        (void)big;
    }
    {
        Snapshot a = snapshot();
        Snapshot b = snapshot();
        Exp e;
        report("empty window (0)", a, b, e.v);
    }
    // First throw initializes libsupc++'s emergency pool (malloc/calloc/realloc); the
    // steady-state throw is measured after it.
    try {
        throw std::runtime_error("warm");
    } catch (const std::exception &) {
    }
    {
        Snapshot a = snapshot();
        try {
            throw std::runtime_error(
                "control"); // exception object via malloc, message string via new
        } catch (const std::exception &) {
        }
        Snapshot b = snapshot();
        Exp e;
        e.set(MALLOC, 1).set(NEW, 1);
        report("throw/catch (warm)", a, b, e.v);
    }

    {
        Snapshot a = snapshot();
        void *p = std::malloc(8);
        std::free(p);
        Snapshot b = snapshot();
        Exp e;
        e.set(MALLOC, 1);
        report("malloc+free (frees)", a, b, e.v);
        std::printf("frees delta: %llu (expect 1)\n", (unsigned long long)(b.frees - a.frees));
        if (b.frees - a.frees != 1)
            ++failures;
    }
    freeAll();

    std::printf("CONTROLS %s (%d failure(s))\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
