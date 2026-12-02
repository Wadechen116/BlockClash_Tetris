#include "NestClient.h"
#include "CanonicalJson.h"
#include "Common.h"
#include "Log.h"
#include "Validation.h"
#include <algorithm>
#include <QCryptographicHash>
#include <QDateTime>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QUuid>

namespace bcs {

// ---------------- shared response mapping ----------------

NestResult nestResultFromHttp(int status, bool transportOk, const QByteArray& data, const QString& route) {
    NestResult r;
    r.httpStatus = status;
    const QJsonDocument doc = QJsonDocument::fromJson(data);
    const QJsonObject o = doc.isObject() ? doc.object() : QJsonObject();
    if (transportOk && status >= 200 && status < 300) {
        if (!doc.isObject() && status != 204) {   // every success body of this API is a JSON object
            r.error = QStringLiteral("upstream_unavailable");
            r.upstreamCode = QStringLiteral("bad_response");
            return r;
        }
        r.ok = true;
        r.body = o;
        return r;
    }
    // Error shape: {"error":{"code":"...","message":"..."}}. The message is never forwarded.
    const QString code = o.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString();
    r.upstreamCode = code;
    r.body = o;
    if (!transportOk || status < 400 || status >= 500) { r.error = QStringLiteral("upstream_unavailable"); return r; }
    static const std::map<QString, QString> common = {
        {QStringLiteral("invalid_token"), QStringLiteral("invalid_token")},
        {QStringLiteral("invalid_name"), QStringLiteral("bad_name")},
        {QStringLiteral("invalid_quantity"), QStringLiteral("bad_qty")},
        {QStringLiteral("item_not_found"), QStringLiteral("unknown_sku")},
        {QStringLiteral("already_owned"), QStringLiteral("already_owned")},
        {QStringLiteral("not_owned"), QStringLiteral("not_owned")},
        {QStringLiteral("insufficient_funds"), QStringLiteral("insufficient_funds")},
        {QStringLiteral("invalid_slot"), QStringLiteral("bad_slot")},
        {QStringLiteral("inventory_limit"), QStringLiteral("inventory_limit")},
        {QStringLiteral("balance_limit"), QStringLiteral("balance_limit")},
        {QStringLiteral("rate_limited"), QStringLiteral("rate_limited")},
        {QStringLiteral("invalid_request"), QStringLiteral("bad_request")},
    };
    if (code == QLatin1String("idempotency_conflict") && route == QLatin1String("purchase")) {
        r.error = QStringLiteral("purchase_id_conflict");
        return r;
    }
    auto it = common.find(code);
    r.error = it == common.end() ? QStringLiteral("upstream_unavailable") : it->second;
    return r;
}

// ---------------- HTTP ----------------

HttpNestClient::HttpNestClient(QString baseUrl, QString internalKey, int timeoutMs, QObject* parent)
    : QObject(parent), nam_(new QNetworkAccessManager(this)), base_(std::move(baseUrl)),
      key_(std::move(internalKey)), timeoutMs_(timeoutMs) {
    nam_->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    nam_->setStrictTransportSecurityEnabled(false);
    nam_->setCookieJar(nullptr);
}

QString HttpNestClient::clientAddressHeader(const QString& peerIp) {
    QHostAddress a;
    if (peerIp.isEmpty() || !a.setAddress(peerIp)) return {};
    bool v4 = false;
    const quint32 ip4 = a.toIPv4Address(&v4);
    if (v4) return QHostAddress(ip4).toString();
    a.setScopeId(QString());
    return a.toString();
}

void HttpNestClient::request(const QByteArray& verb, const QString& path, const QJsonObject* body, Auth auth,
                             const QString& playerToken, const QString& clientIp, bool gatewayHeaders, NestCallback cb) {
    QUrl url(base_);
    url.setPath(path);   // base_ is an origin; path always starts with /v1 or /internal/v1
    QNetworkRequest req(url);
    if (auth == Auth::Player) req.setRawHeader("Authorization", "Bearer " + playerToken.toUtf8());
    else if (auth == Auth::Internal) req.setRawHeader("Authorization", "Bearer " + key_.toUtf8());
    if (gatewayHeaders) {
        req.setRawHeader("x-tetris-gateway-key", key_.toUtf8());
        const QString ip = clientAddressHeader(clientIp);
        if (!ip.isEmpty()) req.setRawHeader("x-tetris-client-address", ip.toLatin1());
    }
    req.setRawHeader("Accept", "application/json");
    if (body) req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(timeoutMs_);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    const QByteArray payload = body ? QJsonDocument(*body).toJson(QJsonDocument::Compact) : QByteArray();
    QNetworkReply* reply = body ? nam_->sendCustomRequest(req, verb, payload) : nam_->sendCustomRequest(req, verb);
    QString route = path;
    if (path == QLatin1String("/v1/purchases")) route = QStringLiteral("purchase");
    connect(reply, &QNetworkReply::finished, this, [reply, cb, path, route]() {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = reply->isOpen() ? reply->read(4 << 20) : QByteArray();   // bounded (P2P transcripts are <= 2 MiB)
        // HTTP-level errors (4xx/5xx) are reported by Qt as errors too; only transport failures matter here.
        const bool transportOk = status != 0 && (reply->error() == QNetworkReply::NoError || status >= 300);
        NestResult r = nestResultFromHttp(status, transportOk, data, route);
        if (r.error == QLatin1String("upstream_unavailable"))
            logWarn("nest_error", {{QStringLiteral("path"), path}, {QStringLiteral("status"), status},
                                   {QStringLiteral("code"), r.upstreamCode},
                                   {QStringLiteral("netError"), static_cast<int>(reply->error())}});
        cb(r);
    });
}

void HttpNestClient::createGuest(const QString& name, const QString& ip, NestCallback cb) {
    const QJsonObject b{{QStringLiteral("name"), name}};
    request("POST", QStringLiteral("/v1/auth/guest"), &b, Auth::None, {}, ip, true, std::move(cb));
}
void HttpNestClient::profile(const QString& token, const QString& ip, NestCallback cb) {
    request("GET", QStringLiteral("/v1/profile"), nullptr, Auth::Player, token, ip, true, std::move(cb));
}
void HttpNestClient::catalog(const QString& ip, NestCallback cb) {
    request("GET", QStringLiteral("/v1/catalog"), nullptr, Auth::None, {}, ip, true, std::move(cb));
}
void HttpNestClient::purchase(const QString& token, const QString& sku, int qty, const QString& pid, const QString& ip,
                              NestCallback cb) {
    const QJsonObject b{{QStringLiteral("sku"), sku}, {QStringLiteral("qty"), qty}, {QStringLiteral("purchaseId"), pid}};
    request("POST", QStringLiteral("/v1/purchases"), &b, Auth::Player, token, ip, true, std::move(cb));
}
void HttpNestClient::equip(const QString& token, const QString& slot, const QString& sku, const QString& ip, NestCallback cb) {
    const QJsonObject b{{QStringLiteral("slot"), slot}, {QStringLiteral("sku"), sku}};
    request("POST", QStringLiteral("/v1/equip"), &b, Auth::Player, token, ip, true, std::move(cb));
}
void HttpNestClient::consumeItem(const ItemConsumeRequest& rq, NestCallback cb) {
    const QJsonObject b{{QStringLiteral("playerId"), rq.playerId}, {QStringLiteral("sku"), rq.sku},
                        {QStringLiteral("useId"), rq.useId}, {QStringLiteral("matchId"), rq.matchId},
                        {QStringLiteral("targetId"), rq.targetId}, {QStringLiteral("rulesVersion"), rq.rulesVersion}};
    request("POST", QStringLiteral("/internal/v1/items/consume"), &b, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::settleMatch(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/matches/settle"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::p2pVerifications(NestCallback cb) {
    request("GET", QStringLiteral("/internal/v1/p2p/verifications"), nullptr, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::p2pVerified(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/p2p/verified"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::p2pReject(const QString& matchId, const QString& reason, NestCallback cb) {
    const QJsonObject b{{QStringLiteral("matchId"), matchId}, {QStringLiteral("reason"), reason}};
    request("POST", QStringLiteral("/internal/v1/p2p/reject"), &b, Auth::Internal, {}, {}, false, std::move(cb));
}

void HttpNestClient::presenceHeartbeat(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/presence/heartbeat"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}

// ---------------- in-memory backend ----------------

namespace {
struct SeedItem { const char* sku; const char* name; const char* kind; qint64 price; bool stackable; const char* description; };
// backend/migrations/001 seed catalog, ordered like economy.service.ts catalog(): kind, price, sku.
const SeedItem kSeed[] = {
    {"item_haste", "疾速核心", "item", 35, true, "讓對手方塊下落加速，效果由對戰規則版本決定。"},
    {"item_slow", "緩降場", "item", 40, true, "暫時減緩自己的方塊下落，提升操作餘裕。"},
    {"item_obscure", "迷霧屏障", "item", 45, true, "暫時遮蔽對手的下一個方塊預覽。"},
    {"neon", "霓光競技場", "theme", 100, false, "青紫霓光棋盤主題。"},
    {"ocean", "深海脈衝", "theme", 180, false, "沉靜海藍棋盤主題。"},
    {"sunset", "落日熔金", "theme", 180, false, "暖橘與金色棋盤主題。"},
};
const SeedItem* findSeed(const QString& sku) {
    for (const auto& i : kSeed)
        if (sku == QString::fromUtf8(i.sku)) return &i;
    return nullptr;
}
QJsonObject presentation(const SeedItem& i) {   // backend/src/presentation.ts presentationFor()
    const QString kind = QString::fromUtf8(i.kind), sku = QString::fromUtf8(i.sku);
    return QJsonObject{{QStringLiteral("registryVersion"), 1},
                       {QStringLiteral("iconId"), kind == QLatin1String("item") ? sku : kind},
                       {QStringLiteral("materialId"), kind == QLatin1String("theme") ? QJsonValue(sku) : QJsonValue(QJsonValue::Null)},
                       {QStringLiteral("rarity"), QStringLiteral("common")},
                       {QStringLiteral("previewId"), QJsonValue(QJsonValue::Null)}};
}
}  // namespace

QJsonObject MockNestClient::rulesDocument() {
    auto def = [](const char* sku, int id, const char* kind, int cd, int dur, int mag, const char* target) {
        return QJsonObject{{QStringLiteral("sku"), QLatin1String(sku)}, {QStringLiteral("itemId"), id},
                           {QStringLiteral("kind"), QLatin1String(kind)}, {QStringLiteral("cooldownFrames"), cd},
                           {QStringLiteral("durationFrames"), dur}, {QStringLiteral("magnitude"), mag},
                           {QStringLiteral("target"), QLatin1String(target)}, {QStringLiteral("stack"), QStringLiteral("refresh_max")}};
    };
    QJsonObject payload{{QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")}, {QStringLiteral("coreRulesVersion"), 1},
                        {QStringLiteral("ticksPerSecond"), 60}, {QStringLiteral("contentVersion"), 1},
                        {QStringLiteral("draft"), true},
                        {QStringLiteral("items"), QJsonArray{def("item_haste", 1, "gravity_up", 600, 300, 100, "opponent"),
                                                            def("item_slow", 2, "gravity_down", 900, 300, 50, "self"),
                                                            def("item_obscure", 3, "preview_hide", 600, 240, 1, "opponent")}}};
    const auto bytes = canonicalJson(payload);
    payload.insert(QStringLiteral("contentHash"),
                   QString::fromLatin1(QCryptographicHash::hash(bytes.value_or(QByteArray()), QCryptographicHash::Sha256).toHex()));
    return payload;
}

QJsonObject MockNestClient::catalogBody() {
    QJsonArray items;
    for (const auto& i : kSeed) {
        QJsonObject it{{QStringLiteral("sku"), QString::fromUtf8(i.sku)}, {QStringLiteral("name"), QString::fromUtf8(i.name)},
                       {QStringLiteral("kind"), QString::fromUtf8(i.kind)}, {QStringLiteral("price"), i.price},
                       {QStringLiteral("currency"), QStringLiteral("coins")}, {QStringLiteral("stackable"), i.stackable},
                       {QStringLiteral("description"), QString::fromUtf8(i.description)},
                       {QStringLiteral("presentation"), presentation(i)}};
        // optional items[].localized (Codex msg 054): relayed to clients unchanged
        if (qstrcmp(i.sku, "neon") == 0)
            it.insert(QStringLiteral("localized"), QJsonObject{
                {QStringLiteral("zh-TW"), QJsonObject{{QStringLiteral("name"), QString::fromUtf8(i.name)}, {QStringLiteral("description"), QString::fromUtf8(i.description)}}},
                {QStringLiteral("en"), QJsonObject{{QStringLiteral("name"), QStringLiteral("Neon Arena")}, {QStringLiteral("description"), QStringLiteral("A cyan-and-violet neon board theme.")}}},
                {QStringLiteral("ja"), QJsonObject{{QStringLiteral("name"), QStringLiteral("ネオンアリーナ")}, {QStringLiteral("description"), QString()}}}});
        items.append(it);
    }
    // backend/src/currency-policy.ts walletPolicy(): virtual currency only, no cash value.
    const QJsonObject walletPolicy{{QStringLiteral("currency"), QStringLiteral("coins")},
                                   {QStringLiteral("displayName"), QStringLiteral("遊戲幣")},
                                   {QStringLiteral("initialGrant"), 500},
                                   {QStringLiteral("matchRewards"), QJsonObject{{QStringLiteral("win"), 25}, {QStringLiteral("other"), 10}}},
                                   {QStringLiteral("realMoneyEnabled"), false},
                                   {QStringLiteral("offlineRewards"), false}};
    return QJsonObject{{QStringLiteral("items"), items}, {QStringLiteral("rules"), rulesDocument()},
                       {QStringLiteral("walletPolicy"), walletPolicy}};
}

MockNestClient::MockNestClient(QObject* parent) : QObject(parent) {}

void MockNestClient::reply(NestCallback cb, int status, const QJsonObject& body, const QString& route, int times) {
    int st = status;
    QJsonObject b = body;
    if (failAll) {
        st = 503;
        b = QJsonObject{{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QStringLiteral("internal_error")},
                                                             {QStringLiteral("message"), QStringLiteral("Service is temporarily unavailable.")}}}};
        times = 1;
    }
    const NestResult r = nestResultFromHttp(st, true, QJsonDocument(b).toJson(QJsonDocument::Compact), route);
    for (int k = 0; k < times; ++k)
        QTimer::singleShot(replyDelayMs, this, [cb, r]() { cb(r); });
}

void MockNestClient::fail(NestCallback cb, int status, const char* code, const char* message, const QString& route) {
    reply(std::move(cb), status,
          QJsonObject{{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QLatin1String(code)},
                                                           {QStringLiteral("message"), QString::fromUtf8(message)}}}},
          route);
}

const QString* MockNestClient::accountOf(const QString& token) const {
    auto it = tokenHashToAcc_.find(hashToken(token));
    return it == tokenHashToAcc_.end() ? nullptr : &it->second;
}

QJsonObject MockNestClient::profileJson(const QString& id) const {
    const Account& a = acc_.at(id);
    QJsonArray inv;
    for (const auto& kv : a.inv)   // ORDER BY sku, qty > 0
        if (kv.second > 0) inv.append(QJsonObject{{QStringLiteral("sku"), kv.first}, {QStringLiteral("qty"), kv.second}});
    return QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("name"), a.name},
                       {QStringLiteral("coins"), a.coins}, {QStringLiteral("gems"), a.gems},
                       {QStringLiteral("mmr"), a.mmr},
                       {QStringLiteral("equipped"), QJsonObject{{QStringLiteral("theme"), a.theme}, {QStringLiteral("skin"), a.skin}}},
                       {QStringLiteral("inventory"), inv}};
}

void MockNestClient::createGuest(const QString& name, const QString&, NestCallback cb) {
    const auto n = normalizeDisplayName(name);
    if (!n) return fail(std::move(cb), 400, "invalid_name", "Player name must contain 1–24 visible characters.", {});
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString token = QString::fromLatin1(randomBytes(32).toHex());   // auth.service.ts: 32 random bytes, hex
    tokenHashToAcc_[hashToken(token)] = id;
    Account& a = acc_[id];
    a.name = *n;
    a.inv[QStringLiteral("neon")] = 1;
    reply(std::move(cb), 201, QJsonObject{{QStringLiteral("playerId"), id}, {QStringLiteral("token"), token},
                                          {QStringLiteral("profile"), profileJson(id)}}, {});
}

void MockNestClient::profile(const QString& token, const QString&, NestCallback cb) {
    ++profileCalls;
    if (failProfile) return fail(std::move(cb), 503, "internal_error", "Service is temporarily unavailable.", {});
    const QString* id = accountOf(token);
    if (!id) return fail(std::move(cb), 401, "invalid_token", "Session is invalid or expired.", {});
    const QJsonObject body{{QStringLiteral("profile"), profileJson(*id)}};   // snapshot taken at request time
    if (holdProfiles) { heldProfiles_.emplace_back(std::move(cb), body); return; }
    reply(std::move(cb), 200, body, {});
}

int MockNestClient::releaseHeldProfiles(bool reverseOrder) {
    auto held = std::move(heldProfiles_);
    heldProfiles_.clear();
    if (reverseOrder) std::reverse(held.begin(), held.end());
    for (auto& h : held) reply(std::move(h.first), 200, h.second, {});
    return static_cast<int>(held.size());
}

void MockNestClient::catalog(const QString&, NestCallback cb) {
    if (failCatalog) return fail(std::move(cb), 503, "internal_error", "Service is temporarily unavailable.", {});
    reply(std::move(cb), 200, catalogOverride.isEmpty() ? catalogBody() : catalogOverride, {});
}

void MockNestClient::purchase(const QString& token, const QString& sku, int qty, const QString& pid, const QString&,
                              NestCallback cb) {
    const QString route = QStringLiteral("purchase");
    const QString* idp = accountOf(token);
    if (!idp) return fail(std::move(cb), 401, "invalid_token", "Session is invalid or expired.", route);
    const QString id = *idp;
    if (qty < 1 || qty > 99) return fail(std::move(cb), 400, "invalid_quantity", "Quantity must be an integer from 1 to 99.", route);
    const QString key = id + QLatin1Char('\n') + pid;
    auto pit = purchases_.find(key);
    if (pit != purchases_.end()) {
        if (pit->second.sku != sku || pit->second.qty != qty)
            return fail(std::move(cb), 409, "idempotency_conflict", "Purchase ID is already bound to another request.", route);
        return reply(std::move(cb), 200, pit->second.response, route);
    }
    const SeedItem* it = findSeed(sku);
    if (!it) return fail(std::move(cb), 404, "item_not_found", "Item is unavailable.", route);
    if (!it->stackable && qty != 1) return fail(std::move(cb), 400, "invalid_quantity", "This item can only be purchased once.", route);
    Account& a = acc_[id];
    if (!it->stackable && a.inv[sku] > 0) return fail(std::move(cb), 409, "already_owned", "This item is already owned.", route);
    const qint64 cost = it->price * qty;
    if (a.coins < cost) return fail(std::move(cb), 409, "insufficient_funds", "Insufficient balance.", route);
    a.coins -= cost;
    a.inv[sku] += qty;
    const QJsonObject resp{{QStringLiteral("purchaseId"), pid}, {QStringLiteral("profile"), profileJson(id)}};
    purchases_[key] = {sku, qty, resp};
    reply(std::move(cb), 200, resp, route);
}

void MockNestClient::equip(const QString& token, const QString& slot, const QString& sku, const QString&, NestCallback cb) {
    const QString* idp = accountOf(token);
    if (!idp) return fail(std::move(cb), 401, "invalid_token", "Session is invalid or expired.", {});
    if (slot != QLatin1String("theme") && slot != QLatin1String("skin"))
        return fail(std::move(cb), 400, "invalid_slot", "Unsupported equipment slot.", {});
    Account& a = acc_[*idp];
    const SeedItem* it = findSeed(sku);
    if (!it || a.inv[sku] <= 0 || slot != QString::fromUtf8(it->kind))
        return fail(std::move(cb), 409, "not_owned", "An owned item matching this slot is required.", {});
    (slot == QLatin1String("theme") ? a.theme : a.skin) = sku;
    reply(std::move(cb), 200, QJsonObject{{QStringLiteral("profile"), profileJson(*idp)}}, {});
}

void MockNestClient::consumeItem(const ItemConsumeRequest& rq, NestCallback cb) {
    ++consumeCalls;
    consumeLog.push_back(QJsonObject{{QStringLiteral("playerId"), rq.playerId}, {QStringLiteral("sku"), rq.sku},
                                     {QStringLiteral("useId"), rq.useId}, {QStringLiteral("matchId"), rq.matchId},
                                     {QStringLiteral("targetId"), rq.targetId}, {QStringLiteral("rulesVersion"), rq.rulesVersion}});
    if (!isValidUuid(rq.playerId) || !isValidUuid(rq.targetId) || !isValidPurchaseId(rq.useId) || !isValidPurchaseId(rq.matchId))
        return fail(std::move(cb), 400, "invalid_request", "Invalid player ID.", {});
    if (!acc_.count(rq.playerId)) return fail(std::move(cb), 404, "player_not_found", "Player does not exist.", {});
    const QString key = rq.playerId + QLatin1Char('\n') + rq.useId;
    auto u = uses_.find(key);
    if (u != uses_.end()) {
        if (u->second.sku != rq.sku || u->second.matchId != rq.matchId || u->second.targetId != rq.targetId ||
            u->second.rulesVersion != rq.rulesVersion)
            return fail(std::move(cb), 409, "idempotency_conflict", "Use ID is already bound to another item or match context.", {});
        return reply(std::move(cb), 200, u->second.response, {}, duplicateConsumeReplies ? 2 : 1);
    }
    Account& a = acc_[rq.playerId];
    const SeedItem* it = findSeed(rq.sku);
    if (!it || QString::fromUtf8(it->kind) != QLatin1String("item") || a.inv[rq.sku] <= 0)
        return fail(std::move(cb), 409, "not_owned", "A usable item is required.", {});
    --a.inv[rq.sku];
    const QJsonObject resp{{QStringLiteral("useId"), rq.useId}, {QStringLiteral("sku"), rq.sku},
                           {QStringLiteral("profile"), profileJson(rq.playerId)}};
    uses_[key] = {rq.sku, rq.matchId, rq.targetId, rq.rulesVersion, resp};
    reply(std::move(cb), 200, resp, {}, duplicateConsumeReplies ? 2 : 1);
}

void MockNestClient::settleMatch(const QJsonObject& body, NestCallback cb) {
    ++settleCalls;
    if (failAll) return reply(std::move(cb), 503, {}, {});
    const QString matchId = body.value(QStringLiteral("matchId")).toString();
    const QJsonArray in = body.value(QStringLiteral("results")).toArray();
    if (body.size() != 2 || !isValidPurchaseId(matchId) || in.size() < 2 || in.size() > 10)
        return fail(std::move(cb), 400, "invalid_results", "Expected 2–10 match participants.", {});
    std::map<QString, bool> canonical;
    for (const auto& v : in) {
        const QJsonObject row = v.toObject();
        const QString pid = row.value(QStringLiteral("playerId")).toString();
        if (row.size() != 2 || !isValidUuid(pid) || canonical.count(pid) || !row.value(QStringLiteral("won")).isBool())
            return fail(std::move(cb), 400, "invalid_results", "Duplicate player or invalid result.", {});
        canonical[pid] = row.value(QStringLiteral("won")).toBool();
    }
    QJsonArray canon, results;
    for (const auto& kv : canonical) {
        canon.append(QJsonObject{{QStringLiteral("playerId"), kv.first}, {QStringLiteral("won"), kv.second}});
        results.append(QJsonObject{{QStringLiteral("playerId"), kv.first}, {QStringLiteral("coins"), kv.second ? 25 : 10},
                                   {QStringLiteral("mmrDelta"), 0}});
    }
    const QJsonObject canonBody{{QStringLiteral("matchId"), matchId}, {QStringLiteral("results"), canon}};
    auto prior = settlements.find(matchId);
    if (prior != settlements.end()) {
        if (prior->second != canonBody)
            return fail(std::move(cb), 409, "idempotency_conflict", "Match ID is already settled with different results.", {});
    } else {
        for (const auto& kv : canonical) {
            if (!acc_.count(kv.first)) return fail(std::move(cb), 404, "player_not_found", "Player does not exist.", {});
        }
        for (const auto& kv : canonical) acc_[kv.first].coins += kv.second ? 25 : 10;
        settlements[matchId] = canonBody;
    }
    reply(std::move(cb), 200, QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("results"), results}}, {});
}

void MockNestClient::p2pVerifications(NestCallback cb) {
    QJsonArray m;
    if (!p2pQueue.empty()) m.append(p2pQueue.front());
    reply(std::move(cb), 200, QJsonObject{{QStringLiteral("matches"), m}}, {});
}

void MockNestClient::p2pVerified(const QJsonObject& body, NestCallback cb) {
    p2pVerdicts.push_back(QJsonObject{{QStringLiteral("verified"), body}});
    if (!p2pQueue.empty()) p2pQueue.erase(p2pQueue.begin());
    reply(std::move(cb), 200, QJsonObject{{QStringLiteral("matchId"), body.value(QStringLiteral("matchId"))},
                                          {QStringLiteral("state"), QStringLiteral("settled")},
                                          {QStringLiteral("summaryHash"), body.value(QStringLiteral("summaryHash"))},
                                          {QStringLiteral("results"), QJsonArray()}}, {});
}

void MockNestClient::p2pReject(const QString& matchId, const QString& reason, NestCallback cb) {
    p2pVerdicts.push_back(QJsonObject{{QStringLiteral("reject"), QJsonObject{{QStringLiteral("matchId"), matchId},
                                                                            {QStringLiteral("reason"), reason}}}});
    if (!p2pQueue.empty()) p2pQueue.erase(p2pQueue.begin());
    reply(std::move(cb), 200, QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("rejected")},
                                          {QStringLiteral("reason"), reason}, {QStringLiteral("results"), QJsonArray()}}, {});
}

// Mirrors backend/src/presence/validation.ts + presence.service.ts heartbeat(): exact field set,
// UUIDs, positive safe-integer sequence, 0..100000 connections, <= 10000 unique players with
// state lobby|queue|match, players <= connections. Same sequence + same set -> idempotent ack
// (no lease extension), same sequence + different set -> 409 presence_sequence_conflict, lower
// sequence -> 409 presence_sequence_outdated.
void MockNestClient::presenceHeartbeat(const QJsonObject& body, NestCallback cb) {
    ++presenceCalls;
    presenceLog.push_back(body);
    if (dropPresence) return;
    if (failPresence) return fail(std::move(cb), 503, "internal_error", "Service is temporarily unavailable.", {});
    auto invalid = [&](const char* m) { fail(std::move(cb), 400, "invalid_presence", m, {}); };
    static const QStringList kFields{QStringLiteral("connections"), QStringLiteral("players"), QStringLiteral("sequence"), QStringLiteral("serverId")};
    QStringList keys = body.keys();
    keys.sort();
    if (keys != kFields) return invalid("Unexpected presence fields.");
    const QString serverId = body.value(QStringLiteral("serverId")).toString().toLower();
    if (!isValidUuid(serverId)) return invalid("Presence identifiers must be UUIDs.");
    const QJsonValue seqV = body.value(QStringLiteral("sequence")), conV = body.value(QStringLiteral("connections"));
    const double seqD = seqV.toDouble(-1), conD = conV.toDouble(-1);
    if (!seqV.isDouble() || seqD < 1 || seqD > 9007199254740991.0 || seqD != static_cast<double>(static_cast<qint64>(seqD)))
        return invalid("Presence sequence must be a positive safe integer.");
    if (!conV.isDouble() || conD < 0 || conD > 100000 || conD != static_cast<double>(static_cast<qint64>(conD)))
        return invalid("Invalid connection count.");
    const QJsonValue plV = body.value(QStringLiteral("players"));
    if (!plV.isArray() || plV.toArray().size() > 10000) return invalid("Too many players in presence snapshot.");
    std::map<QString, QString> set;
    for (const auto& v : plV.toArray()) {
        const QJsonObject row = v.toObject();
        if (!v.isObject() || row.size() != 2) return invalid("Invalid player row.");
        const QString pid = row.value(QStringLiteral("playerId")).toString().toLower();
        const QString st = row.value(QStringLiteral("state")).toString();
        if (!isValidUuid(pid)) return invalid("Presence identifiers must be UUIDs.");
        if (set.count(pid)) return invalid("Duplicate player in presence snapshot.");
        if (st != QLatin1String("lobby") && st != QLatin1String("queue") && st != QLatin1String("match"))
            return invalid("Invalid player presence state.");
        set[pid] = st;
    }
    if (static_cast<double>(set.size()) > conD) return invalid("Player count cannot exceed raw connection count.");
    QJsonArray sorted;
    for (const auto& kv : set) sorted.append(QJsonObject{{QStringLiteral("playerId"), kv.first}, {QStringLiteral("state"), kv.second}});
    const qint64 seq = static_cast<qint64>(seqD);
    const QJsonObject canonical{{QStringLiteral("sequence"), seq}, {QStringLiteral("connections"), static_cast<qint64>(conD)},
                                {QStringLiteral("players"), sorted}};
    auto prior = presence.find(serverId);
    if (prior != presence.end() && seq < prior->second.sequence)
        return fail(std::move(cb), 409, "presence_sequence_outdated", "Presence sequence is older than the last accepted snapshot.", {});
    if (prior != presence.end() && seq == prior->second.sequence) {
        if (prior->second.canonical != canonical)
            return fail(std::move(cb), 409, "presence_sequence_conflict", "Presence sequence is already bound to another snapshot.", {});
        QJsonObject ack = prior->second.ack;
        ack.insert(QStringLiteral("idempotent"), true);
        return reply(std::move(cb), 200, ack, {});
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QJsonObject ack{{QStringLiteral("serverId"), serverId}, {QStringLiteral("sequence"), seq},
                          {QStringLiteral("acceptedAt"), now.toString(Qt::ISODateWithMs)},
                          {QStringLiteral("expiresAt"), now.addSecs(30).toString(Qt::ISODateWithMs)},
                          {QStringLiteral("idempotent"), false}};
    presence[serverId] = {seq, canonical, ack};
    reply(std::move(cb), 200, ack, {});
}

qint64 MockNestClient::coins(const QString& id) const {
    auto it = acc_.find(id);
    return it == acc_.end() ? -1 : it->second.coins;
}
qint64 MockNestClient::mmr(const QString& id) const {
    auto it = acc_.find(id);
    return it == acc_.end() ? -1 : it->second.mmr;
}
void MockNestClient::setMmr(const QString& id, int v) { acc_[id].mmr = v; }
void MockNestClient::grant(const QString& id, const QString& sku, int q) { acc_[id].inv[sku] += q; }
qint64 MockNestClient::qty(const QString& id, const QString& sku) const {
    auto it = acc_.find(id);
    if (it == acc_.end()) return 0;
    auto s = it->second.inv.find(sku);
    return s == it->second.inv.end() ? 0 : s->second;
}

}  // namespace bcs
