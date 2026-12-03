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
#include <QRegularExpression>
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
    const QByteArray payload = body ? QJsonDocument(*body).toJson(QJsonDocument::Compact) : QByteArray();
    requestRaw(verb, path, body ? &payload : nullptr, auth, playerToken, clientIp, gatewayHeaders, kDefaultMaxResponseBytes,
               std::move(cb));
}

void HttpNestClient::requestRaw(const QByteArray& verb, const QString& path, const QByteArray* payload, Auth auth,
                                const QString& playerToken, const QString& clientIp, bool gatewayHeaders,
                                qint64 maxResponseBytes, NestCallback cb) {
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
    if (payload) req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(timeoutMs_);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    QNetworkReply* reply = payload ? nam_->sendCustomRequest(req, verb, *payload) : nam_->sendCustomRequest(req, verb);
    QString route = path;
    if (path == QLatin1String("/v1/purchases")) route = QStringLiteral("purchase");
    auto oversize = std::make_shared<bool>(false);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply, oversize, maxResponseBytes](qint64 received, qint64 total) {
        if (*oversize) return;
        if (received > maxResponseBytes || total > maxResponseBytes) { *oversize = true; reply->abort(); }
    });
    connect(reply, &QNetworkReply::finished, this, [reply, cb, path, route, oversize, maxResponseBytes]() {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = reply->isOpen() ? reply->read(maxResponseBytes + 1) : QByteArray();
        if (*oversize || data.size() > maxResponseBytes || reply->bytesAvailable() > 0) {
            // explicit rejection, never a truncated parse (P2P_VERIFIER_LEASE_V1 "Common rules")
            NestResult r;
            r.httpStatus = status;
            r.error = QStringLiteral("upstream_unavailable");
            r.upstreamCode = QStringLiteral("response_too_large");
            logWarn("nest_response_too_large", {{QStringLiteral("path"), path}, {QStringLiteral("capBytes"), maxResponseBytes}});
            cb(r);
            return;
        }
        // HTTP-level errors (4xx/5xx) are reported by Qt as errors too; only transport failures matter here.
        const bool transportOk = status != 0 && (reply->error() == QNetworkReply::NoError || status >= 300);
        NestResult r = nestResultFromHttp(status, transportOk, data, route);
        bool raOk = false;
        const int ra = reply->rawHeader("Retry-After").trimmed().toInt(&raOk);
        if (raOk && ra >= 0) r.retryAfterSec = ra;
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

void HttpNestClient::p2pRegister(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/p2p/matches/register"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}

void HttpNestClient::presenceHeartbeat(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/presence/heartbeat"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}

void HttpNestClient::reserveMatch(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/matches/reserve"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::commitMatch(const QByteArray& body, NestCallback cb) {
    requestRaw("POST", QStringLiteral("/internal/v1/matches/commit"), &body, Auth::Internal, {}, {}, false,
               kDefaultMaxResponseBytes, std::move(cb));
}
void HttpNestClient::releaseMatch(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/matches/release"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::getReservation(const QString& matchId, NestCallback cb) {
    // matchId is a validated lowercase UUID (no path metacharacters)
    request("GET", QStringLiteral("/internal/v1/matches/%1/reservation").arg(matchId), nullptr, Auth::Internal, {}, {}, false,
            std::move(cb));
}
void HttpNestClient::p2pClaim(const QJsonObject& body, NestCallback cb) {
    const QByteArray payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
    requestRaw("POST", QStringLiteral("/internal/v1/p2p/verifications/claim"), &payload, Auth::Internal, {}, {}, false,
               kP2pClaimMaxResponseBytes, std::move(cb));
}
void HttpNestClient::p2pRenew(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/p2p/verifications/renew"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::p2pRelinquish(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/p2p/verifications/relinquish"), &body, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::p2pVerificationStats(NestCallback cb) {
    request("GET", QStringLiteral("/internal/v1/p2p/verifications/stats"), nullptr, Auth::Internal, {}, {}, false, std::move(cb));
}
void HttpNestClient::p2pRejectClaimed(const QJsonObject& body, NestCallback cb) {
    request("POST", QStringLiteral("/internal/v1/p2p/reject"), &body, Auth::Internal, {}, {}, false, std::move(cb));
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
    if (reservations.count(rq.matchId)) return fail(std::move(cb), 409, "reservation_required", "Match uses an online reservation.", {});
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
    if (reservations.count(matchId)) return fail(std::move(cb), 409, "reservation_required", "Match uses an online reservation.", {});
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
    if (p2pLeaseMode) return leaseFinalize(body, false, std::move(cb));
    if (!p2pQueue.empty()) p2pQueue.erase(p2pQueue.begin());
    reply(std::move(cb), 200, QJsonObject{{QStringLiteral("matchId"), body.value(QStringLiteral("matchId"))},
                                          {QStringLiteral("state"), QStringLiteral("settled")},
                                          {QStringLiteral("summaryHash"), body.value(QStringLiteral("summaryHash"))},
                                          {QStringLiteral("results"), QJsonArray()}}, {});
}

void MockNestClient::p2pReject(const QString& matchId, const QString& reason, NestCallback cb) {
    p2pVerdicts.push_back(QJsonObject{{QStringLiteral("reject"), QJsonObject{{QStringLiteral("matchId"), matchId},
                                                                            {QStringLiteral("reason"), reason}}}});
    if (p2pLeaseMode) return leaseFinalize(QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("reason"), reason}}, true, std::move(cb));
    if (!p2pQueue.empty()) p2pQueue.erase(p2pQueue.begin());
    reply(std::move(cb), 200, QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("rejected")},
                                          {QStringLiteral("reason"), reason}, {QStringLiteral("results"), QJsonArray()}}, {});
}

// Mirrors backend/src/presence/validation.ts + presence.service.ts heartbeat(): exact field set,
// UUIDs, positive safe-integer sequence, 0..100000 connections, <= 10000 unique players with
// state lobby|queue|match, players <= connections. Same sequence + same set -> idempotent ack
// (no lease extension), same sequence + different set -> 409 presence_sequence_conflict, lower
// sequence -> 409 presence_sequence_outdated.
void MockNestClient::p2pRegister(const QJsonObject& body, NestCallback cb) {
    // Mirrors backend/src/p2p/contracts.ts registration() + p2p.service.ts register().
    p2pRegisterLog.push_back(body);
    auto deliver = [this](NestCallback c, int status, QJsonObject b) {
        auto go = [this, c, status, b]() {
            if (status == 0) {
                const NestResult r = nestResultFromHttp(0, false, {}, {});
                QTimer::singleShot(replyDelayMs, this, [c, r]() { c(r); });
            } else {
                NestResult r = nestResultFromHttp(status, true, QJsonDocument(b).toJson(QJsonDocument::Compact), {});
                if (status >= 400 && b.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")) == QLatin1String("Injected failure."))
                    r.retryAfterSec = p2pRegisterRetryAfterSec;
                QTimer::singleShot(replyDelayMs, this, [c, r]() { c(r); });
            }
        };
        if (holdP2pRegister) heldRegister_.push_back(go); else go();
    };
    auto err = [](const char* code, const char* msg) {
        return QJsonObject{{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QLatin1String(code)},
                                                                {QStringLiteral("message"), QString::fromUtf8(msg)}}}};
    };
    if (p2pRegisterFailNext > 0) {
        --p2pRegisterFailNext;
        return deliver(std::move(cb), p2pRegisterFailStatus, err(p2pRegisterFailStatus == 409 ? "code_conflict" : "internal_error", "Injected failure."));
    }
    QStringList keys = body.keys(); keys.sort();
    const QStringList want{QStringLiteral("matchId"), QStringLiteral("p2pCode"), QStringLiteral("players"), QStringLiteral("rulesVersion"), QStringLiteral("seed")};
    if (keys != want) return deliver(std::move(cb), 400, err("invalid_request", "Unexpected registration fields."));
    const QString matchId = body.value(QStringLiteral("matchId")).toString(), code = body.value(QStringLiteral("p2pCode")).toString();
    if (!isValidPurchaseId(matchId)) return deliver(std::move(cb), 400, err("invalid_request", "Invalid match ID."));
    static const QRegularExpression kCode(QStringLiteral("^[A-Z0-9]{6,16}$")), kSeed(QStringLiteral("^(0|[1-9][0-9]{0,19})$"));
    if (!body.value(QStringLiteral("p2pCode")).isString() || !kCode.match(code).hasMatch())
        return deliver(std::move(cb), 400, err("invalid_code", "Invalid P2P room code."));
    const QString seed = body.value(QStringLiteral("seed")).toString();
    bool seedOk = false; seed.toULongLong(&seedOk);
    if (!body.value(QStringLiteral("seed")).isString() || !kSeed.match(seed).hasMatch() || !seedOk)
        return deliver(std::move(cb), 400, err("invalid_seed", "Seed must be a canonical decimal uint64 string."));
    if (body.value(QStringLiteral("rulesVersion")).toString() != QLatin1String("bc-rules-1"))
        return deliver(std::move(cb), 400, err("unsupported_rules", "Unsupported rules version."));
    const QJsonArray pl = body.value(QStringLiteral("players")).toArray();
    if (!body.value(QStringLiteral("players")).isArray() || pl.size() != 2) return deliver(std::move(cb), 400, err("invalid_players", "Exactly two players are required."));
    QJsonArray canonPl;
    for (const auto& v : pl) {
        const QJsonObject o = v.toObject();
        QStringList k = o.keys(); k.sort();
        if (!v.isObject() || k != QStringList{QStringLiteral("playerId"), QStringLiteral("sessionPubKey")} ||
            !isValidUuid(o.value(QStringLiteral("playerId")).toString()) || !isValidSessionPubKey(o.value(QStringLiteral("sessionPubKey")).toString()))
            return deliver(std::move(cb), 400, err("invalid_request", "Invalid player."));
        canonPl.append(QJsonObject{{QStringLiteral("playerId"), o.value(QStringLiteral("playerId")).toString().toLower()},
                                   {QStringLiteral("sessionPubKey"), o.value(QStringLiteral("sessionPubKey"))}});
    }
    if (canonPl[0].toObject().value(QStringLiteral("playerId")) == canonPl[1].toObject().value(QStringLiteral("playerId")) ||
        canonPl[0].toObject().value(QStringLiteral("sessionPubKey")) == canonPl[1].toObject().value(QStringLiteral("sessionPubKey")))
        return deliver(std::move(cb), 400, err("invalid_players", "Players and session keys must be distinct."));
    QJsonObject canon = body; canon.insert(QStringLiteral("players"), canonPl);
    auto prior = p2pRegistrations.find(matchId);
    if (prior != p2pRegistrations.end()) {
        if (prior->second.request != canon) return deliver(std::move(cb), 409, err("idempotency_conflict", "Match registration is immutable."));
        return deliver(std::move(cb), 200, QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("registered")},
                                                       {QStringLiteral("expiresAt"), double(prior->second.expiresAt)}});
    }
    if (settlements.count(matchId) || reservations.count(matchId))
        return deliver(std::move(cb), 409, err("idempotency_conflict", "Match ID is already used."));
    if (p2pCodesUsed.count(code)) return deliver(std::move(cb), 409, err("code_conflict", "P2P room code is already used."));
    p2pCodesUsed.insert(code);
    const qint64 exp = mockNowSec() + 1800;
    p2pRegistrations[matchId] = P2pRegistration{canon, exp};
    deliver(std::move(cb), 200, QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("registered")},
                                            {QStringLiteral("expiresAt"), double(exp)}});
}

int MockNestClient::releaseHeldP2pRegister() {
    auto held = std::move(heldRegister_);
    heldRegister_.clear();
    for (auto& f : held) f();
    return static_cast<int>(held.size());
}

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

// ---------------- reservations (backend/ONLINE_RESERVATIONS_V1.md) ----------------
// Strict state-machine mock of the not-yet-implemented routes: reserved -> settled|released|expired,
// terminal states never reopen; exact replays return the stored response; a different normalized
// payload is 409 idempotency_conflict. Used by tests only; the real backend is unverified.

namespace {
// backend/src/validation.ts uuid() is case-insensitive; contracts lowercase it (canonical form).
bool normUuid(const QJsonValue& v, QString* out) {
    if (!v.isString() || !isValidUuid(v.toString())) return false;
    *out = v.toString().toLower();
    return true;
}
bool safeInt(const QJsonValue& v, qint64 lo, qint64 hi, qint64* out) {
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    if (d < static_cast<double>(lo) || d > static_cast<double>(hi) || d != static_cast<double>(static_cast<qint64>(d))) return false;
    *out = static_cast<qint64>(d);
    return true;
}
bool exactKeys(const QJsonObject& o, QStringList want) {
    QStringList k = o.keys();
    k.sort();
    want.sort();
    return k == want;
}
QJsonObject errBody(const char* code, const char* msg) {
    return QJsonObject{{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QLatin1String(code)},
                                                            {QStringLiteral("message"), QString::fromUtf8(msg)}}}};
}
QString ruleTarget(const QString& sku) {
    for (const auto& v : MockNestClient::rulesDocument().value(QStringLiteral("items")).toArray())
        if (v.toObject().value(QStringLiteral("sku")).toString() == sku) return v.toObject().value(QStringLiteral("target")).toString();
    return {};
}
qint64 leaseBackoff(int attempt) { return std::min<qint64>(60, qint64(1) << std::min(std::max(attempt - 1, 0), 6)); }
}  // namespace

qint64 MockNestClient::mockNowSec() const { return QDateTime::currentSecsSinceEpoch() + clockOffsetSec; }

bool MockNestClient::hookTransient(NestCallback& cb, const QString& route) {
    const bool resRoute = route == QLatin1String("reserve");   // the flag gates only NEW admission
    const bool leaseRoute = route == QLatin1String("claim") || route == QLatin1String("renew") || route == QLatin1String("relinquish");
    if ((resRoute && !reservationsEnabled) || (leaseRoute && !leasesEnabled)) {
        const QJsonObject b = resRoute ? errBody("reservations_disabled", "Disabled.") : errBody("leases_disabled", "Disabled.");
        const NestResult r = nestResultFromHttp(503, true, QJsonDocument(b).toJson(QJsonDocument::Compact), route);
        QTimer::singleShot(replyDelayMs, this, [cb, r]() { cb(r); });
        return true;
    }
    if (busyNext <= 0 && !failAll) return false;
    if (busyNext > 0) --busyNext;
    // A: transaction_busy (Retry-After: 1); B: verification_busy (coordination lock). Same request is retried.
    const QJsonObject busy = resRoute || route == QLatin1String("commit") || route == QLatin1String("release") || route == QLatin1String("reservation")
                                 ? errBody("transaction_busy", "Busy.") : errBody("verification_busy", "Busy.");
    const NestResult r = nestResultFromHttp(503, true, QJsonDocument(busy).toJson(QJsonDocument::Compact), route);
    NestResult rr = r;
    rr.retryAfterSec = busy.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString() == QLatin1String("transaction_busy") ? busyRetryAfterSec : -1;
    QTimer::singleShot(replyDelayMs, this, [cb, rr]() { cb(rr); });
    return true;
}

void MockNestClient::replyMaybeDropped(NestCallback cb, int status, const QJsonObject& body, const QString& route) {
    if (dropNextReplies > 0) {   // the effect is committed but the worker never learns the outcome
        --dropNextReplies;
        const NestResult r = nestResultFromHttp(0, false, {}, route);
        QTimer::singleShot(replyDelayMs, this, [cb, r]() { cb(r); });
        return;
    }
    const NestResult r = nestResultFromHttp(status, true, QJsonDocument(body).toJson(QJsonDocument::Compact), route);
    QTimer::singleShot(replyDelayMs, this, [cb, r]() { cb(r); });
}

void MockNestClient::expireIfDue(const QString& matchId) {
    auto it = reservations.find(matchId);
    if (it == reservations.end() || it->second.state != QLatin1String("reserved") || mockNowSec() < it->second.expiresAt) return;
    Reservation& r = it->second;
    for (const auto& pv : r.players)   // refund every allowance, no rewards
        for (const auto& iv : pv.toObject().value(QStringLiteral("items")).toArray())
            acc_[pv.toObject().value(QStringLiteral("playerId")).toString()].inv[iv.toObject().value(QStringLiteral("sku")).toString()] +=
                iv.toObject().value(QStringLiteral("uses")).toInteger();
    r.state = QStringLiteral("expired");
    r.terminal = QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("expired")},
                             {QStringLiteral("reason"), QStringLiteral("deadline")}};
}

void MockNestClient::reserveMatch(const QJsonObject& body, NestCallback cb) {
    ++reserveCalls;
    const QString route = QStringLiteral("reserve");
    reservationLog.push_back(QStringLiteral("reserve:") + body.value(QStringLiteral("matchId")).toString());
    if (hookTransient(cb, route)) return;
    // Validation order mirrors backend/src/online/contracts.ts reserveInput() then
    // online.service.ts reserve(): shape -> rulesVersion/SKU (409 item_unavailable) -> ids,
    // then prior/replay, collision, accounts (404 player_not_found), catalog, inventory.
    auto bad = [&](const char* m) { reply(std::move(cb), 400, errBody("invalid_request", m), route); };
    auto unavailable = [&]() { reply(std::move(cb), 409, errBody("item_unavailable", "Item has no approved immutable rule."), route); };
    if (QJsonDocument(body).toJson(QJsonDocument::Compact).size() > 16 * 1024)
        return reply(std::move(cb), 413, errBody("request_too_large", "Request could not be processed."), route);
    if (!exactKeys(body, {QStringLiteral("matchId"), QStringLiteral("workerId"), QStringLiteral("rulesVersion"), QStringLiteral("players")}))
        return bad("Unexpected fields.");
    if (body.value(QStringLiteral("rulesVersion")).toString() != QLatin1String("bc-rules-1")) return unavailable();
    const QJsonValue pv = body.value(QStringLiteral("players"));
    if (!pv.isArray() || pv.toArray().size() < 2 || pv.toArray().size() > 10 || pv.toArray().size() % 2) return bad("Expected equally sized teams of 1-5 players.");
    QJsonArray canonPlayers;
    std::set<QString> seen;
    int teamCount[2] = {0, 0};
    for (const auto& v : pv.toArray()) {
        const QJsonObject p = v.toObject();
        if (!v.isObject() || !exactKeys(p, {QStringLiteral("playerId"), QStringLiteral("team"), QStringLiteral("items")})) return bad("Invalid player.");
        QString pid;
        qint64 team = -1;
        if (!normUuid(p.value(QStringLiteral("playerId")), &pid) || !safeInt(p.value(QStringLiteral("team")), 0, 1, &team)) return bad("Invalid player.");
        if (seen.count(pid)) return bad("Duplicate player.");
        seen.insert(pid);
        ++teamCount[team];
        const QJsonValue iv = p.value(QStringLiteral("items"));
        if (!iv.isArray() || iv.toArray().size() > 8) return bad("At most eight slots are supported.");
        std::map<qint64, QJsonObject> bySlot;
        std::set<QString> skus;
        for (const auto& x : iv.toArray()) {
            const QJsonObject it = x.toObject();
            qint64 slot = -1, uses = 0;
            if (!x.isObject() || !exactKeys(it, {QStringLiteral("slot"), QStringLiteral("sku"), QStringLiteral("uses")}) ||
                !safeInt(it.value(QStringLiteral("slot")), 0, 7, &slot))
                return bad("Invalid item allowance.");
            if (!it.value(QStringLiteral("sku")).isString() || ruleTarget(it.value(QStringLiteral("sku")).toString()).isEmpty()) return unavailable();
            const QString sku = it.value(QStringLiteral("sku")).toString();
            if (bySlot.count(slot) || skus.count(sku)) return bad("Duplicate slot or SKU.");
            if (!safeInt(it.value(QStringLiteral("uses")), 1, 99, &uses)) return bad("Invalid integer.");
            skus.insert(sku);
            bySlot[slot] = QJsonObject{{QStringLiteral("slot"), slot}, {QStringLiteral("sku"), sku}, {QStringLiteral("uses"), uses}};
        }
        QJsonArray sorted;
        for (const auto& kv : bySlot) sorted.append(kv.second);
        canonPlayers.append(QJsonObject{{QStringLiteral("playerId"), pid}, {QStringLiteral("team"), team}, {QStringLiteral("items"), sorted}});
    }
    if (teamCount[0] != teamCount[1]) return bad("Teams must have equal size.");
    QString matchId, workerId;
    if (!normUuid(body.value(QStringLiteral("matchId")), &matchId) || !normUuid(body.value(QStringLiteral("workerId")), &workerId))
        return bad("Invalid identifier.");
    const QJsonObject canonical{{QStringLiteral("matchId"), matchId}, {QStringLiteral("workerId"), workerId},
                                {QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")}, {QStringLiteral("players"), canonPlayers}};
    auto prior = reservations.find(matchId);
    if (prior != reservations.end()) {
        if (prior->second.canonical != canonical)
            return reply(std::move(cb), 409, errBody("idempotency_conflict", "Match reservation request is immutable."), route);
        return replyMaybeDropped(std::move(cb), 200, prior->second.response, route);   // even after termination
    }
    bool legacy = settlements.count(matchId) > 0;
    for (const auto& u : uses_) legacy = legacy || u.second.matchId.toLower() == matchId;
    if (legacy) return reply(std::move(cb), 409, errBody("idempotency_conflict", "Match ID already belongs to another workflow."), route);
    for (const auto& p : canonPlayers)   // accounts first (sorted in the backend; any missing -> 404)
        if (!acc_.count(p.toObject().value(QStringLiteral("playerId")).toString()))
            return reply(std::move(cb), 404, errBody("player_not_found", "Participant account is unavailable."), route);
    for (const auto& p : canonPlayers)
        for (const auto& x : p.toObject().value(QStringLiteral("items")).toArray()) {
            const SeedItem* si = findSeed(x.toObject().value(QStringLiteral("sku")).toString());
            if (!si || QString::fromUtf8(si->kind) != QLatin1String("item") || !si->stackable)
                return reply(std::move(cb), 409, errBody("item_unavailable", "Item is not available for reservation."), route);
        }
    for (const auto& p : canonPlayers) {   // atomic: check everything before holding anything
        const QString pid = p.toObject().value(QStringLiteral("playerId")).toString();
        for (const auto& x : p.toObject().value(QStringLiteral("items")).toArray())
            if (acc_[pid].inv[x.toObject().value(QStringLiteral("sku")).toString()] < x.toObject().value(QStringLiteral("uses")).toInteger())
                return reply(std::move(cb), 409, errBody("inventory_insufficient", "Participant allowance is unavailable."), route);
    }
    for (const auto& p : canonPlayers)
        for (const auto& x : p.toObject().value(QStringLiteral("items")).toArray())
            acc_[p.toObject().value(QStringLiteral("playerId")).toString()].inv[x.toObject().value(QStringLiteral("sku")).toString()] -=
                x.toObject().value(QStringLiteral("uses")).toInteger();
    Reservation r;
    r.workerId = workerId;
    r.rulesVersion = QStringLiteral("bc-rules-1");
    r.state = QStringLiteral("reserved");
    r.expiresAt = mockNowSec() + 1800;
    r.players = canonPlayers;
    r.canonical = canonical;
    r.response = QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("reserved")},
                             {QStringLiteral("expiresAt"), r.expiresAt}, {QStringLiteral("players"), canonPlayers},
                             {QStringLiteral("rules"), rulesDocument()}};
    reservations[matchId] = r;
    replyMaybeDropped(std::move(cb), 200, r.response, route);
}

void MockNestClient::commitMatch(const QByteArray& raw, NestCallback cb) {
    ++commitCalls;
    commitBodies.push_back(raw);
    const QString route = QStringLiteral("commit");
    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    reservationLog.push_back(QStringLiteral("commit:") + doc.object().value(QStringLiteral("matchId")).toString());
    if (hookTransient(cb, route)) return;
    if (raw.size() > kCommitMaxBodyBytes) return reply(std::move(cb), 413, errBody("request_too_large", "Request could not be processed."), route);
    if (!doc.isObject()) return reply(std::move(cb), 400, errBody("invalid_request", "Request could not be processed."), route);
    auto bad = [&](const char* m) { reply(std::move(cb), 400, errBody("invalid_request", m), route); };
    const QJsonObject body = doc.object();
    // ---- 1. shape (backend contracts.ts commitInput), independent of the stored reservation ----
    if (!exactKeys(body, {QStringLiteral("matchId"), QStringLiteral("results"), QStringLiteral("uses")})) return bad("Unexpected fields.");
    const QJsonValue resultsV = body.value(QStringLiteral("results"));
    if (!resultsV.isArray() || resultsV.toArray().size() < 2 || resultsV.toArray().size() > 10) return bad("Invalid result list.");
    QJsonArray results;
    std::set<QString> seenPlayers;
    for (const auto& v : resultsV.toArray()) {
        const QJsonObject row = v.toObject();
        QString pid;
        if (!v.isObject() || !exactKeys(row, {QStringLiteral("playerId"), QStringLiteral("won")})) return bad("Unexpected fields.");
        if (!normUuid(row.value(QStringLiteral("playerId")), &pid)) return bad("Invalid player ID.");
        if (seenPlayers.count(pid) || !row.value(QStringLiteral("won")).isBool()) return bad("Duplicate player or invalid outcome.");
        seenPlayers.insert(pid);
        results.append(QJsonObject{{QStringLiteral("playerId"), pid}, {QStringLiteral("won"), row.value(QStringLiteral("won"))}});
    }
    const QJsonValue usesV = body.value(QStringLiteral("uses"));
    if (!usesV.isArray() || usesV.toArray().size() > kCommitMaxUses) return bad("Too many use events.");
    QJsonArray uses;
    std::set<QString> useIds;
    qint64 lastFrame = -1;
    for (const auto& v : usesV.toArray()) {
        const QJsonObject u = v.toObject();
        qint64 slot = -1, frame = -1;
        QString useId, pid, tid;
        if (!v.isObject() || !exactKeys(u, {QStringLiteral("useId"), QStringLiteral("playerId"), QStringLiteral("slot"),
                                            QStringLiteral("frame"), QStringLiteral("targetId")}))
            return bad("Use events have exactly five fields.");
        if (!normUuid(u.value(QStringLiteral("useId")), &useId) || !safeInt(u.value(QStringLiteral("frame")), 0, kCommitMaxFrame, &frame))
            return bad("Invalid use event.");
        if (useIds.count(useId) || frame < lastFrame) return bad("Duplicate or unordered use event.");
        useIds.insert(useId);
        lastFrame = frame;
        if (!normUuid(u.value(QStringLiteral("playerId")), &pid) || !safeInt(u.value(QStringLiteral("slot")), 0, 7, &slot) ||
            !normUuid(u.value(QStringLiteral("targetId")), &tid))
            return bad("Invalid use event.");
        uses.append(QJsonObject{{QStringLiteral("useId"), useId}, {QStringLiteral("playerId"), pid}, {QStringLiteral("slot"), slot},
                                {QStringLiteral("frame"), frame}, {QStringLiteral("targetId"), tid}});
    }
    QString matchId;
    if (!normUuid(body.value(QStringLiteral("matchId")), &matchId)) return bad("Invalid match ID.");
    const QJsonObject normalized{{QStringLiteral("matchId"), matchId}, {QStringLiteral("results"), results}, {QStringLiteral("uses"), uses}};
    // ---- 2. stored state: terminal replay is checked before expiry and before semantics ----
    auto rit = reservations.find(matchId);
    if (rit == reservations.end()) return reply(std::move(cb), 404, errBody("reservation_not_found", "Reservation is unavailable."), route);
    Reservation& rv = rit->second;
    if (rv.state == QLatin1String("settled")) {
        if (rv.commitCanonical != normalized)
            return reply(std::move(cb), 409, errBody("idempotency_conflict", "Commit outcome is immutable."), route);
        return replyMaybeDropped(std::move(cb), 200, rv.terminal, route);
    }
    if (rv.state == QLatin1String("expired")) return reply(std::move(cb), 409, errBody("reservation_expired", "Reservation has expired."), route);
    if (rv.state != QLatin1String("reserved")) return reply(std::move(cb), 409, errBody("reservation_closed", "Reservation is closed."), route);
    expireIfDue(matchId);
    if (rv.state == QLatin1String("expired"))
        return reply(std::move(cb), 409, errBody("reservation_expired", "Reservation expired and allowances were refunded."), route);
    // ---- 3. semantics against the immutable registration (backend consumption()) ----
    if (results.size() != rv.players.size()) return bad("Results must include every participant.");
    std::map<QString, int> teamOf;
    std::map<QString, std::map<qint64, std::pair<QString, qint64>>> allowance;   // pid -> slot -> (sku, uses)
    for (const auto& p : rv.players) {
        const QJsonObject po = p.toObject();
        teamOf[po.value(QStringLiteral("playerId")).toString()] = po.value(QStringLiteral("team")).toInt();
        for (const auto& x : po.value(QStringLiteral("items")).toArray())
            allowance[po.value(QStringLiteral("playerId")).toString()][x.toObject().value(QStringLiteral("slot")).toInteger()] =
                {x.toObject().value(QStringLiteral("sku")).toString(), x.toObject().value(QStringLiteral("uses")).toInteger()};
    }
    int teamWon[2] = {-1, -1};
    for (qsizetype i = 0; i < results.size(); ++i) {
        const QJsonObject row = results.at(i).toObject();
        const QString pid = row.value(QStringLiteral("playerId")).toString();
        if (pid != rv.players.at(i).toObject().value(QStringLiteral("playerId")).toString()) return bad("Results must preserve registration order and team outcome.");
        const int t = teamOf[pid], w = row.value(QStringLiteral("won")).toBool() ? 1 : 0;
        if (teamWon[t] >= 0 && teamWon[t] != w) return bad("Results must preserve registration order and team outcome.");
        teamWon[t] = w;
    }
    if (teamWon[0] == 1 && teamWon[1] == 1) return bad("Both teams cannot win.");
    std::map<std::pair<QString, qint64>, qint64> used;
    for (const auto& v : uses) {
        const QJsonObject u = v.toObject();
        const QString pid = u.value(QStringLiteral("playerId")).toString(), tid = u.value(QStringLiteral("targetId")).toString();
        const qint64 slot = u.value(QStringLiteral("slot")).toInteger();
        if (!teamOf.count(pid) || !teamOf.count(tid)) return bad("Use references an unavailable participant or slot.");
        auto al = allowance[pid].find(slot);
        if (al == allowance[pid].end()) return bad("Use references an unavailable participant or slot.");
        const QString target = ruleTarget(al->second.first);
        if (target == QLatin1String("self") ? tid != pid : teamOf[tid] == teamOf[pid]) return bad("Invalid item target.");
        if (++used[{pid, slot}] > al->second.second) return bad("Use exceeds reserved allowance.");
    }
    QJsonArray out;
    for (const auto& p : rv.players) {   // consume used, refund unused, reward by shared policy
        const QString pid = p.toObject().value(QStringLiteral("playerId")).toString();
        for (const auto& x : p.toObject().value(QStringLiteral("items")).toArray()) {
            const qint64 slot = x.toObject().value(QStringLiteral("slot")).toInteger();
            acc_[pid].inv[x.toObject().value(QStringLiteral("sku")).toString()] += x.toObject().value(QStringLiteral("uses")).toInteger() - used[{pid, slot}];
        }
    }
    for (const auto& v : results) {
        const QString pid = v.toObject().value(QStringLiteral("playerId")).toString();
        const qint64 coins = v.toObject().value(QStringLiteral("won")).toBool() ? 25 : 10;
        acc_[pid].coins += coins;
        out.append(QJsonObject{{QStringLiteral("playerId"), pid}, {QStringLiteral("coins"), coins}, {QStringLiteral("mmrDelta"), 0}});
    }
    rv.state = QStringLiteral("settled");
    rv.commitCanonical = normalized;
    rv.terminal = QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("settled")},
                              {QStringLiteral("results"), out}};
    replyMaybeDropped(std::move(cb), 200, rv.terminal, route);
}

void MockNestClient::releaseMatch(const QJsonObject& body, NestCallback cb) {
    ++releaseCalls;
    const QString route = QStringLiteral("release");
    const QString reason = body.value(QStringLiteral("reason")).toString();
    QString matchId = body.value(QStringLiteral("matchId")).toString();
    reservationLog.push_back(QStringLiteral("release:%1:%2").arg(matchId, reason));
    if (hookTransient(cb, route)) return;
    static const QStringList kReasons{QStringLiteral("start_failed"), QStringLiteral("aborted"), QStringLiteral("worker_restart"), QStringLiteral("shutdown")};
    if (QJsonDocument(body).toJson(QJsonDocument::Compact).size() > 16 * 1024)
        return reply(std::move(cb), 413, errBody("request_too_large", "Request could not be processed."), route);
    if (!exactKeys(body, {QStringLiteral("matchId"), QStringLiteral("reason")}) || !kReasons.contains(reason) ||
        !normUuid(body.value(QStringLiteral("matchId")), &matchId))
        return reply(std::move(cb), 400, errBody("invalid_request", "Invalid release."), route);
    auto rit = reservations.find(matchId);
    if (rit == reservations.end()) return reply(std::move(cb), 404, errBody("reservation_not_found", "No online reservation."), route);
    Reservation& rv = rit->second;
    expireIfDue(matchId);
    if (rv.state == QLatin1String("expired")) return replyMaybeDropped(std::move(cb), 200, rv.terminal, route);
    if (rv.state == QLatin1String("settled")) return reply(std::move(cb), 409, errBody("reservation_closed", "Reservation settled."), route);
    if (rv.state == QLatin1String("released")) {
        if (rv.terminal.value(QStringLiteral("reason")).toString() != reason)
            return reply(std::move(cb), 409, errBody("idempotency_conflict", "Different release reason."), route);
        return replyMaybeDropped(std::move(cb), 200, rv.terminal, route);
    }
    for (const auto& p : rv.players)
        for (const auto& x : p.toObject().value(QStringLiteral("items")).toArray())
            acc_[p.toObject().value(QStringLiteral("playerId")).toString()].inv[x.toObject().value(QStringLiteral("sku")).toString()] +=
                x.toObject().value(QStringLiteral("uses")).toInteger();
    rv.state = QStringLiteral("released");
    rv.terminal = QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("released")},
                              {QStringLiteral("reason"), reason}};
    replyMaybeDropped(std::move(cb), 200, rv.terminal, route);
}

void MockNestClient::getReservation(const QString& matchId, NestCallback cb) {
    ++getReservationCalls;
    const QString route = QStringLiteral("reservation");
    reservationLog.push_back(QStringLiteral("get:") + matchId);
    if (hookTransient(cb, route)) return;
    QString id;
    if (!normUuid(QJsonValue(matchId), &id)) return reply(std::move(cb), 400, errBody("invalid_request", "Invalid player ID."), route);
    auto rit = reservations.find(id);
    if (rit == reservations.end()) return reply(std::move(cb), 404, errBody("reservation_not_found", "No online reservation."), route);
    expireIfDue(id);   // a reserved row past its deadline is finalized before responding
    const Reservation& rv = rit->second;
    reply(std::move(cb), 200,
          QJsonObject{{QStringLiteral("matchId"), id}, {QStringLiteral("workerId"), rv.workerId},
                      {QStringLiteral("rulesVersion"), rv.rulesVersion}, {QStringLiteral("state"), rv.state},
                      {QStringLiteral("expiresAt"), rv.expiresAt}, {QStringLiteral("players"), rv.players},
                      {QStringLiteral("terminal"), rv.state == QLatin1String("reserved") ? QJsonValue(QJsonValue::Null) : QJsonValue(rv.terminal)}},
          route);
}

// ---------------- P2P verifier leases (backend/P2P_VERIFIER_LEASE_V1.md) ----------------

void MockNestClient::p2pVerificationStats(NestCallback cb) {
    sweepLeases();
    int q = 0;
    for (const auto& l : p2pLeases) q += l.quarantined ? 1 : 0;
    reply(std::move(cb), 200, QJsonObject{{QStringLiteral("quarantined"), q}}, {});
}

void MockNestClient::addP2pLeaseEntry(const QJsonObject& entry) {
    P2pLease l;
    l.entry = entry;
    l.nextAttemptAt = 0;
    p2pLeases.push_back(l);
}

MockNestClient::P2pLease* MockNestClient::leaseOf(const QString& matchId) {
    for (auto& l : p2pLeases)
        if (l.entry.value(QStringLiteral("registration")).toObject().value(QStringLiteral("matchId")).toString() == matchId) return &l;
    return nullptr;
}

void MockNestClient::sweepLeases() {   // lease timeout -> eligible again after backoff; attempt 8 -> quarantine
    const qint64 now = mockNowSec();
    for (auto& l : p2pLeases)
        if (l.state == QLatin1String("claimed") && now >= l.leaseUntil) {
            l.state = QStringLiteral("pending");
            l.nextAttemptAt = l.leaseUntil + leaseBackoff(l.attempt);
            if (l.attempt >= 8) l.quarantined = true;
        }
}

void MockNestClient::p2pClaim(const QJsonObject& body, NestCallback cb) {
    ++claimCalls;
    const QString route = QStringLiteral("claim");
    if (hookTransient(cb, route)) return;
    const QString workerId = body.value(QStringLiteral("workerId")).toString().toLower(), requestId = body.value(QStringLiteral("requestId")).toString().toLower();
    if (!exactKeys(body, {QStringLiteral("workerId"), QStringLiteral("requestId")}) || !isValidUuid(workerId) || !isValidUuid(requestId))
        return reply(std::move(cb), 400, errBody("invalid_request", "Invalid claim."), route);
    sweepLeases();
    const qint64 now = mockNowSec();
    auto prior = p2pClaims.find(requestId);
    if (prior != p2pClaims.end()) {
        if (prior->second.workerId != workerId) return reply(std::move(cb), 409, errBody("idempotency_conflict", "Request ID reused."), route);
        if (prior->second.matchId.isEmpty()) return replyMaybeDropped(std::move(cb), 200, prior->second.response, route);
        P2pLease* l = leaseOf(prior->second.matchId);
        if (l && l->state == QLatin1String("claimed") && l->token == prior->second.token && now < l->leaseUntil)
            return replyMaybeDropped(std::move(cb), 200, prior->second.response, route);
        return reply(std::move(cb), 409, errBody("claim_expired", "Claim is no longer active."), route);
    }
    for (const auto& l : p2pLeases)
        if (l.state == QLatin1String("claimed") && l.workerId == workerId && now < l.leaseUntil)
            return reply(std::move(cb), 409, errBody("worker_busy", "Worker already owns a claim."), route);
    P2pLease* pick = nullptr;
    for (auto& l : p2pLeases) {
        const qint64 exp = l.entry.value(QStringLiteral("expiresAt")).toInteger();
        if (l.state != QLatin1String("pending") || l.quarantined || now < l.nextAttemptAt || (exp > 0 && now >= exp)) continue;
        if (!pick || l.nextAttemptAt < pick->nextAttemptAt) pick = &l;
    }
    P2pClaimRecord rec;
    rec.workerId = workerId;
    if (!pick) {
        rec.response = QJsonObject{{QStringLiteral("matches"), QJsonArray()}};
        p2pClaims[requestId] = rec;
        return replyMaybeDropped(std::move(cb), 200, rec.response, route);
    }
    ++pick->attempt;
    pick->state = QStringLiteral("claimed");
    pick->workerId = workerId;
    pick->token = generateToken();
    const qint64 exp = pick->entry.value(QStringLiteral("expiresAt")).toInteger();
    pick->leaseUntil = exp > 0 ? std::min(now + 60, exp) : now + 60;
    QJsonObject e = pick->entry;
    e.insert(QStringLiteral("workerId"), workerId);
    e.insert(QStringLiteral("requestId"), requestId);
    e.insert(QStringLiteral("claimToken"), pick->token);
    e.insert(QStringLiteral("leaseUntil"), pick->leaseUntil);
    e.insert(QStringLiteral("attempt"), pick->attempt);
    if (!claimPadding.isEmpty()) e.insert(QStringLiteral("padding"), QString::fromLatin1(claimPadding));
    rec.matchId = e.value(QStringLiteral("registration")).toObject().value(QStringLiteral("matchId")).toString();
    rec.token = pick->token;
    rec.response = QJsonObject{{QStringLiteral("matches"), QJsonArray{e}}};
    p2pClaims[requestId] = rec;
    replyMaybeDropped(std::move(cb), 200, rec.response, route);
}

void MockNestClient::p2pRenew(const QJsonObject& body, NestCallback cb) {
    ++renewCalls;
    const QString route = QStringLiteral("renew");
    if (hookTransient(cb, route)) return;
    const QString matchId = body.value(QStringLiteral("matchId")).toString(), workerId = body.value(QStringLiteral("workerId")).toString().toLower(),
                  token = body.value(QStringLiteral("claimToken")).toString();
    if (!exactKeys(body, {QStringLiteral("matchId"), QStringLiteral("workerId"), QStringLiteral("claimToken")}) || !isValidUuid(workerId) ||
        token.size() != 43)
        return reply(std::move(cb), 400, errBody("invalid_request", "Invalid renew."), route);
    sweepLeases();
    P2pLease* l = leaseOf(matchId);
    if (!l) return reply(std::move(cb), 404, errBody("match_not_found", "Match does not exist."), route);
    const qint64 now = mockNowSec();
    if (l->state != QLatin1String("claimed") || l->token != token || l->workerId != workerId || now >= l->leaseUntil)
        return reply(std::move(cb), 409, errBody("claim_expired", "Claim is no longer active."), route);
    const qint64 exp = l->entry.value(QStringLiteral("expiresAt")).toInteger();
    l->leaseUntil = std::max(l->leaseUntil, exp > 0 ? std::min(now + 60, exp) : now + 60);   // monotonic, never past the match deadline
    replyMaybeDropped(std::move(cb), 200, QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("leaseUntil"), l->leaseUntil}}, route);
}

void MockNestClient::p2pRelinquish(const QJsonObject& body, NestCallback cb) {
    ++relinquishCalls;
    const QString route = QStringLiteral("relinquish");
    if (hookTransient(cb, route)) return;
    const QString matchId = body.value(QStringLiteral("matchId")).toString(), workerId = body.value(QStringLiteral("workerId")).toString().toLower(),
                  token = body.value(QStringLiteral("claimToken")).toString(), reason = body.value(QStringLiteral("reason")).toString();
    static const QStringList kReasons{QStringLiteral("transient_failure"), QStringLiteral("shutdown"), QStringLiteral("unsupported_worker")};
    if (!exactKeys(body, {QStringLiteral("matchId"), QStringLiteral("workerId"), QStringLiteral("claimToken"), QStringLiteral("reason")}) ||
        !isValidUuid(workerId) || token.size() != 43 || !kReasons.contains(reason))
        return reply(std::move(cb), 400, errBody("invalid_request", "Invalid relinquish."), route);
    sweepLeases();
    P2pLease* l = leaseOf(matchId);
    if (!l) return reply(std::move(cb), 404, errBody("match_not_found", "Match does not exist."), route);
    auto rec = l->relinquished.find(token);
    if (rec != l->relinquished.end()) {   // exact retry, even after reassignment
        if (rec->second.second.value(QStringLiteral("matchId")).toString() != matchId || l->relinquishedBy[token] != workerId) return reply(std::move(cb), 409, errBody("claim_expired", "Verifier claim is no longer usable."), route);
        if (rec->second.first != reason) return reply(std::move(cb), 409, errBody("idempotency_conflict", "Different relinquish reason."), route);
        return replyMaybeDropped(std::move(cb), 200, rec->second.second, route);
    }
    const qint64 now = mockNowSec();
    if (l->state != QLatin1String("claimed") || l->token != token || l->workerId != workerId || now >= l->leaseUntil)
        return reply(std::move(cb), 409, errBody("claim_expired", "Claim is no longer active."), route);
    l->state = QStringLiteral("pending");
    l->nextAttemptAt = now + leaseBackoff(l->attempt);
    if (l->attempt >= 8) l->quarantined = true;
    const QJsonObject resp{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("pending_verification")},
                           {QStringLiteral("nextAttemptAt"), l->nextAttemptAt}, {QStringLiteral("quarantined"), l->quarantined}};
    l->relinquished[token] = {reason, resp};
    l->relinquishedBy[token] = workerId;
    replyMaybeDropped(std::move(cb), 200, resp, route);
}

void MockNestClient::p2pRejectClaimed(const QJsonObject& body, NestCallback cb) {
    p2pVerdicts.push_back(QJsonObject{{QStringLiteral("reject"), body}});
    leaseFinalize(body, true, std::move(cb));
}

// Fenced finalization: ownership is checked under the match "lock" at the time of the verdict; a
// stale/reassigned token is 409 claim_expired; terminal replay needs the same verdict + token.
void MockNestClient::leaseFinalize(const QJsonObject& body, bool reject, NestCallback cb) {
    const QString route = reject ? QStringLiteral("reject") : QStringLiteral("verified");
    if (hookTransient(cb, route)) return;
    const QString matchId = body.value(QStringLiteral("matchId")).toString();
    // backend lease-contracts.ts leaseOwner(): exactly one ownership field -> claim_required
    if (body.contains(QStringLiteral("workerId")) != body.contains(QStringLiteral("claimToken")))
        return reply(std::move(cb), 409, errBody("claim_required", "Both ownership fields are required."), route);
    if (!body.contains(QStringLiteral("workerId")) || !body.contains(QStringLiteral("claimToken"))) {
        // Deployment replay exception: terminal before lease mode, no lease history -> exact
        // tokenless semantic replay returns the saved response; a change conflicts.
        P2pLease* l = leaseOf(matchId);
        if (l && l->state == QLatin1String("terminal") && l->attempt == 0 && l->terminalToken.isEmpty()) {
            QJsonObject semantic = body;
            semantic.insert(QStringLiteral("kind"), reject ? QStringLiteral("reject") : QStringLiteral("verified"));
            if (semantic != l->terminalBody) return reply(std::move(cb), 409, errBody("idempotency_conflict", "Different terminal verdict."), route);
            return reply(std::move(cb), 200, l->terminalResponse, route);
        }
        return reply(std::move(cb), 409, errBody("claim_required", "Lease-mode verdict lacks ownership fields."), route);
    }
    const QString workerId = body.value(QStringLiteral("workerId")).toString().toLower(), token = body.value(QStringLiteral("claimToken")).toString();
    const QStringList want = reject ? QStringList{QStringLiteral("matchId"), QStringLiteral("reason"), QStringLiteral("workerId"), QStringLiteral("claimToken")}
                                    : QStringList{QStringLiteral("matchId"), QStringLiteral("summaryHash"), QStringLiteral("inputLogHash"),
                                                  QStringLiteral("winnerId"), QStringLiteral("consumed"), QStringLiteral("workerId"), QStringLiteral("claimToken")};
    if (!exactKeys(body, want) || !isValidUuid(workerId) || token.size() != 43)
        return reply(std::move(cb), 400, errBody("invalid_request", "Invalid verdict."), route);
    sweepLeases();
    P2pLease* l = leaseOf(matchId);
    if (!l) return reply(std::move(cb), 404, errBody("match_not_found", "Match does not exist."), route);
    QJsonObject semantic = body;
    semantic.remove(QStringLiteral("workerId"));
    semantic.remove(QStringLiteral("claimToken"));
    semantic.insert(QStringLiteral("kind"), reject ? QStringLiteral("reject") : QStringLiteral("verified"));
    if (l->state == QLatin1String("terminal")) {
        if (token != l->terminalToken || workerId != l->terminalWorker) return reply(std::move(cb), 409, errBody("claim_expired", "Not the finalizing claim."), route);
        if (semantic != l->terminalBody) return reply(std::move(cb), 409, errBody("idempotency_conflict", "Different terminal verdict."), route);
        return replyMaybeDropped(std::move(cb), 200, l->terminalResponse, route);
    }
    const qint64 now = mockNowSec(), exp = l->entry.value(QStringLiteral("expiresAt")).toInteger();
    if (exp > 0 && now >= exp && l->state != QLatin1String("expired")) {
        // backend fencedMatch(): a first verdict at the match deadline commits expiry + refund, then 409
        l->state = QStringLiteral("expired");
        return reply(std::move(cb), 409, errBody("claim_expired", "Match deadline has passed."), route);
    }
    if (l->state != QLatin1String("claimed") || l->token != token || l->workerId != workerId || now >= l->leaseUntil || (exp > 0 && now >= exp))
        return reply(std::move(cb), 409, errBody("claim_expired", "Claim is no longer active."), route);
    l->state = QStringLiteral("terminal");
    l->terminalToken = token;
    l->terminalWorker = workerId;
    l->terminalBody = semantic;
    l->terminalResponse = reject ? QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("rejected")},
                                               {QStringLiteral("reason"), body.value(QStringLiteral("reason"))}, {QStringLiteral("results"), QJsonArray()}}
                                 : QJsonObject{{QStringLiteral("matchId"), matchId}, {QStringLiteral("state"), QStringLiteral("settled")},
                                               {QStringLiteral("summaryHash"), body.value(QStringLiteral("summaryHash"))},
                                               {QStringLiteral("results"), QJsonArray()}};
    replyMaybeDropped(std::move(cb), 200, l->terminalResponse, route);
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
