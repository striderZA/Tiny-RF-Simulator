#pragma once
// Exact heap-event counters shared by the allocation harness (see heap_counter.cpp).
#include <atomic>
#include <cstdint>

namespace heapcount {

enum Kind : int {
    NEW,
    NEW_ARRAY,
    NEW_ALIGNED,
    NEW_ARRAY_ALIGNED,
    MALLOC,
    CALLOC,
    REALLOC,
    ALIGNED_MALLOC,
    ALIGNED_REALLOC,
    kKinds
};

struct Snapshot {
    std::uint64_t count[kKinds];
    std::uint64_t bytes;
    std::uint64_t frees;
};

Snapshot snapshot();
const char *name(Kind k);
std::uint64_t total(const Snapshot &s);

} // namespace heapcount
