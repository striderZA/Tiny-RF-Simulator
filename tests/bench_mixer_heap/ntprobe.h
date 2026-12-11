// ntprobe.h - process-wide heap-event counters at the NT heap layer.
//
// Every user-mode heap request in the process reaches ntdll's RtlAllocateHeap, RtlReAllocateHeap
// or RtlFreeHeap: kernel32/kernelbase HeapAlloc/HeapReAlloc/HeapFree/LocalAlloc/GlobalAlloc and
// the UCRT's malloc/calloc/realloc/free/_aligned_* (and their DLL-internal callers) all end in
// these functions. The probe patches the code of those three functions once, at process start,
// so direct IAT imports, GetProcAddress pointers and DLL-internal calls are all observed.
// See ntprobe.cpp for the mechanism and its checks.
#pragma once
#include <cstdint>

namespace ntprobe {

struct Snapshot {
    std::uint64_t alloc;   // RtlAllocateHeap calls
    std::uint64_t realloc; // RtlReAllocateHeap calls
    std::uint64_t free;    // RtlFreeHeap calls
};

// Installs the hooks. Returns false, with a static reason string in *why, if any target prologue
// does not match the expected bytes; in that case no hook is active and counts stay zero.
bool install(const char **why);

Snapshot snapshot();

} // namespace ntprobe
