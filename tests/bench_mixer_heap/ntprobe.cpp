// ntprobe.cpp - process-wide NT heap probe (see ntprobe.h).
//
// Mechanism (x64 Windows, verified on this machine's ntdll):
//   Each target has five bytes of int3 padding immediately before its entry point, and its first
//   whole instructions are known (checked at runtime; install fails closed otherwise):
//     RtlAllocateHeap    40 53        push rbx          (displaces 2 bytes)
//     RtlReAllocateHeap  48 89 5C 24 08  mov [rsp+8],rbx    (displaces 5 bytes)
//     RtlFreeHeap        4C 89 44 24 18  mov [rsp+18h],r8  (displaces 5 bytes)
//   Patch, in this order, while no other thread exists yet:
//     entry-5 : E9 rel32  -> stub   (stub lies within +-2 GiB of ntdll, so rel32 reaches it)
//     entry+0 : EB F9     -> entry-5 (short jump back into the padding)
//   stub    : FF 25 00000000 <abs64 hook>
//   trampoline (RWX page): <displaced bytes> FF 25 00000000 <abs64 entry+n>
//   The hook increments an atomic counter and calls the trampoline with the same arguments.
// Code is patched in place, so every caller of the entry point is covered: IAT imports, pointers
// from GetProcAddress, and calls from other DLLs. Calls made by ntdll to its own unexported
// internals, and direct syscalls (NtAllocateVirtualMemory and similar), are NOT covered.
#include "ntprobe.h"

#include <windows.h>

#include <atomic>
#include <cstring>

namespace ntprobe {
namespace {

std::atomic<std::uint64_t> g_alloc{0};
std::atomic<std::uint64_t> g_realloc{0};
std::atomic<std::uint64_t> g_free{0};

using AllocFn = void *(*)(void *, ULONG, SIZE_T);
using ReallocFn = void *(*)(void *, ULONG, void *, SIZE_T);
using FreeFn = BOOLEAN (*)(void *, ULONG, void *);

AllocFn g_orig_alloc = nullptr;
ReallocFn g_orig_realloc = nullptr;
FreeFn g_orig_free = nullptr;

void *hook_alloc(void *h, ULONG f, SIZE_T s) {
    g_alloc.fetch_add(1, std::memory_order_relaxed);
    return g_orig_alloc(h, f, s);
}

void *hook_realloc(void *h, ULONG f, void *p, SIZE_T s) {
    g_realloc.fetch_add(1, std::memory_order_relaxed);
    return g_orig_realloc(h, f, p, s);
}

BOOLEAN hook_free(void *h, ULONG f, void *p) {
    g_free.fetch_add(1, std::memory_order_relaxed);
    return g_orig_free(h, f, p);
}

struct Target {
    const char *name;
    unsigned char prefix[5]; // expected whole-instruction bytes at entry
    unsigned n;              // displaced byte count (instruction boundary)
    void *hook;
    void **orig;
};

// Writes FF 25 00000000 <addr> (14 bytes) at dst.
void write_abs_jmp(unsigned char *dst, const void *addr) {
    static const unsigned char head[6] = {0xFF, 0x25, 0, 0, 0, 0};
    std::memcpy(dst, head, 6);
    const std::uintptr_t a = reinterpret_cast<std::uintptr_t>(addr);
    std::memcpy(dst + 6, &a, 8);
}

// Reserves one RWX page within +-1.5 GiB of target (rel32 reach from the padding jump).
unsigned char *alloc_near(std::uintptr_t target) {
    for (std::uint64_t d = 0; d < 0x60000000ULL; d += 0x10000) {
        for (int sign = 0; sign < 2; ++sign) {
            if (d == 0 && sign == 1)
                continue;
            if (sign == 1 && d > target)
                continue;
            const std::uintptr_t a = sign == 0 ? target + d : target - d;
            void *p = VirtualAlloc(reinterpret_cast<void *>(a), 4096, MEM_RESERVE | MEM_COMMIT,
                                   PAGE_EXECUTE_READWRITE);
            if (p)
                return static_cast<unsigned char *>(p);
        }
    }
    return nullptr;
}

bool padding_ok(const unsigned char *entry) {
    for (int i = 1; i <= 5; ++i)
        if (entry[-i] != 0xCC && entry[-i] != 0x90)
            return false;
    return true;
}

} // namespace

bool install(const char **why) {
    static bool installed = false;
    if (installed) {
        *why = "already installed";
        return false;
    }

    HMODULE nt = GetModuleHandleA("ntdll.dll");
    if (!nt) {
        *why = "ntdll not loaded";
        return false;
    }

    Target targets[3] = {
        {"RtlAllocateHeap",
         {0x40, 0x53, 0, 0, 0},
         2,
         reinterpret_cast<void *>(&hook_alloc),
         reinterpret_cast<void **>(&g_orig_alloc)},
        {"RtlReAllocateHeap",
         {0x48, 0x89, 0x5C, 0x24, 0x08},
         5,
         reinterpret_cast<void *>(&hook_realloc),
         reinterpret_cast<void **>(&g_orig_realloc)},
        {"RtlFreeHeap",
         {0x4C, 0x89, 0x44, 0x24, 0x18},
         5,
         reinterpret_cast<void *>(&hook_free),
         reinterpret_cast<void **>(&g_orig_free)},
    };

    // Phase 1: verify everything before writing anything.
    unsigned char *entry[3];
    for (int i = 0; i < 3; ++i) {
        entry[i] = static_cast<unsigned char *>(
            reinterpret_cast<void *>(GetProcAddress(nt, targets[i].name)));
        if (!entry[i]) {
            *why = "target export not found";
            return false;
        }
        if (!padding_ok(entry[i])) {
            *why = "no 5-byte padding before entry";
            return false;
        }
        if (std::memcmp(entry[i], targets[i].prefix, targets[i].n) != 0) {
            *why = "unexpected entry prologue bytes";
            return false;
        }
    }

    // Phase 2: stubs near ntdll, trampolines anywhere.
    unsigned char *stubs = alloc_near(reinterpret_cast<std::uintptr_t>(entry[0]));
    if (!stubs) {
        *why = "no page within rel32 reach of ntdll";
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        unsigned char *stub = stubs + 32 * i;
        write_abs_jmp(stub, targets[i].hook);

        unsigned char *tramp = static_cast<unsigned char *>(
            VirtualAlloc(nullptr, 64, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        if (!tramp) {
            *why = "trampoline allocation failed";
            return false;
        }
        std::memcpy(tramp, entry[i], targets[i].n);
        write_abs_jmp(tramp + targets[i].n, entry[i] + targets[i].n);
        *targets[i].orig = tramp;
    }

    // Phase 3: patch. Entry-5 first, then the short jump that activates it.
    for (int i = 0; i < 3; ++i) {
        unsigned char *e = entry[i];
        unsigned char *stub = stubs + 32 * i;
        const std::ptrdiff_t rel = stub - e; // next-IP of the rel32 is e (entry-5 + 5)
        if (rel > 0x7FFFFFFF || rel < -0x80000000LL) {
            *why = "stub out of rel32 range";
            return false;
        }
        DWORD old = 0;
        if (!VirtualProtect(e - 5, 5 + targets[i].n, PAGE_EXECUTE_READWRITE, &old)) {
            *why = "VirtualProtect failed";
            return false;
        }
        const std::int32_t r32 = static_cast<std::int32_t>(rel);
        e[-5] = 0xE9;
        std::memcpy(e - 4, &r32, 4);
        e[0] = 0xEB;
        e[1] = 0xF9; // rel8 = -7: next-IP entry+2 -> entry-5
        FlushInstructionCache(GetCurrentProcess(), e - 5, 5 + targets[i].n);
        VirtualProtect(e - 5, 5 + targets[i].n, old, &old);
    }

    installed = true;
    *why = "ok";
    return true;
}

Snapshot snapshot() {
    return {g_alloc.load(std::memory_order_relaxed), g_realloc.load(std::memory_order_relaxed),
            g_free.load(std::memory_order_relaxed)};
}

} // namespace ntprobe
