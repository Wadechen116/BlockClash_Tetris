// Shared helpers: CSPRNG ids/tokens, hashing, time.
#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <cstdint>

namespace bcs {

inline qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QByteArray randomBytes(int n);          // QRandomGenerator::system() (OS CSPRNG)
quint64 randomU64();
QString randomHex(int bytes);
QString newId(const char* prefix);      // prefix + 128-bit hex
QString generateToken();                // 256-bit, base64url without padding (43 chars)
QString hashToken(const QString& token);// SHA-256, lowercase hex (64 chars)
QString randomCode(int len);            // human-friendly code, unambiguous alphabet

// Deterministic 64-bit mixer (SplitMix64 finalizer); used for derived seeds.
constexpr uint64_t mix64(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

}  // namespace bcs
