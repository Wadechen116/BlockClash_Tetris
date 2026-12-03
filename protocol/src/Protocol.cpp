#include "blockclash/Protocol.h"
#include <QJsonDocument>
#include <QJsonValue>
#include <QtEndian>
#include <cmath>

namespace blockclash::proto {
namespace {
QJsonObject msg(const char* t) { QJsonObject o; o.insert(QStringLiteral("t"), QString::fromLatin1(t)); return o; }
bool isType(const QJsonObject& m, const char* t) { return m.value(QStringLiteral("t")).toString() == QLatin1String(t); }
bool getStr(const QJsonObject& o, const char* k, QString& out) {
    const QJsonValue v = o.value(QLatin1String(k));
    if (!v.isString()) return false; out = v.toString(); return true;
}
bool getInt(const QJsonObject& o, const char* k, qint64& out) {
    const QJsonValue v = o.value(QLatin1String(k));
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    if (!std::isfinite(d) || d != std::floor(d) || std::fabs(d) > 9007199254740992.0) return false;
    out = static_cast<qint64>(d); return true;
}
bool getInt(const QJsonObject& o, const char* k, int& out) {
    qint64 v; if (!getInt(o, k, v) || v < INT_MIN || v > INT_MAX) return false; out = int(v); return true;
}
// 64-bit values (seeds) are always sent as decimal strings (PROTOCOL.md); parsers also accept safe numbers.
QJsonValue u64ToJson(quint64 v) {
    return QJsonValue(QString::number(v));
}
bool getU64(const QJsonObject& o, const char* k, quint64& out) {
    const QJsonValue v = o.value(QLatin1String(k));
    if (v.isString()) { bool ok = false; out = v.toString().toULongLong(&ok); return ok; }
    qint64 i; if (!getInt(o, k, i) || i < 0) return false; out = quint64(i); return true;
}
}  // namespace

QString typeOf(const QJsonObject& m) { return m.value(QStringLiteral("t")).toString(); }
QByteArray toBytes(const QJsonObject& m) { return QJsonDocument(m).toJson(QJsonDocument::Compact); }
int codePointLength(const QString& s) {
    int n = 0;
    for (int i = 0; i < s.size(); ++i, ++n) {
        if (s.at(i).isHighSurrogate()) { if (i + 1 >= s.size() || !s.at(i + 1).isLowSurrogate()) return -1; ++i; }
        else if (s.at(i).isLowSurrogate()) return -1;
    }
    return n;
}
std::optional<QJsonObject> parse(const QByteArray& json) {
    // shop_catalog alone may use up to kMaxShopCatalogBytes; every other type keeps kMaxMessageBytes
    if (json.size() > kMaxShopCatalogBytes) return std::nullopt;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return std::nullopt;
    QJsonObject o = doc.object();
    if (!o.value(QStringLiteral("t")).isString() || o.value(QStringLiteral("t")).toString().isEmpty()) return std::nullopt;
    if (json.size() > kMaxMessageBytes && o.value(QStringLiteral("t")).toString() != QLatin1String(T::ShopCatalog)) return std::nullopt;
    return o;
}
QJsonObject withRid(QJsonObject m, const QString& rid) { if (!rid.isEmpty()) m.insert(QStringLiteral("rid"), rid); return m; }

QString encodeBoard(const QByteArray& cells) { return QString::fromLatin1(cells.toBase64()); }
std::optional<QByteArray> decodeBoard(const QString& b64) {
    auto r = QByteArray::fromBase64Encoding(b64.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!r || r.decoded.size() != kBoardBytes) return std::nullopt;
    for (char c : r.decoded) if (quint8(c) > 8) return std::nullopt;
    return r.decoded;
}

// ---- builders ----
QJsonObject hello(const QString& name, const QString& token) {
    auto o = msg(T::Hello); o.insert("name", name); if (!token.isEmpty()) o.insert("token", token); return o;
}
QJsonObject shopList() { return msg(T::ShopList); }
QJsonObject buy(const QString& sku, int qty, const QString& purchaseId) {
    auto o = msg(T::Buy); o.insert("sku", sku); o.insert("qty", qty); o.insert("purchaseId", purchaseId); return o;
}
QJsonObject equip(const QString& slot, const QString& sku) { auto o = msg(T::Equip); o.insert("slot", slot); o.insert("sku", sku); return o; }
QJsonObject queue(const QString& mode, int teamSize) {
    auto o = msg(T::Queue); o.insert("mode", mode); o.insert("teamSize", qBound(1, teamSize, 5)); return o;
}
QJsonObject queueCancel() { return msg(T::QueueCancel); }
QJsonObject partyCreate() { return msg(T::PartyCreate); }
QJsonObject partyJoin(const QString& code) { auto o = msg(T::PartyJoin); o.insert("code", code); return o; }
QJsonObject partyLeave() { return msg(T::PartyLeave); }
QJsonObject input(const QString& matchId, qint64 frame, quint16 keys) {
    auto o = msg(T::Input); o.insert("matchId", matchId); o.insert("frame", double(frame)); o.insert("keys", int(keys)); return o;
}
QJsonObject forfeit(const QString& matchId) { auto o = msg(T::Forfeit); o.insert("matchId", matchId); return o; }
QJsonObject p2pOffer(const QString& code, const QString& spk) {
    auto o = msg(T::P2pOffer); if (!code.isEmpty()) o.insert("code", code); if (!spk.isEmpty()) o.insert("sessionPubKey", spk); return o;
}
QJsonObject p2pJoin(const QString& code, const QString& spk) {
    auto o = msg(T::P2pJoin); o.insert("code", code); if (!spk.isEmpty()) o.insert("sessionPubKey", spk); return o;
}
bool isSessionPubKey(const QString& s) {
    if (s.size() != 43) return false;
    for (QChar c : s)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    const auto r = QByteArray::fromBase64Encoding(s.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals |
                                                                 QByteArray::AbortOnBase64DecodingErrors);
    return r && r.decoded.size() == 32 &&
           r.decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) == s.toLatin1();
}

QJsonObject error(const QString& code, const QString& m, const QString& rid) {
    auto o = msg(T::Error); o.insert("code", code); o.insert("msg", m); return withRid(o, rid);
}
QJsonObject profileToJson(const Profile& p) {
    QJsonObject o{{"id", p.id}, {"name", p.name}, {"coins", double(p.coins)}, {"gems", double(p.gems)}, {"mmr", p.mmr}};
    QJsonArray inv; for (const auto& i : p.inventory) inv.append(QJsonObject{{"sku", i.sku}, {"qty", i.qty}});
    o.insert("inventory", inv);
    o.insert("equipped", QJsonObject{{"theme", p.theme}, {"skin", p.skin}});
    return o;
}
QJsonObject welcome(const QString& playerId, const QString& token, const Profile& p) {
    auto o = msg(T::Welcome); o.insert("playerId", playerId); o.insert("token", token); o.insert("profile", profileToJson(p)); return o;
}
QJsonObject profileMsg(const Profile& p) { auto o = msg(T::Profile); o.insert("profile", profileToJson(p)); return o; }
QJsonObject shopCatalog(const QList<CatalogItem>& items) {
    QJsonArray a;
    for (const auto& i : items) {
        QJsonObject o{{"sku", i.sku}, {"name", i.name}, {"kind", i.kind}, {"price", double(i.price)}, {"currency", i.currency}, {"stackable", i.stackable}};
        if (i.localized.isObject()) o.insert("localized", i.localized);
        a.append(o);
    }
    auto o = msg(T::ShopCatalog); o.insert("items", a); return o;
}
QJsonObject purchaseOk(const QString& purchaseId, const Profile& p) {
    auto o = msg(T::PurchaseOk); o.insert("purchaseId", purchaseId); o.insert("profile", profileToJson(p)); return o;
}
QJsonObject queued(int teamSize, int waiting) { auto o = msg(T::Queued); o.insert("teamSize", teamSize); o.insert("waiting", waiting); return o; }
QJsonObject queueCancelled() { return msg(T::QueueCancelled); }
QJsonObject party(const Party& p) {
    auto o = msg(T::Party); o.insert("code", p.code);
    QJsonArray a; for (const auto& m : p.members) a.append(QJsonObject{{"playerId", m.playerId}, {"name", m.name}, {"leader", m.leader}});
    o.insert("members", a); return o;
}
QJsonObject matchFound(const MatchFound& m) {
    auto o = msg(T::MatchFound);
    o.insert("matchId", m.matchId); o.insert("seed", u64ToJson(m.seed)); o.insert("teamSize", m.teamSize);
    o.insert("you", QJsonObject{{"playerId", m.youId}, {"team", m.youTeam}, {"slot", m.youSlot}});
    QJsonArray a;
    for (const auto& p : m.players) a.append(QJsonObject{{"playerId", p.playerId}, {"name", p.name}, {"team", p.team}, {"slot", p.slot}});
    o.insert("players", a); return o;
}
QJsonObject snap(const Snap& s) {
    auto o = msg(T::Snap); o.insert("matchId", s.matchId); o.insert("frame", double(s.frame));
    QJsonArray a;
    for (const auto& p : s.players) {
        QJsonArray nx; for (int n : p.next) nx.append(n);
        a.append(QJsonObject{{"playerId", p.playerId}, {"board", encodeBoard(p.board)}, {"piece", p.piece}, {"hold", p.hold},
                             {"next", nx}, {"score", double(p.score)}, {"lines", p.lines}, {"pendingGarbage", p.pendingGarbage}, {"alive", p.alive}});
    }
    o.insert("players", a); return o;
}
QJsonObject garbage(const QString& matchId, const QString& from, const QString& to, int lines, qint64 frame, quint32 holeSeed,
                    qint64 readyFrame) {
    auto o = msg(T::Garbage); o.insert("matchId", matchId); o.insert("from", from); o.insert("to", to); o.insert("lines", lines);
    o.insert("frame", double(frame)); o.insert("holeSeed", double(holeSeed));
    if (readyFrame >= 0) o.insert("readyFrame", double(readyFrame));
    return o;
}
QJsonObject itemUse(const QString& matchId, qint64 frame, int slot, const QString& target) {
    auto o = msg(T::ItemUse); o.insert("matchId", matchId); o.insert("frame", double(frame)); o.insert("slot", slot);
    if (!target.isEmpty()) o.insert("target", target);
    return o;
}
QJsonObject effect(const EffectMsg& e) {
    auto o = msg(T::Effect); o.insert("matchId", e.matchId); o.insert("frame", double(e.frame)); o.insert("kind", e.kind);
    o.insert("from", e.from); o.insert("to", e.to); o.insert("durationFrames", e.durationFrames);
    o.insert("lines", e.lines); o.insert("rejected", e.rejected); return o;
}
QJsonObject matchEnd(const MatchEnd& e) {
    auto o = msg(T::MatchEnd); o.insert("matchId", e.matchId); o.insert("winnerTeam", e.winnerTeam);
    o.insert("aborted", e.aborted); o.insert("frames", double(e.frames)); o.insert("settlement", e.settlement.isEmpty() ? QStringLiteral("none") : e.settlement);
    QJsonArray a; for (const auto& r : e.results) a.append(QJsonObject{{"playerId", r.playerId}, {"team", r.team}, {"forfeited", r.forfeited}});
    o.insert("results", a); return o;
}
QJsonObject matchSettled(const MatchSettled& st) {
    auto o = msg(T::MatchSettled); o.insert("matchId", st.matchId);
    QJsonArray a; for (const auto& r : st.results) a.append(QJsonObject{{"playerId", r.playerId}, {"coins", double(r.coins)}, {"mmrDelta", r.mmrDelta}});
    o.insert("results", a); if (st.rejected) o.insert("rejected", true); return o;
}
QJsonObject p2pRoom(const QString& code) { auto o = msg(T::P2pRoom); o.insert("code", code); return o; }
QJsonObject p2pPeer(const P2pPeer& p) {
    auto o = msg(T::P2pPeer); o.insert("addr", p.addr); o.insert("port", int(p.port)); o.insert("seed", u64ToJson(p.seed)); o.insert("host", p.host);
    if (!p.peerId.isEmpty()) o.insert("peerId", p.peerId);
    if (!p.peerName.isEmpty()) o.insert("peerName", p.peerName);
    if (!p.matchId.isEmpty()) { o.insert("matchId", p.matchId); o.insert("p2pCode", p.p2pCode); o.insert("expiresAt", double(p.expiresAt)); }
    return o;
}
QJsonObject p2pHello(const QString& name, int version) { auto o = msg(T::P2pHello); o.insert("version", version); o.insert("name", name.left(kMaxName)); return o; }
QJsonObject p2pHelloHost(const QString& name, quint64 seed, int das, int arr) {
    auto o = p2pHello(name); o.insert("seed", u64ToJson(seed)); o.insert("das", das); o.insert("arr", arr); return o;
}
QJsonObject p2pHelloJoin(const QString& name, int das, int arr) { auto o = p2pHello(name); o.insert("das", das); o.insert("arr", arr); return o; }
QJsonObject resume(const QString& matchId, qint64 lastFrame) { auto o = msg(T::Resume); o.insert("matchId", matchId); o.insert("frame", double(lastFrame)); return o; }
QJsonObject resumed(const QString& matchId, qint64 frame) { auto o = msg(T::Resumed); o.insert("matchId", matchId); o.insert("frame", double(frame)); return o; }
QJsonObject p2pInput(qint64 frame, quint16 keys) { auto o = msg(T::P2pInput); o.insert("frame", double(frame)); o.insert("keys", int(keys)); return o; }
QJsonObject p2pHash(qint64 frame, quint32 crc) { auto o = msg(T::P2pHash); o.insert("frame", double(frame)); o.insert("crc", double(crc)); return o; }
QJsonObject p2pEnd() { return msg(T::P2pEnd); }

// ---- parsers (strict: every field documented in PROTOCOL.md is required and range-checked;
//      one bad element rejects the whole message) ----
namespace {
bool str(const QJsonObject& o, const char* k, QString& out, int maxLen, bool allowEmpty = true) {
    if (!getStr(o, k, out)) return false;
    return out.size() <= maxLen && (allowEmpty || !out.isEmpty());
}
bool optStr(const QJsonObject& o, const char* k, QString& out, int maxLen) {
    const QJsonValue v = o.value(QLatin1String(k));
    if (v.isUndefined() || v.isNull()) { out.clear(); return true; }
    return str(o, k, out, maxLen);
}
template <typename I> bool num(const QJsonObject& o, const char* k, I& out, qint64 lo, qint64 hi) {
    qint64 v; if (!getInt(o, k, v) || v < lo || v > hi) return false; out = I(v); return true;
}
bool boolean(const QJsonObject& o, const char* k, bool& out) {
    const QJsonValue v = o.value(QLatin1String(k)); if (!v.isBool()) return false; out = v.toBool(); return true;
}
bool arr(const QJsonObject& o, const char* k, QJsonArray& out, int maxLen) {
    const QJsonValue v = o.value(QLatin1String(k)); if (!v.isArray()) return false;
    out = v.toArray(); return out.size() <= maxLen;
}
bool obj(const QJsonObject& o, const char* k, QJsonObject& out) {
    const QJsonValue v = o.value(QLatin1String(k)); if (!v.isObject()) return false; out = v.toObject(); return true;
}
constexpr qint64 kMoneyMax = 9007199254740991LL;
}  // namespace

std::optional<Profile> parseProfile(const QJsonObject& o) {
    Profile p; QJsonArray inv; QJsonObject eq;
    if (!str(o, "id", p.id, kMaxId, false) || !str(o, "name", p.name, kMaxName) ||
        !num(o, "coins", p.coins, 0, kMoneyMax) || !num(o, "gems", p.gems, 0, kMoneyMax) ||
        !num(o, "mmr", p.mmr, -1000000, 1000000) || !arr(o, "inventory", inv, 10000) || !obj(o, "equipped", eq))
        return std::nullopt;
    for (const auto& v : inv) {
        if (!v.isObject()) return std::nullopt;
        InventoryItem it; const auto io = v.toObject();
        if (!str(io, "sku", it.sku, kMaxId, false) || !num(io, "qty", it.qty, 0, 1000000)) return std::nullopt;
        p.inventory.append(it);
    }
    if (!optStr(eq, "theme", p.theme, kMaxId) || !optStr(eq, "skin", p.skin, kMaxId)) return std::nullopt;
    return p;
}
std::optional<Error> parseError(const QJsonObject& m) {
    if (!isType(m, T::Error)) return std::nullopt;
    Error e;
    if (!str(m, "code", e.code, kMaxId, false) || !optStr(m, "msg", e.msg, kMaxText) || !optStr(m, "rid", e.rid, kMaxId)) return std::nullopt;
    return e;
}
std::optional<std::pair<QString, Profile>> parseWelcome(const QJsonObject& m, QString* token) {
    if (!isType(m, T::Welcome)) return std::nullopt;
    QString pid, tok; QJsonObject po;
    if (!str(m, "playerId", pid, kMaxId, false) || !str(m, "token", tok, kMaxText, false) || !obj(m, "profile", po)) return std::nullopt;
    auto p = parseProfile(po);
    if (!p) return std::nullopt;
    if (token) *token = tok;
    return std::make_pair(pid, *p);
}
std::optional<QList<CatalogItem>> parseShopCatalog(const QJsonObject& m) {
    QJsonArray items;
    if (!isType(m, T::ShopCatalog) || !arr(m, "items", items, 1000)) return std::nullopt;
    QList<CatalogItem> out;
    for (const auto& v : items) {
        if (!v.isObject()) return std::nullopt;
        const auto o = v.toObject(); CatalogItem c;
        if (!str(o, "sku", c.sku, kMaxId, false) || !getStr(o, "name", c.name) || !str(o, "kind", c.kind, kMaxId) ||
            !num(o, "price", c.price, 0, kMoneyMax) || !str(o, "currency", c.currency, kMaxId) || !boolean(o, "stackable", c.stackable))
            return std::nullopt;
        if (c.kind != "theme" && c.kind != "skin" && c.kind != "effect" && c.kind != "item") return std::nullopt;
        if (!o.value(QLatin1String("description")).isUndefined() && !getStr(o, "description", c.description)) return std::nullopt;
        // base (legacy) text over the backend bounds or with an unpaired surrogate: drop this item only
        const int nl = codePointLength(c.name), dl = codePointLength(c.description);
        if (nl < 0 || nl > kMaxCatalogName || dl < 0 || dl > kMaxCatalogDescription) {
            qWarning("shop_catalog: item %s dropped (name/description out of bounds)", qPrintable(c.sku));
            continue;
        }
        if (!o.value(QLatin1String("presentation")).isUndefined()) {
            QJsonObject po; Presentation pr;
            if (!obj(o, "presentation", po) || !num(po, "registryVersion", pr.registryVersion, 1, 1000) ||
                !str(po, "iconId", pr.iconId, 64, false) || !str(po, "rarity", pr.rarity, 32, false)) return std::nullopt;
            for (const char* k : {"materialId", "previewId"}) {
                const QJsonValue v = po.value(QLatin1String(k));
                if (v.isNull() || v.isUndefined()) continue;
                QString val; if (!str(po, k, val, 64, false)) return std::nullopt;
                (QByteArray(k) == "materialId" ? pr.materialId : pr.previewId) = val;
            }
            c.presentation = pr;
        }
        // optional per-language text; never fails the catalog (invalid -> legacy name/description)
        c.localized = o.value(QLatin1String("localized"));
        out.append(c);
    }
    return out;
}
std::optional<CatalogRules> parseCatalogRules(const QJsonObject& m) {
    QJsonObject r;
    if (!isType(m, T::ShopCatalog) || !obj(m, "rules", r)) return std::nullopt;
    CatalogRules cr; QJsonArray items;
    if (!str(r, "rulesVersion", cr.rulesVersion, 64, false) || !arr(r, "items", items, 64)) return std::nullopt;
    if (!r.value(QLatin1String("contentHash")).isUndefined() && !str(r, "contentHash", cr.contentHash, 128)) return std::nullopt;
    for (const auto& v : items) {
        if (!v.isObject()) return std::nullopt;
        const auto o = v.toObject(); RuleItem ri;
        if (!str(o, "sku", ri.sku, 64, false) || !num(o, "itemId", ri.itemId, 1, 65535) || !str(o, "kind", ri.kind, 32, false) ||
            !num(o, "cooldownFrames", ri.cooldownFrames, 0, 1000000) || !num(o, "durationFrames", ri.durationFrames, 0, 1000000) ||
            !str(o, "target", ri.target, 32, false))
            return std::nullopt;
        cr.items << ri;
    }
    return cr;
}
std::optional<std::pair<QString, Profile>> parsePurchaseOk(const QJsonObject& m) {
    if (!isType(m, T::PurchaseOk)) return std::nullopt;
    QString id; QJsonObject po;
    if (!str(m, "purchaseId", id, kMaxId, false) || !obj(m, "profile", po)) return std::nullopt;
    auto p = parseProfile(po); if (!p) return std::nullopt;
    return std::make_pair(id, *p);
}
std::optional<std::pair<int, int>> parseQueued(const QJsonObject& m) {
    if (!isType(m, T::Queued)) return std::nullopt;
    int ts, w; if (!num(m, "teamSize", ts, 1, 5) || !num(m, "waiting", w, 0, 1000000)) return std::nullopt;
    return std::make_pair(ts, w);
}
std::optional<Party> parseParty(const QJsonObject& m) {
    if (!isType(m, T::Party)) return std::nullopt;
    Party p; QJsonArray mem;
    if (!str(m, "code", p.code, kMaxId, false) || !arr(m, "members", mem, 5)) return std::nullopt;
    for (const auto& v : mem) {
        if (!v.isObject()) return std::nullopt;
        const auto o = v.toObject(); PartyMember pm;
        if (!str(o, "playerId", pm.playerId, kMaxId, false) || !str(o, "name", pm.name, 24, false) || !boolean(o, "leader", pm.leader))
            return std::nullopt;
        p.members << pm;
    }
    return p;
}
std::optional<MatchFound> parseMatchFound(const QJsonObject& m) {
    if (!isType(m, T::MatchFound)) return std::nullopt;
    MatchFound f; QJsonObject you; QJsonArray pl;
    if (!str(m, "matchId", f.matchId, kMaxId, false) || !getU64(m, "seed", f.seed) || !num(m, "teamSize", f.teamSize, 1, 5) ||
        !obj(m, "you", you) || !arr(m, "players", pl, 10))
        return std::nullopt;
    if (!str(you, "playerId", f.youId, kMaxId, false) || !num(you, "team", f.youTeam, 0, 1) || !num(you, "slot", f.youSlot, 0, 4)) return std::nullopt;
    if (pl.size() != 2 * f.teamSize) return std::nullopt;
    // additive fields (all optional for older servers, but strictly typed when present)
    auto has = [&](const char* k) { return !m.value(QLatin1String(k)).isUndefined(); };
    if (has("mode") && !str(m, "mode", f.mode, 32)) return std::nullopt;
    if (has("tickRate") && !num(m, "tickRate", f.tickRate, 1, 240)) return std::nullopt;
    if (has("frame") && !num(m, "frame", f.frame, 0, kMoneyMax)) return std::nullopt;
    if (has("rulesVersion") && !num(m, "rulesVersion", f.rulesVersion, 0, 1000000)) return std::nullopt;
    if (has("resume") && !boolean(m, "resume", f.resume)) return std::nullopt;
    if (has("rulesDocVersion") && !str(m, "rulesDocVersion", f.rulesDocVersion, 64, false)) return std::nullopt;
    if (has("items")) {
        QJsonArray it; if (!arr(m, "items", it, 16)) return std::nullopt;
        for (const auto& v : it) {
            if (!v.isObject()) return std::nullopt;
            const auto o = v.toObject(); LoadoutItem li;
            if (!num(o, "slot", li.slot, 0, 15) || !num(o, "itemId", li.itemId, 0, 65535) || !num(o, "uses", li.uses, 0, 1000) ||
                !num(o, "cooldown", li.cooldown, 0, 1000000)) return std::nullopt;
            if (!o.value(QLatin1String("sku")).isUndefined() && !str(o, "sku", li.sku, 64, false)) return std::nullopt;
            f.items.append(li);
        }
    }
    bool foundMe = false;
    for (const auto& v : pl) {
        if (!v.isObject()) return std::nullopt;
        const auto o = v.toObject(); MatchPlayer p;
        if (!str(o, "playerId", p.playerId, kMaxId, false) || !str(o, "name", p.name, kMaxName) ||
            !num(o, "team", p.team, 0, 1) || !num(o, "slot", p.slot, 0, f.teamSize - 1))
            return std::nullopt;
        for (const auto& q : f.players) if (q.playerId == p.playerId) return std::nullopt;   // duplicate
        foundMe |= p.playerId == f.youId;
        f.players.append(p);
    }
    if (!foundMe) return std::nullopt;
    return f;
}
std::optional<Snap> parseSnap(const QJsonObject& m) {
    if (!isType(m, T::Snap)) return std::nullopt;
    Snap s; QJsonArray pl;
    if (!str(m, "matchId", s.matchId, kMaxId, false) || !num(m, "frame", s.frame, 0, kMoneyMax) || !arr(m, "players", pl, 10)) return std::nullopt;
    for (const auto& v : pl) {
        if (!v.isObject()) return std::nullopt;
        const auto o = v.toObject(); SnapPlayer p; QString b; QJsonArray nx;
        if (!str(o, "playerId", p.playerId, kMaxId, false) || !str(o, "board", b, 400) || !num(o, "piece", p.piece, 0, 7) ||
            !num(o, "hold", p.hold, 0, 7) || !arr(o, "next", nx, 7) || !num(o, "score", p.score, 0, kMoneyMax) ||
            !num(o, "lines", p.lines, 0, 1000000) || !num(o, "pendingGarbage", p.pendingGarbage, 0, 1000) || !boolean(o, "alive", p.alive))
            return std::nullopt;
        auto bd = decodeBoard(b); if (!bd) return std::nullopt;
        p.board = *bd;
        auto has = [&](const char* k) { return !o.value(QLatin1String(k)).isUndefined(); };
        if (has("px") || has("py") || has("pr")) {
            if (!num(o, "px", p.px, -4, 14) || !num(o, "py", p.py, -4, 44) || !num(o, "pr", p.pr, 0, 3)) return std::nullopt;
            p.hasPiecePos = true;
        }
        if (has("connected") && !boolean(o, "connected", p.connected)) return std::nullopt;
        if (has("shield") && !num(o, "shield", p.shield, 0, 1000)) return std::nullopt;
        if (has("previewHidden") && !boolean(o, "previewHidden", p.previewHidden)) return std::nullopt;
        if (has("holdLocked") && !boolean(o, "holdLocked", p.holdLocked)) return std::nullopt;
        if (has("boardShake") && !boolean(o, "boardShake", p.boardShake)) return std::nullopt;
        for (const auto& n : nx) {
            if (!n.isDouble()) return std::nullopt;
            const double d = n.toDouble();
            if (d != std::floor(d) || d < 1 || d > 7) return std::nullopt;
            p.next.append(int(d));
        }
        s.players.append(p);
    }
    return s;
}
std::optional<GarbageMsg> parseGarbage(const QJsonObject& m) {
    if (!isType(m, T::Garbage)) return std::nullopt;
    GarbageMsg g;
    if (!str(m, "matchId", g.matchId, kMaxId, false) || !str(m, "from", g.from, kMaxId, false) || !str(m, "to", g.to, kMaxId, false) ||
        !num(m, "lines", g.lines, 0, 40) || !num(m, "frame", g.frame, 0, kMoneyMax) || !num(m, "holeSeed", g.holeSeed, 0, 0xFFFFFFFFLL))
        return std::nullopt;
    // I-31: optional; when present it must be frame or frame+1 (the only values MatchSim can produce)
    if (m.contains("readyFrame") && (!num(m, "readyFrame", g.readyFrame, 0, kMoneyMax) || g.readyFrame < g.frame || g.readyFrame > g.frame + 1))
        return std::nullopt;
    return g;
}
std::optional<MatchEnd> parseMatchEnd(const QJsonObject& m) {
    if (!isType(m, T::MatchEnd)) return std::nullopt;
    MatchEnd e; QJsonArray rs;
    if (!str(m, "matchId", e.matchId, kMaxId, false) || !num(m, "winnerTeam", e.winnerTeam, -1, 1) || !arr(m, "results", rs, 10)) return std::nullopt;
    if (!boolean(m, "aborted", e.aborted) || !num(m, "frames", e.frames, 0, kMoneyMax) || !str(m, "settlement", e.settlement, 16, false))
        return std::nullopt;
    if (e.settlement != QLatin1String("awaiting") && e.settlement != QLatin1String("none")) return std::nullopt;
    for (const auto& v : rs) {
        if (!v.isObject()) return std::nullopt;
        const auto o = v.toObject(); MatchEndPlayer r;
        if (!str(o, "playerId", r.playerId, kMaxId, false) || !num(o, "team", r.team, 0, 1) || !boolean(o, "forfeited", r.forfeited))
            return std::nullopt;
        e.results.append(r);
    }
    return e;
}
std::optional<MatchSettled> parseMatchSettled(const QJsonObject& m) {
    if (!isType(m, T::MatchSettled)) return std::nullopt;
    MatchSettled st; QJsonArray rs;
    if (!str(m, "matchId", st.matchId, kMaxId, false) || !arr(m, "results", rs, 10)) return std::nullopt;
    if (m.contains(QLatin1String("rejected")) && !boolean(m, "rejected", st.rejected)) return std::nullopt;
    for (const auto& v : rs) {
        if (!v.isObject()) return std::nullopt;
        const auto o = v.toObject(); MatchResult r;
        if (!str(o, "playerId", r.playerId, kMaxId, false) || !num(o, "coins", r.coins, 0, kMoneyMax) || !num(o, "mmrDelta", r.mmrDelta, -10000, 10000))
            return std::nullopt;
        st.results.append(r);
    }
    return st;
}
std::optional<QString> parseP2pRoom(const QJsonObject& m) {
    QString c; if (!isType(m, T::P2pRoom) || !str(m, "code", c, kMaxId, false)) return std::nullopt; return c;
}
std::optional<P2pPeer> parseP2pPeer(const QJsonObject& m) {
    if (!isType(m, T::P2pPeer)) return std::nullopt;
    P2pPeer p; int port = 0;
    if (!str(m, "addr", p.addr, 255, false) || !num(m, "port", port, 1, 65535) || !getU64(m, "seed", p.seed) || !boolean(m, "host", p.host))
        return std::nullopt;
    p.port = quint16(port);
    if (!m.value(QLatin1String("peerId")).isUndefined() && !str(m, "peerId", p.peerId, kMaxId)) return std::nullopt;
    if (!m.value(QLatin1String("peerName")).isUndefined() && !str(m, "peerName", p.peerName, kMaxName)) return std::nullopt;
    // registration fields: all three or none (matchId per backend identifier(8..128), code [A-Z0-9]{6,16})
    const bool hasM = !m.value(QLatin1String("matchId")).isUndefined(), hasC = !m.value(QLatin1String("p2pCode")).isUndefined(),
               hasE = !m.value(QLatin1String("expiresAt")).isUndefined();
    if (hasM || hasC || hasE) {
        if (!(hasM && hasC && hasE) || !str(m, "matchId", p.matchId, 128, false) || !str(m, "p2pCode", p.p2pCode, 16, false) ||
            !getInt(m, "expiresAt", p.expiresAt) || p.expiresAt <= 0 || p.matchId.size() < 8 || p.p2pCode.size() < 6)
            return std::nullopt;
        for (QChar c : p.matchId)
            if (!(c.isLetterOrNumber() && c.unicode() < 128) && c != '_' && c != '.' && c != ':' && c != '-') return std::nullopt;
        for (QChar c : p.p2pCode)
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return std::nullopt;
    }
    return p;
}
std::optional<P2pHelloMsg> parseP2pHello(const QJsonObject& m) {
    if (!isType(m, T::P2pHello)) return std::nullopt;
    P2pHelloMsg h;
    if (!num(m, "version", h.version, 0, 1000000) || !str(m, "name", h.name, kMaxName)) return std::nullopt;
    const QJsonValue sv = m.value(QLatin1String("seed"));
    if (!sv.isUndefined()) { quint64 s; if (!getU64(m, "seed", s)) return std::nullopt; h.seed = s; }
    if (!m.value(QLatin1String("das")).isUndefined()) { int d; if (!num(m, "das", d, 0, 60)) return std::nullopt; h.das = d; }
    if (!m.value(QLatin1String("arr")).isUndefined()) { int a; if (!num(m, "arr", a, 0, 60)) return std::nullopt; h.arr = a; }
    return h;
}
std::optional<std::pair<qint64, quint16>> parseP2pInput(const QJsonObject& m) {
    if (!isType(m, T::P2pInput)) return std::nullopt;
    qint64 f; int k; if (!num(m, "frame", f, 0, kMoneyMax) || !num(m, "keys", k, 0, 0xFFFF)) return std::nullopt;
    return std::make_pair(f, quint16(k));
}
std::optional<std::pair<qint64, quint32>> parseP2pHash(const QJsonObject& m) {
    if (!isType(m, T::P2pHash)) return std::nullopt;
    qint64 f, c; if (!num(m, "frame", f, 0, kMoneyMax) || !num(m, "crc", c, 0, 0xFFFFFFFFLL)) return std::nullopt;
    return std::make_pair(f, quint32(c));
}
std::optional<InputMsg> parseInput(const QJsonObject& m) {
    if (!isType(m, T::Input)) return std::nullopt;
    InputMsg i; int k;
    if (!str(m, "matchId", i.matchId, kMaxId, false) || !num(m, "frame", i.frame, 0, kMoneyMax) || !num(m, "keys", k, 0, 0xFFFF)) return std::nullopt;
    i.keys = quint16(k); return i;
}
std::optional<EffectMsg> parseEffect(const QJsonObject& m) {
    if (!isType(m, T::Effect)) return std::nullopt;
    EffectMsg e;
    if (!str(m, "matchId", e.matchId, kMaxId, false) || !num(m, "frame", e.frame, 0, kMoneyMax) || !str(m, "kind", e.kind, kMaxId, false) ||
        !str(m, "from", e.from, kMaxId, false) || !str(m, "to", e.to, kMaxId, false) || !num(m, "durationFrames", e.durationFrames, 0, 60 * 120) ||
        !num(m, "lines", e.lines, 0, 40) || !boolean(m, "rejected", e.rejected))
        return std::nullopt;
    return e;
}
std::optional<ItemUseMsg> parseItemUse(const QJsonObject& m) {
    if (!isType(m, T::ItemUse)) return std::nullopt;
    ItemUseMsg u;
    if (!str(m, "matchId", u.matchId, kMaxId, false) || !num(m, "frame", u.frame, 0, kMoneyMax) || !num(m, "slot", u.slot, 0, 7) ||
        !optStr(m, "target", u.target, kMaxId))
        return std::nullopt;
    return u;
}
std::optional<ResumedMsg> parseResumed(const QJsonObject& m) {
    if (!isType(m, T::Resumed)) return std::nullopt;
    ResumedMsg r; if (!str(m, "matchId", r.matchId, kMaxId, false) || !num(m, "frame", r.frame, 0, kMoneyMax)) return std::nullopt;
    return r;
}

QJsonObject p2pInput(qint64 frame, quint16 keys, const std::optional<P2pItem>& item) {
    auto o = p2pInput(frame, keys);
    if (item) o.insert("item", QJsonObject{{"slot", item->slot}, {"target", item->target}});
    return o;
}
std::optional<P2pInputMsg> parseP2pInputEx(const QJsonObject& m) {
    auto base = parseP2pInput(m);
    if (!base) return std::nullopt;
    P2pInputMsg r; r.frame = base->first; r.keys = base->second;
    const QJsonValue iv = m.value(QLatin1String("item"));
    if (!iv.isUndefined()) {
        if (!iv.isObject()) return std::nullopt;
        const QJsonObject io = iv.toObject(); P2pItem it;
        if (!num(io, "slot", it.slot, 0, 7) || !str(io, "target", it.target, 8, false)) return std::nullopt;
        if (it.target != "self" && it.target != "enemy" && it.target != "ally") return std::nullopt;
        r.item = it;
    }
    return r;
}

// ---- framing ----
QByteArray frameRaw(const QByteArray& body) {
    QByteArray out(4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(body.size()), out.data());
    return out + body;
}
std::optional<QByteArray> RawFrameReader::next() {
    if (overflow_ || buf_.size() < 4) return std::nullopt;
    const quint32 len = qFromBigEndian<quint32>(buf_.constData());
    if (len > kMaxFrameBytes) { overflow_ = true; buf_.clear(); return std::nullopt; }
    if (quint32(buf_.size()) < 4 + len) return std::nullopt;
    QByteArray body = buf_.mid(4, int(len));
    buf_.remove(0, 4 + int(len));
    return body;
}
QByteArray frame(const QJsonObject& m) {
    const QByteArray body = toBytes(m);
    QByteArray out(4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(body.size()), out.data());
    return out + body;
}
void FrameReader::append(const QByteArray& data) { if (!overflow_) buf_.append(data); }
std::optional<QJsonObject> FrameReader::next() {
    while (!overflow_ && buf_.size() >= 4) {
        const quint32 len = qFromBigEndian<quint32>(buf_.constData());
        if (len > kMaxFrameBytes) { overflow_ = true; buf_.clear(); return std::nullopt; }
        if (quint32(buf_.size()) < 4 + len) return std::nullopt;
        const QByteArray body = buf_.mid(4, int(len));
        buf_.remove(0, 4 + int(len));
        if (auto o = parse(body)) return o;
        ++bad_;
    }
    return std::nullopt;
}

}  // namespace blockclash::proto

namespace blockclash::proto {
QJsonObject ping() { return msg("ping"); }
QStringList itemRejectReasons() {
    return {QStringLiteral("cooldown"), QStringLiteral("no_uses_left"), QStringLiteral("no_such_slot"),
            QStringLiteral("bad_target"), QStringLiteral("not_alive"), QStringLiteral("stale_frame")};
}
}
