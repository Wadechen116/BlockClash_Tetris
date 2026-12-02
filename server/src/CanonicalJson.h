// Canonical JSON bytes per backend/P2P_CRYPTO.md "Canonical UTF-8 bytes" (bc-ticket-v1 encoder):
// recursive keys sorted by UTF-8 byte value, arrays in order, safe integers only (no fractions),
// NFC strings, protocol escaping, no whitespace. Returns nullopt for anything the contract rejects.
// maxBytes: 16 KiB for tickets/summaries/rules (the contract limit).
#pragma once
#include <QByteArray>
#include <QJsonValue>
#include <optional>

namespace bcs {
std::optional<QByteArray> canonicalJson(const QJsonValue& v, int maxBytes = 16 * 1024);
}
