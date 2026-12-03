#pragma once
// P2P security primitives (libsodium): ephemeral Ed25519 session identity, X25519 key exchange +
// ChaCha20-Poly1305-IETF framed channel with strict counters, and server-signed item tickets.
// See docs/PROTOCOL.md "P2P 道具合法性".
#include <QByteArray>
#include <QHash>
#include <QJsonValue>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <array>
#include <optional>

namespace bcp2p {

bool cryptoInit();   // sodium_init(); safe to call repeatedly
QByteArray b64(const QByteArray& raw);
std::optional<QByteArray> unb64(const QString& s, int expectedLen);

// Per-match ephemeral signing key. The secret never leaves memory and is wiped on destruction.
class SessionIdentity {
public:
    SessionIdentity();                    // generates a fresh keypair
    ~SessionIdentity();
    SessionIdentity(const SessionIdentity&) = delete;
    SessionIdentity& operator=(const SessionIdentity&) = delete;
    QByteArray publicKey() const;         // 32 bytes
    QByteArray sign(const QByteArray& msg) const;   // 64-byte detached signature
    static bool verify(const QByteArray& pub, const QByteArray& msg, const QByteArray& sig);
private:
    std::array<unsigned char, 32> pk_{};
    std::array<unsigned char, 64> sk_{};
};

// Encrypted channel. Frame payload = 8-byte big-endian counter || AEAD ciphertext (AD = counter).
// Counters start at 0 per direction and must arrive exactly in order: replays, drops, reordering
// and any bit flip are rejected.
class SecureChannel {
public:
    SecureChannel();
    ~SecureChannel();
    SecureChannel(const SecureChannel&) = delete;
    SecureChannel& operator=(const SecureChannel&) = delete;
    QByteArray kxPublic() const;                          // our X25519 public key
    bool derive(const QByteArray& peerKxPub, bool asServer);   // host = server role
    bool ready() const { return ready_; }
    QByteArray seal(const QByteArray& plaintext);
    enum class OpenError { Ok, NotReady, Short, Replay, Auth };
    std::optional<QByteArray> open(const QByteArray& frame, OpenError* err = nullptr);
    quint64 txCounter() const { return tx_; }
    quint64 rxCounter() const { return rx_; }
private:
    std::array<unsigned char, 32> kxPk_{}, kxSk_{}, rxKey_{}, txKey_{};
    quint64 tx_ = 0, rx_ = 0;
    bool ready_ = false;
};

// ---------------- canonical JSON (backend/P2P_CRYPTO.md "Canonical UTF-8 bytes") ----------------
// Recursive ASCII-sorted keys, no whitespace, safe integers only, NFC strings, protocol-specific escaping.
// Returns nullopt for anything the contract rejects. maxBytes: 16 KiB for tickets/summaries.
std::optional<QByteArray> canonicalJson(const QJsonValue& v, int maxBytes = 16 * 1024);
// QJsonDocument silently keeps the last duplicate key; trust decisions must reject duplicates first.
bool jsonHasDuplicateKeys(const QByteArray& json);
QByteArray b64u(const QByteArray& raw);                                   // base64url, no padding
std::optional<QByteArray> unb64u(const QString& s, int expectedLen);      // canonical only
QByteArray sha256(const QByteArray& data);

inline constexpr char kTicketDomain[] = "Tetris/P2P/ticket/v1";   // + 0x00
inline constexpr char kResultDomain[] = "Tetris/P2P/result/v1";   // + 0x00
QByteArray domainSigningBytes(const char* domain, const QByteArray& canonical);

// ---------------- bc-ticket-v1 ----------------
struct TicketItem { int slot = 0; QString sku; int uses = 0; };
struct Ticket {
    int v = 0;
    QString kid, ticketId, matchId, playerId, peerPlayerId, rulesVersion;
    quint64 seed = 0;
    QList<TicketItem> items;
    QByteArray sessionPubKey;   // 32 bytes
    qint64 issuedAt = 0, expiresAt = 0;   // unix seconds
};
enum class TicketError { Ok, Malformed, UnknownKey, BadSignature, NotYetValid, Expired, WrongMatch, WrongSeed, WrongRules,
                         WrongPeer, WrongPlayer, SessionKeyMismatch };
const char* ticketErrorName(TicketError e);

using Keyring = QHash<QString, QByteArray>;   // kid -> raw32 Ed25519 issuer public key

class TicketVerifier {
public:
    explicit TicketVerifier(const Keyring& trusted = builtinKeyring());
    // Build-time BC_TICKET_KEYRING ("kid=base64url,..."). Empty by default: no issuer is trusted,
    // so P2P items stay disabled. The public RFC 8032 fixture key is NEVER shipped as a default.
    static Keyring builtinKeyring();
    // Same "kid=base64url(raw32),..." parser as builtinKeyring(), for a runtime spec (opt-in live E2E test only;
    // production code trusts only the build-time keyring).
    static Keyring parseKeyring(const QString& spec);
    bool hasTrustedKeys() const { return !keys_.isEmpty(); }
    static std::optional<QByteArray> signingBytes(const QJsonObject& ticket);   // domain || canonical(ticket \ sig)

    // Expected context comes from the authenticated backend/handshake, never from the ticket itself.
    struct Expect {
        QString matchId;
        std::optional<quint64> seed;
        QString rulesVersion;
        QString playerId;            // ticket.playerId (owner)
        QString peerPlayerId;        // ticket.peerPlayerId
        QByteArray sessionPubKey;    // ticket.sessionPubKey
        qint64 nowSecs = 0;          // issuedAt <= now < expiresAt, no skew allowance
    };
    TicketError verify(const QJsonObject& ticket, const Expect& e, Ticket* out = nullptr) const;
    static std::optional<Ticket> parse(const QJsonObject& ticket);   // strict schema (exact field set)
private:
    Keyring keys_;
};

// Test helper: sign an unsigned ticket with an Ed25519 key from a 32-byte seed (domain-separated).
QJsonObject signTicketForTest(QJsonObject unsignedTicket, const QByteArray& seed32);

}  // namespace bcp2p
