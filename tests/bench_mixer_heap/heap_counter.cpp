// heap_counter.cpp - exact heap-event counting for a MinGW-w64 executable.
//
// Mechanism: GNU ld --wrap. Every undefined reference to malloc/calloc/realloc/
// free/_aligned_malloc/_aligned_realloc/_aligned_free in the link (our objects,
// static libstdc++/libsupc++/libgcc, and the static mixer/node_graph/logging
// libs) is redirected to __wrap_* below, which bumps an atomic counter and calls
// the real CRT entry (__real_*). Replacement operator new/delete (all standard
// variants, incl. align_val_t and nothrow) are defined here too and call the
// __real_* CRT functions directly, so each allocation is counted exactly once.
//
// Requires link flags: -static -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,
//   --wrap=free,--wrap=_aligned_malloc,--wrap=_aligned_realloc,--wrap=_aligned_free
// Coverage limit: calls made from inside the dynamically linked msvcrt/ucrt DLL
// (and kernel32 HeapAlloc used directly) are NOT visible; see report.

#include "heap_counter.h"

#include <cstdlib>
#include <new>

extern "C" {
void *__real_malloc(std::size_t);
void *__real_calloc(std::size_t, std::size_t);
void *__real_realloc(void *, std::size_t);
void __real_free(void *);
void *__real__aligned_malloc(std::size_t, std::size_t);
void *__real__aligned_realloc(void *, std::size_t, std::size_t);
void __real__aligned_free(void *);
}

namespace heapcount {
namespace {
std::atomic<std::uint64_t> g_count[kKinds];
std::atomic<std::uint64_t> g_bytes{0};
std::atomic<std::uint64_t> g_frees{0};

inline void bump(Kind k, std::size_t bytes) {
    g_count[k].fetch_add(1, std::memory_order_relaxed);
    g_bytes.fetch_add(bytes, std::memory_order_relaxed);
}

void *plain_new(std::size_t n, Kind k, bool nothrow) {
    bump(k, n);
    void *p = __real_malloc(n ? n : 1);
    if (!p && !nothrow)
        throw std::bad_alloc();
    return p;
}

void *aligned_new(std::size_t n, std::size_t align, Kind k, bool nothrow) {
    bump(k, n);
    void *p = __real__aligned_malloc(n ? n : 1, align);
    if (!p && !nothrow)
        throw std::bad_alloc();
    return p;
}

void free_counted(void *p) {
    if (!p)
        return;
    g_frees.fetch_add(1, std::memory_order_relaxed);
}
} // namespace

Snapshot snapshot() {
    Snapshot s{};
    for (int k = 0; k < kKinds; ++k)
        s.count[k] = g_count[k].load(std::memory_order_relaxed);
    s.bytes = g_bytes.load(std::memory_order_relaxed);
    s.frees = g_frees.load(std::memory_order_relaxed);
    return s;
}

const char *name(Kind k) {
    static const char *const names[kKinds] = {"new",           "new[]",          "new_aligned",
                                              "new_aligned[]", "malloc",         "calloc",
                                              "realloc",       "aligned_malloc", "aligned_realloc"};
    return names[k];
}

std::uint64_t total(const Snapshot &s) {
    std::uint64_t t = 0;
    for (int k = 0; k < kKinds; ++k)
        t += s.count[k];
    return t;
}

} // namespace heapcount

// ---- C++ operator new / delete (all standard forms) ------------------------

using heapcount::Kind;

void *operator new(std::size_t n) { return heapcount::plain_new(n, heapcount::NEW, false); }
void *operator new[](std::size_t n) { return heapcount::plain_new(n, heapcount::NEW_ARRAY, false); }
void *operator new(std::size_t n, const std::nothrow_t &) noexcept {
    return heapcount::plain_new(n, heapcount::NEW, true);
}
void *operator new[](std::size_t n, const std::nothrow_t &) noexcept {
    return heapcount::plain_new(n, heapcount::NEW_ARRAY, true);
}
void *operator new(std::size_t n, std::align_val_t a) {
    return heapcount::aligned_new(n, std::size_t(a), heapcount::NEW_ALIGNED, false);
}
void *operator new[](std::size_t n, std::align_val_t a) {
    return heapcount::aligned_new(n, std::size_t(a), heapcount::NEW_ARRAY_ALIGNED, false);
}
void *operator new(std::size_t n, std::align_val_t a, const std::nothrow_t &) noexcept {
    return heapcount::aligned_new(n, std::size_t(a), heapcount::NEW_ALIGNED, true);
}
void *operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t &) noexcept {
    return heapcount::aligned_new(n, std::size_t(a), heapcount::NEW_ARRAY_ALIGNED, true);
}

void operator delete(void *p) noexcept {
    heapcount::free_counted(p);
    __real_free(p);
}
void operator delete[](void *p) noexcept {
    heapcount::free_counted(p);
    __real_free(p);
}
void operator delete(void *p, std::size_t) noexcept {
    heapcount::free_counted(p);
    __real_free(p);
}
void operator delete[](void *p, std::size_t) noexcept {
    heapcount::free_counted(p);
    __real_free(p);
}
void operator delete(void *p, const std::nothrow_t &) noexcept {
    heapcount::free_counted(p);
    __real_free(p);
}
void operator delete[](void *p, const std::nothrow_t &) noexcept {
    heapcount::free_counted(p);
    __real_free(p);
}

void operator delete(void *p, std::align_val_t) noexcept {
    heapcount::free_counted(p);
    __real__aligned_free(p);
}
void operator delete[](void *p, std::align_val_t) noexcept {
    heapcount::free_counted(p);
    __real__aligned_free(p);
}
void operator delete(void *p, std::size_t, std::align_val_t) noexcept {
    heapcount::free_counted(p);
    __real__aligned_free(p);
}
void operator delete[](void *p, std::size_t, std::align_val_t) noexcept {
    heapcount::free_counted(p);
    __real__aligned_free(p);
}
void operator delete(void *p, std::align_val_t, const std::nothrow_t &) noexcept {
    heapcount::free_counted(p);
    __real__aligned_free(p);
}
void operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept {
    heapcount::free_counted(p);
    __real__aligned_free(p);
}

// ---- C heap (linked through --wrap) ---------------------------------------

extern "C" {

void *__wrap_malloc(std::size_t n) {
    heapcount::bump(heapcount::MALLOC, n);
    return __real_malloc(n);
}

void *__wrap_calloc(std::size_t c, std::size_t n) {
    heapcount::bump(heapcount::CALLOC, c * n);
    return __real_calloc(c, n);
}

void *__wrap_realloc(void *p, std::size_t n) {
    heapcount::bump(heapcount::REALLOC, n);
    return __real_realloc(p, n);
}

void __wrap_free(void *p) {
    heapcount::free_counted(p);
    __real_free(p);
}

void *__wrap__aligned_malloc(std::size_t n, std::size_t align) {
    heapcount::bump(heapcount::ALIGNED_MALLOC, n);
    return __real__aligned_malloc(n, align);
}

void *__wrap__aligned_realloc(void *p, std::size_t n, std::size_t align) {
    heapcount::bump(heapcount::ALIGNED_REALLOC, n);
    return __real__aligned_realloc(p, n, align);
}

void __wrap__aligned_free(void *p) {
    heapcount::free_counted(p);
    __real__aligned_free(p);
}

} // extern "C"
