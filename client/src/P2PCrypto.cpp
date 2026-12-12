#include "P2PCrypto.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <QtEndian>
#include <sodium.h>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <QSet>
#include <QJsonArray>

#ifndef BC_TICKET_KEYRING
#define BC_TICKET_KEYRING ""
#endif

namespace bcp2p {

bool cryptoInit() { static const int r = sodium_init(); return r >= 0; }
QByteArray b64(const QByteArray& raw) { return raw.toBase64(); }
std::optional<QByteArray> unb64(const QString& s, int expectedLen) {
    auto r = QByteArray::fromBase64Encoding(s.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!r || r.decoded.size() != expectedLen) return std::nullopt;
    return r.decoded;
}

// ---------------- SessionIdentity ----------------
SessionIdentity::SessionIdentity() { cryptoInit(); crypto_sign_keypair(pk_.data(), sk_.data()); }
SessionIdentity::~SessionIdentity() { sodium_memzero(sk_.data(), sk_.size()); }
QByteArray SessionIdentity::publicKey() const { return QByteArray(reinterpret_cast<const char*>(pk_.data()), int(pk_.size())); }
QByteArray SessionIdentity::sign(const QByteArray& msg) const {
    QByteArray sig(crypto_sign_BYTES, Qt::Uninitialized);
    crypto_sign_detached(reinterpret_cast<unsigned char*>(sig.data()), nullptr,
                         reinterpret_cast<const unsigned char*>(msg.constData()), quint64(msg.size()), sk_.data());
    return sig;
}
bool SessionIdentity::verify(const QByteArray& pub, const QByteArray& msg, const QByteArray& sig) {
    cryptoInit();
    if (pub.size() != crypto_sign_PUBLICKEYBYTES || sig.size() != crypto_sign_BYTES) return false;
    return crypto_sign_verify_detached(reinterpret_cast<const unsigned char*>(sig.constData()),
                                       reinterpret_cast<const unsigned char*>(msg.constData()), quint64(msg.size()),
                                       reinterpret_cast<const unsigned char*>(pub.constData())) == 0;
}

// ---------------- SecureChannel ----------------
SecureChannel::SecureChannel() { cryptoInit(); crypto_kx_keypair(kxPk_.data(), kxSk_.data()); }
SecureChannel::~SecureChannel() {
    sodium_memzero(kxSk_.data(), kxSk_.size()); sodium_memzero(rxKey_.data(), rxKey_.size()); sodium_memzero(txKey_.data(), txKey_.size());
}
QByteArray SecureChannel::kxPublic() const { return QByteArray(reinterpret_cast<const char*>(kxPk_.data()), int(kxPk_.size())); }
bool SecureChannel::derive(const QByteArray& peer, bool asServer) {
    if (ready_ || peer.size() != crypto_kx_PUBLICKEYBYTES) return false;
    const auto* pp = reinterpret_cast<const unsigned char*>(peer.constData());
    const int r = asServer ? crypto_kx_server_session_keys(rxKey_.data(), txKey_.data(), kxPk_.data(), kxSk_.data(), pp)
                           : crypto_kx_client_session_keys(rxKey_.data(), txKey_.data(), kxPk_.data(), kxSk_.data(), pp);
    sodium_memzero(kxSk_.data(), kxSk_.size());   // forward secrecy: ephemeral secret no longer needed
    ready_ = r == 0;
    return ready_;
}
namespace {
void nonceFor(quint64 counter, unsigned char nonce[crypto_aead_chacha20poly1305_IETF_NPUBBYTES]) {
    std::memset(nonce, 0, crypto_aead_chacha20poly1305_IETF_NPUBBYTES);
    qToBigEndian<quint64>(counter, nonce + 4);
}
}
QByteArray SecureChannel::seal(const QByteArray& pt) {
    if (!ready_) return {};
    QByteArray out(8 + pt.size() + int(crypto_aead_chacha20poly1305_IETF_ABYTES), Qt::Uninitialized);
    auto* o = reinterpret_cast<unsigned char*>(out.data());
    qToBigEndian<quint64>(tx_, o);
    unsigned char nonce[crypto_aead_chacha20poly1305_IETF_NPUBBYTES]; nonceFor(tx_, nonce);
    unsigned long long clen = 0;
    crypto_aead_chacha20poly1305_ietf_encrypt(o + 8, &clen, reinterpret_cast<const unsigned char*>(pt.constData()), quint64(pt.size()),
                                              o, 8, nullptr, nonce, txKey_.data());
    ++tx_;
    out.resize(8 + int(clen));
    return out;
}
std::optional<QByteArray> SecureChannel::open(const QByteArray& f, OpenError* err) {
    auto bad = [&](OpenError e) { if (err) *err = e; return std::optional<QByteArray>(); };
    if (!ready_) return bad(OpenError::NotReady);
    if (f.size() < 8 + int(crypto_aead_chacha20poly1305_IETF_ABYTES)) return bad(OpenError::Short);
    const auto* in = reinterpret_cast<const unsigned char*>(f.constData());
    const quint64 ctr = qFromBigEndian<quint64>(in);
    if (ctr != rx_) return bad(OpenError::Replay);
    unsigned char nonce[crypto_aead_chacha20poly1305_IETF_NPUBBYTES]; nonceFor(ctr, nonce);
    QByteArray pt(f.size() - 8 - int(crypto_aead_chacha20poly1305_IETF_ABYTES), Qt::Uninitialized);
    unsigned long long plen = 0;
    if (crypto_aead_chacha20poly1305_ietf_decrypt(reinterpret_cast<unsigned char*>(pt.data()), &plen, nullptr, in + 8, quint64(f.size() - 8),
                                                  in, 8, nonce, rxKey_.data()) != 0)
        return bad(OpenError::Auth);
    ++rx_;
    pt.resize(int(plen));
    if (err) *err = OpenError::Ok;
    return pt;
}

// ---------------- canonical JSON ----------------
namespace {
constexpr double kMaxSafe = 9007199254740991.0;
struct Canon {
    QByteArray out; int maxBytes; int values = 0;
    bool str(const QString& s) {
        if (s.normalized(QString::NormalizationForm_C) != s) return false;   // must already be NFC
        for (int i = 0; i < s.size(); ++i) {   // lone surrogates are not Unicode scalar values
            const QChar c = s.at(i);
            if (c.isHighSurrogate()) { if (i + 1 >= s.size() || !s.at(i + 1).isLowSurrogate()) return false; ++i; }
            else if (c.isLowSurrogate()) return false;
        }
        out += '"';
        const QByteArray u = s.toUtf8();
        for (char ch : u) {
            const unsigned char c = static_cast<unsigned char>(ch);
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", c); out += buf; }
                else out += ch;
            }
        }
        out += '"';
        return true;
    }
    bool val(const QJsonValue& v, int depth) {
        if (depth > 16 || ++values > 2048 || out.size() > maxBytes) return false;
        switch (v.type()) {
        case QJsonValue::Null: out += "null"; return true;
        case QJsonValue::Bool: out += v.toBool() ? "true" : "false"; return true;
        case QJsonValue::Double: {
            const double d = v.toDouble();
            if (!std::isfinite(d) || d != std::floor(d) || std::fabs(d) > kMaxSafe) return false;
            if (d == 0 && std::signbit(d)) return false;   // negative zero
            out += QByteArray::number(qint64(d)); return true;
        }
        case QJsonValue::String: return str(v.toString());
        case QJsonValue::Array: {
            const QJsonArray a = v.toArray();
            if (a.size() > 1024) return false;
            out += '[';
            for (int i = 0; i < a.size(); ++i) { if (i) out += ','; if (!val(a.at(i), depth + 1)) return false; }
            out += ']'; return true;
        }
        case QJsonValue::Object: {
            const QJsonObject o = v.toObject();
            if (o.size() > 128) return false;
            QList<QByteArray> keys;
            for (auto it = o.begin(); it != o.end(); ++it) {
                const QString k = it.key();
                if (k.isEmpty()) return false;
                for (QChar c : k) if (c.unicode() < 0x20 || c.unicode() > 0x7e) return false;   // printable ASCII
                keys << k.toLatin1();
            }
            std::sort(keys.begin(), keys.end());   // ASCII byte order
            out += '{';
            bool first = true;
            for (const QByteArray& k : keys) {
                if (!first) out += ',';
                first = false;
                if (!str(QString::fromLatin1(k))) return false;
                out += ':';
                if (!val(o.value(QString::fromLatin1(k)), depth + 1)) return false;
            }
            out += '}'; return true;
        }
        default: return false;
        }
    }
};
}  // namespace
std::optional<QByteArray> canonicalJson(const QJsonValue& v, int maxBytes) {
    Canon c; c.maxBytes = maxBytes;
    if (!c.val(v, 0) || c.out.size() > maxBytes) return std::nullopt;
    return c.out;
}

bool jsonHasDuplicateKeys(const QByteArray& j) {
    // Minimal structural scan: tracks keys per object; strings are compared after unescaping-free
    // raw comparison of their source bytes plus decoded form via QJsonDocument for escapes.
    struct Frame { bool object; QSet<QString> keys; bool expectKey; };
    QList<Frame> st;
    int i = 0; const int n = int(j.size());   // callers cap input far below INT_MAX
    auto readString = [&](QString* outS) -> bool {
        const int start = i; ++i;
        while (i < n && j[i] != '"') { if (j[i] == '\\') ++i; ++i; }
        if (i >= n) return false;
        ++i;
        const QByteArray lit = "[" + j.mid(start, i - start) + "]";
        const auto d = QJsonDocument::fromJson(lit);
        if (!d.isArray() || d.array().size() != 1) return false;
        *outS = d.array().at(0).toString();
        return true;
    };
    while (i < n) {
        const char c = j[i];
        if (c == '{') { st.append({true, {}, true}); ++i; }
        else if (c == '[') { st.append({false, {}, false}); ++i; }
        else if (c == '}' || c == ']') { if (!st.isEmpty()) st.removeLast(); ++i; }
        else if (c == ',') { if (!st.isEmpty() && st.last().object) st.last().expectKey = true; ++i; }
        else if (c == '"') {
            QString s; if (!readString(&s)) return true;   // malformed counts as unsafe
            if (!st.isEmpty() && st.last().object && st.last().expectKey) {
                if (st.last().keys.contains(s)) return true;
                st.last().keys.insert(s); st.last().expectKey = false;
            }
        } else ++i;
    }
    return false;
}

QByteArray b64u(const QByteArray& raw) { return raw.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals); }
std::optional<QByteArray> unb64u(const QString& s, int expectedLen) {
    const QByteArray in = s.toLatin1();
    for (char c : in) if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) return std::nullopt;
    auto r = QByteArray::fromBase64Encoding(in, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!r || r.decoded.size() != expectedLen || b64u(r.decoded) != in) return std::nullopt;   // canonical only
    return r.decoded;
}
QByteArray sha256(const QByteArray& d) { return QCryptographicHash::hash(d, QCryptographicHash::Sha256); }
QByteArray domainSigningBytes(const char* domain, const QByteArray& canonical) {
    QByteArray m(domain); m.append('\0'); m.append(canonical); return m;
}


// ---------------- Tickets ----------------
const char* ticketErrorName(TicketError e) {
    switch (e) {
    case TicketError::Ok: return "ok";
    case TicketError::Malformed: return "malformed";
    case TicketError::UnknownKey: return "unknown_issuer_key";
    case TicketError::WrongRules: return "wrong_rules_version";
    case TicketError::BadSignature: return "bad_signature";
    case TicketError::NotYetValid: return "not_yet_valid";
    case TicketError::Expired: return "expired";
    case TicketError::WrongMatch: return "wrong_match";
    case TicketError::WrongSeed: return "wrong_seed";
    case TicketError::WrongPeer: return "wrong_peer";
    case TicketError::WrongPlayer: return "wrong_player";
    case TicketError::SessionKeyMismatch: return "session_key_mismatch";
    }
    return "?";
}
Keyring TicketVerifier::builtinKeyring() { return parseKeyring(QString::fromLatin1(BC_TICKET_KEYRING)); }
Keyring TicketVerifier::parseKeyring(const QString& spec) {
    Keyring k;
    for (const QString& e : spec.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const qsizetype eq = e.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        auto pk = unb64u(e.mid(eq + 1).trimmed(), 32);
        if (pk) k.insert(e.left(eq).trimmed(), *pk);
    }
    return k;
}
TicketVerifier::TicketVerifier(const Keyring& k) : keys_(k) { cryptoInit(); }

namespace {
const QRegularExpression& identRe() { static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_.:-]+$")); return re; }
bool ident(const QJsonObject& o, const char* k, QString& out, int maxLen) {
    const QJsonValue v = o.value(QLatin1String(k));
    if (!v.isString()) return false;
    const QString s = v.toString();
    if (s.isEmpty() || s.size() > maxLen || !identRe().match(s).hasMatch()) return false;
    out = s; return true;
}
bool safeInt(const QJsonObject& o, const char* k, qint64& out, qint64 lo, qint64 hi) {
    const QJsonValue v = o.value(QLatin1String(k));
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    if (!std::isfinite(d) || d != std::floor(d) || d < double(lo) || d > double(hi)) return false;
    out = qint64(d); return true;
}
bool canonicalU64(const QString& s, quint64& out) {
    if (s.isEmpty() || s.size() > 20) return false;
    for (QChar c : s) if (c < QLatin1Char('0') || c > QLatin1Char('9')) return false;
    if (s.size() > 1 && s.at(0) == QLatin1Char('0')) return false;
    bool ok = false; out = s.toULongLong(&ok); return ok;
}
}  // namespace

std::optional<QByteArray> TicketVerifier::signingBytes(const QJsonObject& t) {
    QJsonObject u = t; u.remove(QStringLiteral("sig"));
    auto c = canonicalJson(u);
    if (!c) return std::nullopt;
    return domainSigningBytes(kTicketDomain, *c);
}

std::optional<Ticket> TicketVerifier::parse(const QJsonObject& o) {
    static const QStringList kFields = {"v", "kid", "ticketId", "matchId", "seed", "playerId", "peerPlayerId", "items",
                                        "rulesVersion", "sessionPubKey", "issuedAt", "expiresAt", "sig"};
    for (auto it = o.begin(); it != o.end(); ++it) if (!kFields.contains(it.key())) return std::nullopt;   // unknown / alg fields
    for (const QString& f : kFields) if (f != QLatin1String("sig") && !o.contains(f)) return std::nullopt;
    Ticket t; qint64 v, ia, ea;
    if (!safeInt(o, "v", v, 1, 1) || !ident(o, "kid", t.kid, 64) || !ident(o, "ticketId", t.ticketId, 128) ||
        !ident(o, "matchId", t.matchId, 128) || !ident(o, "playerId", t.playerId, 128) || !ident(o, "peerPlayerId", t.peerPlayerId, 128) ||
        !ident(o, "rulesVersion", t.rulesVersion, 64) || !safeInt(o, "issuedAt", ia, 0, 9007199254740991LL) ||
        !safeInt(o, "expiresAt", ea, 0, 9007199254740991LL))
        return std::nullopt;
    if (t.playerId == t.peerPlayerId) return std::nullopt;
    t.v = int(v); t.issuedAt = ia; t.expiresAt = ea;
    if (ea - ia < 1 || ea - ia > 900) return std::nullopt;
    const QJsonValue sv = o.value(QStringLiteral("seed"));
    if (!sv.isString() || !canonicalU64(sv.toString(), t.seed)) return std::nullopt;
    const QJsonValue pkv = o.value(QStringLiteral("sessionPubKey"));
    if (!pkv.isString()) return std::nullopt;
    auto pk = unb64u(pkv.toString(), 32); if (!pk) return std::nullopt;
    t.sessionPubKey = *pk;
    const QJsonValue iv = o.value(QStringLiteral("items"));
    if (!iv.isArray() || iv.toArray().size() > 8) return std::nullopt;
    for (const auto& x : iv.toArray()) {
        if (!x.isObject()) return std::nullopt;
        const auto io = x.toObject();
        if (io.size() != 3) return std::nullopt;
        TicketItem it; qint64 slot, uses;
        if (!safeInt(io, "slot", slot, 0, 7) || !ident(io, "sku", it.sku, 64) || !safeInt(io, "uses", uses, 1, 99)) return std::nullopt;
        it.slot = int(slot); it.uses = int(uses);
        for (const auto& y : t.items) if (y.slot == it.slot) return std::nullopt;
        t.items.append(it);
    }
    return t;
}

TicketError TicketVerifier::verify(const QJsonObject& o, const Expect& e, Ticket* out) const {
    const QJsonValue sv = o.value(QStringLiteral("sig"));
    if (!sv.isString()) return TicketError::Malformed;
    auto sig = unb64u(sv.toString(), 64);
    auto t = parse(o);
    auto msg = signingBytes(o);
    if (!sig || !t || !msg) return TicketError::Malformed;
    const auto key = keys_.constFind(t->kid);
    if (key == keys_.constEnd()) return TicketError::UnknownKey;
    if (!SessionIdentity::verify(*key, *msg, *sig)) return TicketError::BadSignature;
    if (e.nowSecs < t->issuedAt) return TicketError::NotYetValid;
    if (e.nowSecs >= t->expiresAt) return TicketError::Expired;
    if (t->matchId != e.matchId) return TicketError::WrongMatch;
    if (!e.seed || t->seed != *e.seed) return TicketError::WrongSeed;
    if (t->rulesVersion != e.rulesVersion) return TicketError::WrongRules;
    if (t->playerId != e.playerId) return TicketError::WrongPlayer;
    if (t->peerPlayerId != e.peerPlayerId) return TicketError::WrongPeer;
    if (t->sessionPubKey != e.sessionPubKey) return TicketError::SessionKeyMismatch;
    if (out) *out = *t;
    return TicketError::Ok;
}

QJsonObject signTicketForTest(QJsonObject t, const QByteArray& seed32) {
    cryptoInit();
    unsigned char pk[32], sk[64];
    crypto_sign_seed_keypair(pk, sk, reinterpret_cast<const unsigned char*>(seed32.constData()));
    t.remove(QStringLiteral("sig"));
    const QByteArray msg = TicketVerifier::signingBytes(t).value_or(QByteArray());
    QByteArray sig(64, Qt::Uninitialized);
    crypto_sign_detached(reinterpret_cast<unsigned char*>(sig.data()), nullptr, reinterpret_cast<const unsigned char*>(msg.constData()),
                         quint64(msg.size()), sk);
    sodium_memzero(sk, sizeof sk);
    t.insert(QStringLiteral("sig"), QString::fromLatin1(b64u(sig)));
    return t;
}

}  // namespace bcp2p
