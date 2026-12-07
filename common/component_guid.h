#pragma once

// TRS-69: stable per-component GUIDs. One shared helper for the identity
// every project component carries in the project file: generation, the
// sanitation gate the matcher and the serializer validate with, and the
// deterministic live-circuit fallback for a never-saved component.
//
// Header-only and UI-free (simulator::common).

#include <atomic>
#include <cstdint>
#include <random>
#include <string>

namespace simulator::component_guid {

// A random 128-bit GUID in the canonical lowercase hyphenated
// 8-4-4-4-12 hex shape, with the RFC 4122 version-4 and variant bits set.
inline std::string generate() {
    // One thread-safe, function-local generator seeded once; MinGW's
    // libstdc++ random_device can crash under repeated or concurrent use, so
    // it is never called per invocation. A per-call counter mixed into the
    // splitmix64 state keeps two calls in the same tick from colliding.
    static std::mt19937_64 rng{std::random_device{}()};
    static std::atomic<std::uint64_t> counter{0};
    std::uint64_t s =
        rng() ^ (counter.fetch_add(1, std::memory_order_relaxed) * 0x9E3779B97F4A7C15ULL);
    const auto next = [&s]() {
        s += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    };

    const std::uint64_t a = next();
    std::uint64_t b = next();
    // Version 4 nibble is the first hex digit of the third group (position
    // 14): bits 63-60 of b. Variant 10xx is the first hex digit of the fourth
    // group (position 19): bits 47-44 of b, pattern 10xx.
    b = (b & ~0xF000000000000000ULL) | 0x4000000000000000ULL;
    b = (b | 0x0000800000000000ULL) & ~0x0000400000000000ULL;

    static const char *hex = "0123456789abcdef";
    std::string out;
    out.reserve(36);
    const auto push_hex = [&out](std::uint64_t value, int digits) {
        for (int i = digits - 1; i >= 0; --i)
            out.push_back(hex[(value >> (4 * i)) & 0xF]);
    };
    push_hex(a >> 32, 8);
    out.push_back('-');
    push_hex(a & 0xFFFF, 4);
    out.push_back('-');
    push_hex(b >> 48, 4);
    out.push_back('-');
    push_hex((b >> 32) & 0xFFFF, 4);
    out.push_back('-');
    push_hex(b & 0xFFFFFFFF, 12);
    return out;
}

// The one shape rule every GUID read or written passes: the sanitation gate,
// not a format gate. It accepts the generated shape and the deterministic
// fallback form, and rejects an empty string or one carrying whitespace,
// control characters, or braces.
inline bool isStable(const std::string &guid) {
    if (guid.empty())
        return false;
    for (const char c : guid) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '{' || c == '}')
            return false;
        if (static_cast<unsigned char>(c) < 0x20)
            return false;
    }
    return true;
}

// The live-circuit guarantee: a component created after the last load carries
// no file GUID, so the matcher still sees a unique stable identity derived
// from the component and graph node ids. Never written to a file.
inline std::string fallbackFor(int component_id, int graph_node_id) {
    return "component-" + std::to_string(component_id) + "-node-" + std::to_string(graph_node_id);
}

} // namespace simulator::component_guid
