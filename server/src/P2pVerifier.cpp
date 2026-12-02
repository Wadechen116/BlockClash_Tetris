#include "P2pVerifier.h"
#include "CanonicalJson.h"
#include "Common.h"
#include "ItemRulesDoc.h"
#include "Log.h"
#include "MatchSim.h"
#include "Validation.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QThreadPool>
#include <QTimer>
#include <blockclash/Sha256.h>
#include <sodium.h>
#include <cmath>
#include <set>

namespace bcs {
namespace {

constexpr int kMaxFinalFrame = 54000;
constexpr qsizetype kMaxLogBytes = 2 * 1024 * 1024;

bool intIn(const QJsonValue& v, qint64 lo, qint64 hi, qint64* out) {
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    if (!std::isfinite(d) || d != std::floor(d) || d < static_cast<double>(lo) || d > static_cast<double>(hi)) return false;
    *out = static_cast<qint64>(d);
    return true;
}
bool exactKeys(const QJsonObject& o, std::initializer_list<const char*> keys) {
    if (o.size() != static_cast<qsizetype>(keys.size())) return false;
    for (const char* k : keys)
        if (!o.contains(QLatin1String(k))) return false;
    return true;
}
std::optional<QByteArray> b64u(const QJsonValue& v, int len) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]+$"));
    const QString s = v.toString();
    if (!v.isString() || !re.match(s).hasMatch()) return std::nullopt;
    auto d = QByteArray::fromBase64Encoding(s.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals |
                                                             QByteArray::AbortOnBase64DecodingErrors);
    if (!d || d.decoded.size() != len) return std::nullopt;
    if (QString::fromLatin1(d.decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)) != s) return std::nullopt;
    return d.decoded;
}
bool isHex64(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[0-9a-f]{64}$"));
    return re.match(s).hasMatch();
}
bool isIdent(const QString& s, int lo, int hi) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_.:-]+$"));
    return s.size() >= lo && s.size() <= hi && re.match(s).hasMatch();
}
bool parseSeed(const QJsonValue& v, quint64* out) {
    static const QRegularExpression re(QStringLiteral("^(0|[1-9][0-9]{0,19})$"));
    const QString s = v.toString();
    if (!v.isString() || !re.match(s).hasMatch()) return false;
    bool ok = false;
    *out = s.toULongLong(&ok);
    return ok;
}
QString sha256Hex(const QByteArray& b) { return QString::fromLatin1(QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex()); }

P2pDecision reject(const QString& matchId, const char* reason, const QString& detail) {
    P2pDecision d; d.kind = P2pDecision::Rejected; d.matchId = matchId; d.reason = QLatin1String(reason); d.detail = detail; return d;
}
P2pDecision unverifiable(const QString& matchId, const char* reason, const QString& detail = {}) {
    P2pDecision d; d.kind = P2pDecision::Unverifiable; d.matchId = matchId; d.reason = QLatin1String(reason); d.detail = detail; return d;
}

struct Ticket { QString ticketId, playerId; std::vector<std::tuple<int, QString, int>> items; };  // slot, sku, uses

}  // namespace

bool ed25519Verify(const QByteArray& pk, const QByteArray& msg, const QByteArray& sig) {
    static const bool init = sodium_init() >= 0;
    if (!init || pk.size() != crypto_sign_PUBLICKEYBYTES || sig.size() != crypto_sign_BYTES) return false;
    return crypto_sign_verify_detached(reinterpret_cast<const unsigned char*>(sig.constData()),
                                       reinterpret_cast<const unsigned char*>(msg.constData()),
                                       static_cast<unsigned long long>(msg.size()),
                                       reinterpret_cast<const unsigned char*>(pk.constData())) == 0;
}

QByteArray canonicalInputLog(const QJsonValue& logValue, int finalFrame, QString* err) {
    if (finalFrame < 1 || finalFrame > kMaxFinalFrame) { *err = QStringLiteral("final_frame_range"); return {}; }
    const QJsonArray log = logValue.toArray();
    if (!logValue.isArray() || log.size() != finalFrame) { *err = QStringLiteral("frames_not_complete"); return {}; }
    QByteArray out("[");
    for (int f = 0; f < finalFrame; ++f) {
        const QJsonValue rv = log.at(f);
        const QJsonArray row = rv.toArray();
        qint64 frame = -1, h = 0, g = 0;
        if (!rv.isArray() || (row.size() != 3 && row.size() != 4) || !intIn(row.at(0), 0, kMaxFinalFrame, &frame) || frame != f ||
            !intIn(row.at(1), 0, 255, &h) || !intIn(row.at(2), 0, 255, &g)) {
            *err = QStringLiteral("bad_row_%1").arg(f);
            return {};
        }
        if (f) out += ',';
        out += '[' + QByteArray::number(frame) + ',' + QByteArray::number(h) + ',' + QByteArray::number(g);
        if (row.size() == 4) {
            const QJsonArray uses = row.at(3).toArray();
            if (!row.at(3).isArray() || uses.size() > 16) { *err = QStringLiteral("bad_item_uses_%1").arg(f); return {}; }
            out += ",[";
            for (qsizetype k = 0; k < uses.size(); ++k) {
                const QJsonObject u = uses.at(k).toObject();
                qint64 p = 0, s = 0, t = 0;
                if (!uses.at(k).isObject() || !exactKeys(u, {"player", "slot", "target"}) ||
                    !intIn(u.value(QStringLiteral("player")), 0, 1, &p) || !intIn(u.value(QStringLiteral("slot")), 0, 7, &s) ||
                    !intIn(u.value(QStringLiteral("target")), 0, 1, &t)) {
                    *err = QStringLiteral("bad_item_use_%1").arg(f);
                    return {};
                }
                if (k) out += ',';
                out += "{\"player\":" + QByteArray::number(p) + ",\"slot\":" + QByteArray::number(s) +
                       ",\"target\":" + QByteArray::number(t) + '}';
            }
            out += ']';
        }
        out += ']';
        if (out.size() + 1 > kMaxLogBytes) { *err = QStringLiteral("log_too_large"); return {}; }
    }
    out += ']';
    return out;
}

QString p2pFinalStateHash(const std::vector<uint8_t>& host, const std::vector<uint8_t>& guest) {
    blockclash::Sha256 h;
    static const char domain[] = "Tetris/P2P/state/v1";
    h.update(reinterpret_cast<const uint8_t*>(domain), sizeof(domain));   // includes the 0x00 terminator
    for (const auto* part : {&host, &guest}) {
        const uint32_t n = static_cast<uint32_t>(part->size());
        const uint8_t len[4] = {static_cast<uint8_t>(n), static_cast<uint8_t>(n >> 8), static_cast<uint8_t>(n >> 16),
                                static_cast<uint8_t>(n >> 24)};
        h.update(len, 4);
        h.update(*part);
    }
    return QString::fromStdString(blockclash::Sha256::toHex(h.finish()));
}

P2pDecision verifyP2pMatch(const QJsonObject& e, const std::map<QString, QByteArray>& keys) {
    // ---- registration (trusted backend state) ----
    const QJsonObject reg = e.value(QStringLiteral("registration")).toObject();
    const QString matchId = reg.value(QStringLiteral("matchId")).toString();
    if (!isIdent(matchId, 8, 128)) return unverifiable(matchId, "bad_registration");
    quint64 seed = 0;
    const QJsonArray regPlayers = reg.value(QStringLiteral("players")).toArray();
    if (!parseSeed(reg.value(QStringLiteral("seed")), &seed) || regPlayers.size() != 2)
        return unverifiable(matchId, "bad_registration");
    QString pid[2];
    QByteArray sessionKey[2];
    for (int i = 0; i < 2; ++i) {
        const QJsonObject p = regPlayers.at(i).toObject();
        pid[i] = p.value(QStringLiteral("playerId")).toString().toLower();
        auto k = b64u(p.value(QStringLiteral("sessionPubKey")), 32);
        if (!isValidUuid(pid[i]) || !k) return unverifiable(matchId, "bad_registration");
        sessionKey[i] = *k;
    }
    if (pid[0] == pid[1]) return unverifiable(matchId, "bad_registration");
    // ---- rules ----
    QString rerr;
    const auto rules = parseItemRules(e.value(QStringLiteral("rules")).toObject(), &rerr);
    if (!rules) return unverifiable(matchId, "unsupported_rules", rerr);
    if (reg.value(QStringLiteral("rulesVersion")).toString() != rules->rulesVersion) return unverifiable(matchId, "unsupported_rules");
    // ---- summary ----
    const QJsonObject sum = e.value(QStringLiteral("summary")).toObject();
    if (!exactKeys(sum, {"v", "matchId", "ticketIds", "finalFrame", "inputLogHash", "finalStateHash", "winnerId", "rulesVersion"}))
        return unverifiable(matchId, "bad_summary");
    qint64 v = 0, finalFrame = 0;
    const QJsonArray ticketIds = sum.value(QStringLiteral("ticketIds")).toArray();
    const QString inputLogHash = sum.value(QStringLiteral("inputLogHash")).toString();
    const QString finalStateHash = sum.value(QStringLiteral("finalStateHash")).toString();
    const QJsonValue winnerV = sum.value(QStringLiteral("winnerId"));
    if (!intIn(sum.value(QStringLiteral("v")), 1, 1, &v) || sum.value(QStringLiteral("matchId")).toString() != matchId ||
        ticketIds.size() != 2 || !intIn(sum.value(QStringLiteral("finalFrame")), 1, kMaxFinalFrame, &finalFrame) ||
        !isHex64(inputLogHash) || !isHex64(finalStateHash) ||
        sum.value(QStringLiteral("rulesVersion")).toString() != rules->rulesVersion ||
        !(winnerV.isNull() || (winnerV.isString() && (winnerV.toString() == pid[0] || winnerV.toString() == pid[1]))))
        return unverifiable(matchId, "bad_summary");
    const auto sumBytes = canonicalJson(sum);
    if (!sumBytes) return unverifiable(matchId, "bad_summary");
    const QString summaryHash = sha256Hex(*sumBytes);
    if (e.value(QStringLiteral("summaryHash")).toString() != summaryHash) return reject(matchId, "summary_hash_mismatch", {});
    if (e.value(QStringLiteral("inputLogHash")).toString() != inputLogHash) return reject(matchId, "input_hash_mismatch", {});
    // ---- both participant signatures over the summary ----
    const QByteArray resultMsg = QByteArray("Tetris/P2P/result/v1", 20) + '\0' + *sumBytes;
    const QJsonArray sigs = e.value(QStringLiteral("signatures")).toArray();
    if (sigs.size() != 2) return unverifiable(matchId, "bad_signatures");
    bool signedBy[2] = {false, false};
    for (const auto& sv : sigs) {
        const QJsonObject so = sv.toObject();
        const QString who = so.value(QStringLiteral("player_id")).toString().toLower();
        const auto sig = b64u(so.value(QStringLiteral("session_sig")), 64);
        const int idx = who == pid[0] ? 0 : who == pid[1] ? 1 : -1;
        if (idx < 0 || !sig || signedBy[idx]) return unverifiable(matchId, "bad_signatures");
        if (!ed25519Verify(sessionKey[idx], resultMsg, *sig)) return reject(matchId, "invalid_result_signature", who);
        signedBy[idx] = true;
    }
    // ---- issuer tickets ----
    const QJsonArray tickets = e.value(QStringLiteral("tickets")).toArray();
    if (tickets.size() != 2) return unverifiable(matchId, "bad_tickets");
    Ticket tk[2];
    bool haveTicket[2] = {false, false};
    for (const auto& tv : tickets) {
        QJsonObject t = tv.toObject();
        if (!exactKeys(t, {"v", "kid", "ticketId", "matchId", "seed", "playerId", "peerPlayerId", "items", "rulesVersion",
                           "sessionPubKey", "issuedAt", "expiresAt", "sig"}))
            return unverifiable(matchId, "bad_tickets");
        const QString kid = t.value(QStringLiteral("kid")).toString();
        auto key = keys.find(kid);
        if (key == keys.end()) return unverifiable(matchId, "issuer_key_unknown", kid);
        const auto sig = b64u(t.value(QStringLiteral("sig")), 64);
        t.remove(QStringLiteral("sig"));
        const auto tb = canonicalJson(t);
        if (!sig || !tb) return unverifiable(matchId, "bad_tickets");
        if (!ed25519Verify(key->second, QByteArray("Tetris/P2P/ticket/v1", 20) + '\0' + *tb, *sig))
            return reject(matchId, "invalid_ticket_signature", kid);
        const QString who = t.value(QStringLiteral("playerId")).toString().toLower();
        const int idx = who == pid[0] ? 0 : who == pid[1] ? 1 : -1;
        quint64 tseed = 0;
        const auto tkey = b64u(t.value(QStringLiteral("sessionPubKey")), 32);
        if (idx < 0 || haveTicket[idx] || t.value(QStringLiteral("matchId")).toString() != matchId ||
            !parseSeed(t.value(QStringLiteral("seed")), &tseed) || tseed != seed ||
            t.value(QStringLiteral("peerPlayerId")).toString().toLower() != pid[1 - idx] ||
            t.value(QStringLiteral("rulesVersion")).toString() != rules->rulesVersion || !tkey || *tkey != sessionKey[idx] ||
            t.value(QStringLiteral("ticketId")).toString() != ticketIds.at(idx).toString())
            return reject(matchId, "ticket_context_mismatch", who);
        haveTicket[idx] = true;
        tk[idx].playerId = who;
        std::set<qint64> usedSlots;
        for (const auto& iv : t.value(QStringLiteral("items")).toArray()) {
            const QJsonObject it = iv.toObject();
            qint64 slot = 0, uses = 0;
            const QString sku = it.value(QStringLiteral("sku")).toString();
            if (!exactKeys(it, {"slot", "sku", "uses"}) || !intIn(it.value(QStringLiteral("slot")), 0, 7, &slot) ||
                !intIn(it.value(QStringLiteral("uses")), 1, 99, &uses) || !usedSlots.insert(slot).second || !rules->bySku(sku))
                return unverifiable(matchId, "bad_ticket_items");
            tk[idx].items.emplace_back(static_cast<int>(slot), sku, static_cast<int>(uses));
        }
    }
    // ---- canonical input log ----
    QString lerr;
    const QJsonValue logValue = e.value(QStringLiteral("inputLog"));
    const QByteArray logBytes = canonicalInputLog(logValue, static_cast<int>(finalFrame), &lerr);
    if (logBytes.isEmpty()) return reject(matchId, "invalid_log", lerr);
    if (sha256Hex(logBytes) != inputLogHash) return reject(matchId, "input_hash_mismatch", {});
    // ---- deterministic replay ----
    std::vector<Loadout> lo(2);
    std::map<int, QString> slotSku[2];
    for (int i = 0; i < 2; ++i)
        for (const auto& [slot, sku, uses] : tk[i].items) {
            lo[static_cast<size_t>(i)].push_back({slot, rules->bySku(sku)->itemId, uses});
            slotSku[i][slot] = sku;
        }
    MatchSim sim(seed, {0, 1}, GarbageStrategy::Rotate, lo, rules->coreRulesVersion);
    if (!sim.valid()) return reject(matchId, "invalid_loadout", sim.error());
    std::map<QString, int> consumed[2];
    const QJsonArray log = logValue.toArray();
    for (int f = 0; f < finalFrame; ++f) {
        if (sim.finished()) return reject(matchId, "frames_after_game_end", QString::number(f));
        const QJsonArray row = log.at(f).toArray();
        if (row.size() == 4) {
            for (const auto& uv : row.at(3).toArray()) {
                const QJsonObject u = uv.toObject();
                const int p = u.value(QStringLiteral("player")).toInt(), slot = u.value(QStringLiteral("slot")).toInt(),
                          target = u.value(QStringLiteral("target")).toInt();
                auto sk = slotSku[p].find(slot);
                if (sk == slotSku[p].end()) return reject(matchId, "invalid_item_use", QStringLiteral("unreserved slot f=%1").arg(f));
                const RulesSku* rs = rules->bySku(sk->second);
                const int expectTarget = rs->target == blockclash::TargetRule::Self ? p : 1 - p;
                if (target != expectTarget) return reject(matchId, "invalid_item_use", QStringLiteral("target f=%1").arg(f));
                const auto err = sim.useItem(p, slot, target, nullptr);
                if (err != blockclash::ItemUseError::Ok)
                    return reject(matchId, "invalid_item_use", QStringLiteral("%1 f=%2").arg(itemUseErrorName(err)).arg(f));
                ++consumed[p][sk->second];
            }
        }
        sim.step({static_cast<uint16_t>(row.at(1).toInt()), static_cast<uint16_t>(row.at(2).toInt())}, nullptr);
    }
    // ---- outcome ----
    QJsonValue winner = QJsonValue(QJsonValue::Null);
    if (sim.finished()) {
        if (sim.winnerTeam() == 0 || sim.winnerTeam() == 1) winner = pid[sim.winnerTeam()];
    } else if (finalFrame != kMaxFinalFrame) {
        return reject(matchId, "game_not_finished", QString::number(finalFrame));   // only the frame cap ends a live game
    }
    if (winner != winnerV) return reject(matchId, "winner_mismatch", {});
    const QString stateHash = p2pFinalStateHash(sim.game(0).stateBytes(), sim.game(1).stateBytes());
    if (stateHash != finalStateHash) return reject(matchId, "state_hash_mismatch", {});
    QJsonArray cons;
    for (int i = 0; i < 2; ++i)
        for (const auto& kv : consumed[i])
            cons.append(QJsonObject{{QStringLiteral("playerId"), pid[i]}, {QStringLiteral("sku"), kv.first},
                                    {QStringLiteral("uses"), kv.second}});
    P2pDecision d;
    d.kind = P2pDecision::Verified;
    d.matchId = matchId;
    d.verdict = QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("summaryHash"), summaryHash},
                            {QStringLiteral("inputLogHash"), inputLogHash}, {QStringLiteral("winnerId"), winner},
                            {QStringLiteral("consumed"), cons}};
    return d;
}

// ---------------- poller ----------------

P2pVerifier::P2pVerifier(INestClient* nest, std::map<QString, QByteArray> keys, int pollMs, Metrics* metrics, QObject* parent)
    : QObject(parent), nest_(nest), keys_(std::move(keys)), pollMs_(pollMs), metrics_(metrics), timer_(new QTimer(this)) {
    timer_->setInterval(pollMs_);
    connect(timer_, &QTimer::timeout, this, &P2pVerifier::pollNow);
}

void P2pVerifier::start() {
    if (keys_.empty()) logWarn("p2p_verifier_no_issuer_keys", {{QStringLiteral("msg"), QStringLiteral("tickets cannot be verified; P2P matches stay pending")}});
    timer_->start();
}

void P2pVerifier::pollNow() {
    if (inFlight_) return;
    inFlight_ = true;
    QPointer<P2pVerifier> self(this);
    nest_->p2pVerifications([self](const NestResult& r) {
        if (self) self->onBatch(r);
    });
}

void P2pVerifier::onBatch(const NestResult& r) {
    if (!r.ok) { inFlight_ = false; return; }
    const QJsonArray matches = r.body.value(QStringLiteral("matches")).toArray();
    if (matches.isEmpty()) { inFlight_ = false; return; }
    const QJsonObject entry = matches.at(0).toObject();
    const QString stuckKey = entry.value(QStringLiteral("registration")).toObject().value(QStringLiteral("matchId")).toString() +
                             QLatin1Char('\n') + entry.value(QStringLiteral("summaryHash")).toString();
    auto st = stuckUntilMs_.find(stuckKey);
    if (st != stuckUntilMs_.end() && st->second > nowMs()) { inFlight_ = false; return; }
    QPointer<P2pVerifier> self(this);
    const auto keys = keys_;
    QThreadPool::globalInstance()->start([self, entry, keys, stuckKey]() {
        const P2pDecision d = verifyP2pMatch(entry, keys);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, d, stuckKey]() {
            if (!self) return;
            if (d.kind == P2pDecision::Unverifiable) {
                if (self->metrics_) ++self->metrics_->p2pUnverifiable;
                self->stuckUntilMs_[stuckKey] = nowMs() + 60000;   // the queue head stays; do not spin on it
                logWarn("p2p_unverifiable", {{QStringLiteral("matchId"), d.matchId}, {QStringLiteral("reason"), d.reason},
                                             {QStringLiteral("detail"), d.detail}});
                self->inFlight_ = false;
                return;
            }
            self->post(d);
        }, Qt::QueuedConnection);
    });
}

void P2pVerifier::post(const P2pDecision& d) {
    QPointer<P2pVerifier> self(this);
    auto done = [self, d](const NestResult& r) {
        if (!self) return;
        self->inFlight_ = false;
        if (r.ok) {
            ++self->posted_;
            if (self->metrics_) ++(d.kind == P2pDecision::Verified ? self->metrics_->p2pVerified : self->metrics_->p2pRejected);
        }
        logInfo("p2p_verdict", {{QStringLiteral("matchId"), d.matchId},
                                {QStringLiteral("verdict"), d.kind == P2pDecision::Verified ? QStringLiteral("verified") : QStringLiteral("reject")},
                                {QStringLiteral("reason"), d.reason}, {QStringLiteral("detail"), d.detail},
                                {QStringLiteral("accepted"), r.ok}, {QStringLiteral("code"), r.upstreamCode}});
    };
    if (d.kind == P2pDecision::Verified) nest_->p2pVerified(d.verdict, done);
    else nest_->p2pReject(d.matchId, d.reason, done);
}

}  // namespace bcs
