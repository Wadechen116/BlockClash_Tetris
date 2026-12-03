// Input validation helpers: display names, ids, typed JSON field access (schema checks).
#pragma once
#include <QJsonObject>
#include <QString>
#include <optional>

namespace bcs {

// Mirrors backend/src/validation.ts playerName(): NFC-normalize, trim exactly the characters
// ECMAScript String.prototype.trim removes, then require 1..24 Unicode code points with no
// control (Cc) or format (Cf) characters. Lone surrogates are rejected. Returns the normalized
// name (what the backend stores) or nullopt.
std::optional<QString> normalizeDisplayName(const QString& raw);

bool isValidPurchaseId(const QString& s);   // backend: 8..128 chars [A-Za-z0-9_.:-]
bool isValidUuid(const QString& s);         // backend player ids (canonical 8-4-4-4-12 hex)
bool isValidSku(const QString& s);          // backend identifier: 1..64 chars [A-Za-z0-9_.:-]
bool isValidCode(const QString& s, int len); // party / p2p codes
// backend p2p/contracts.ts rawBase64url(v, 32): canonical unpadded base64url of exactly 32 bytes
bool isValidSessionPubKey(const QString& s);

// Field readers: return false when the field is missing (if required) or of the wrong type /
// out of range. Absent optional fields leave *out untouched and return true.
bool readString(const QJsonObject& o, const char* key, QString* out, int maxLen, bool required);
bool readInt(const QJsonObject& o, const char* key, qint64* out, qint64 lo, qint64 hi, bool required);

}  // namespace bcs
