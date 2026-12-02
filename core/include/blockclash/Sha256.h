// BlockClash core: small dependency-free SHA-256 (FIPS 180-4). Pure C++17, platform-independent
// (big-endian message schedule built byte-by-byte, no type punning). Used for the P2P settlement
// digest of Game::stateBytes(); stateHash() (CRC32) stays the cheap per-frame desync check.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace blockclash {

class Sha256 {
public:
    using Digest = std::array<uint8_t, 32>;
    Sha256();
    void update(const uint8_t* data, size_t len);
    void update(const std::vector<uint8_t>& data) { update(data.data(), data.size()); }
    Digest finish();                      // pads and returns the digest; object must be reset() to reuse
    void reset();

    static Digest hash(const uint8_t* data, size_t len);
    static Digest hash(const std::vector<uint8_t>& data) { return hash(data.data(), data.size()); }
    static std::string toHex(const Digest& d);   // lowercase, 64 chars

private:
    void block(const uint8_t* p);
    std::array<uint32_t, 8> h_;
    std::array<uint8_t, 64> buf_;
    size_t bufLen_ = 0;
    uint64_t totalLen_ = 0;               // bytes
};

} // namespace blockclash
