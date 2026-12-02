// Portable deterministic PRNG (splitmix64). Bit-identical on every platform/compiler.
#pragma once
#include <cstdint>

namespace blockclash::detail {

inline uint64_t splitmix64(uint64_t& s) {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

// Unbiased integer in [0, n) via rejection; only integer ops, so identical everywhere.
inline uint32_t rngBelow(uint64_t& s, uint32_t n) {
    const uint64_t limit = UINT64_MAX - (UINT64_MAX % n);
    uint64_t v;
    do { v = splitmix64(s); } while (v >= limit);
    return static_cast<uint32_t>(v % n);
}

} // namespace blockclash::detail
