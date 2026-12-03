#include "Server.h"
#include <QUuid>
#include <QDir>
#include "Common.h"
#include "Log.h"
#include "OpsHttp.h"
#include "Replay.h"
#include "Validation.h"
#include <QJsonArray>
#include <memory>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslServer>
#include <QDateTime>
#include "TlsReload.h"
#include <QTcpServer>
#include <QThreadPool>
#include <QTimer>
#include <algorithm>
#include <QWebSocket>
#include <QWebSocketServer>
#include <chrono>
#include <cmath>

namespace bcs {
namespace {
// shop_catalog relay cap (= protocol kMaxShopCatalogBytes, Codex msg 055); other messages keep 256 KiB on the client
constexpr int kMaxShopCatalogBytes = 1024 * 1024;

QJsonObject msg(const char* t) { return QJsonObject{{QStringLiteral("t"), QLatin1String(t)}}; }

bool validRid(const QJsonValue& v) {
    if (v.isUndefined() || v.isNull()) return true;
    if (v.isString()) return v.toString().size() <= 64;
    if (v.isDouble()) return std::isfinite(v.toDouble());
    return false;
}

QJsonObject withRid(QJsonObject o, const QJsonValue& rid) {
    if (!rid.isUndefined() && !rid.isNull()) o.insert(QStringLiteral("rid"), rid);
    return o;
}

// Client-facing message for each error code (fixed strings; never internal details).
QString errorText(const QString& code) {
    static const std::map<QString, const char*> m = {
        {QStringLiteral("bad_json"), "message is not a JSON object"},
        {QStringLiteral("bad_request"), "invalid or missing fields"},
        {QStringLiteral("unknown_type"), "unknown message type"},
        {QStringLiteral("auth_required"), "send hello first"},
        {QStringLiteral("already_authenticated"), "already authenticated"},
        {QStringLiteral("rate_limited"), "too many messages"},
        {QStringLiteral("too_large"), "message too large"},
        {QStringLiteral("bad_name"), "display name must be 1-24 visible characters"},
        {QStringLiteral("invalid_token"), "token invalid; reconnect without token"},
        {QStringLiteral("token_expired"), "token expired; reconnect without token"},
        {QStringLiteral("banned"), "account suspended"},
        {QStringLiteral("upstream_unavailable"), "service temporarily unavailable"},
        {QStringLiteral("unknown_sku"), "unknown item"},
        {QStringLiteral("bad_qty"), "invalid quantity"},
        {QStringLiteral("already_owned"), "item already owned"},
        {QStringLiteral("insufficient_funds"), "not enough currency"},
        {QStringLiteral("purchase_id_conflict"), "purchaseId already used for a different purchase"},
        {QStringLiteral("not_owned"), "item not owned"},
        {QStringLiteral("bad_slot"), "invalid slot"},
        {QStringLiteral("bad_mode"), "invalid mode"},
        {QStringLiteral("bad_team_size"), "teamSize must be 1..5"},
        {QStringLiteral("party_too_large"), "party larger than team size"},
        {QStringLiteral("already_queued"), "already in queue"},
        {QStringLiteral("not_queued"), "not in queue"},
        {QStringLiteral("in_match"), "already in a match"},
        {QStringLiteral("not_in_match"), "not in this match"},
        {QStringLiteral("not_party_leader"), "only the party leader can queue"},
        {QStringLiteral("party_not_found"), "party not found"},
        {QStringLiteral("party_full"), "party is full"},
        {QStringLiteral("in_party"), "already in a party"},
        {QStringLiteral("not_in_party"), "not in a party"},
        {QStringLiteral("party_busy"), "party members are busy"},
        {QStringLiteral("shutting_down"), "server is shutting down"},
        {QStringLiteral("input_rejected"), "input rejected"},
        {QStringLiteral("items_disabled"), "no items in this match"},
        {QStringLiteral("not_alive"), "player is not alive"},
        {QStringLiteral("cooldown"), "item on cooldown"},
        {QStringLiteral("bad_target"), "invalid target"},
        {QStringLiteral("item_unavailable"), "item not available"},
        {QStringLiteral("item_rejected"), "item use rejected"},
        {QStringLiteral("code_not_found"), "code not found or expired"},
        {QStringLiteral("code_in_use"), "code already in use"},
        {QStringLiteral("session_replaced"), "signed in from another connection"},
        {QStringLiteral("idle_timeout"), "connection idle"},
        {QStringLiteral("server_full"), "server full"},
        {QStringLiteral("internal"), "internal error"},
        {QStringLiteral("inventory_limit"), "inventory limit reached"},
        {QStringLiteral("balance_limit"), "balance limit reached"},
        {QStringLiteral("loadout_unavailable"), "could not load item loadout; match not started, queue again"},
        {QStringLiteral("item_pending"), "previous use of this item is still being processed"},
    };
    auto it = m.find(code);
    return it == m.end() ? QStringLiteral("request failed") : QLatin1String(it->second);
}

}  // namespace

bool constantTimeEquals(const QByteArray& a, const QByteArray& b) {
    if (a.size() != b.size()) return false;
    unsigned char d = 0;
    for (int i = 0; i < a.size(); ++i) d |= static_cast<unsigned char>(a[i] ^ b[i]);
    return d == 0;
}

Server::Server(const Config& cfg, INestClient* nest, QObject* parent)
    : QObject(parent), cfg_(cfg), nest_(nest) {
    if (auto s = parseGarbageStrategy(cfg_.garbageStrategy)) strategy_ = *s;
}

Server::~Server() {
    for (auto& kv : rooms_) kv.second->deleteLater();
}

bool Server::start(QString* err) {
    const bool tls = !cfg_.tlsCert.isEmpty() && !cfg_.tlsKey.isEmpty();
    if (!tls && !cfg_.dev) { *err = QStringLiteral("TLS required outside --dev"); return false; }
    // Own listener (QTcpServer / QSslServer) so the accept backlog is configurable; accepted
    // sockets are handed to QWebSocketServer for the HTTP upgrade. TLS is terminated by QSslServer
    // before the upgrade, so the WebSocket layer runs in non-secure mode over the encrypted socket.
    ws_ = new QWebSocketServer(QStringLiteral("BlockClash"), QWebSocketServer::NonSecureMode, this);
    ws_->setMaxPendingConnections(4096);
    ws_->setHandshakeTimeout(std::chrono::milliseconds(cfg_.handshakeTimeoutMs));
    if (tls) {
        TlsMaterial mat;
        if (!loadTlsMaterial(cfg_.tlsCert, cfg_.tlsKey, QDateTime::currentDateTimeUtc(), &mat, err)) return false;
        if (!probeTlsPairBlocking(mat, 5000, err)) return false;   // key must match the certificate
        const QSslConfiguration sc = makeServerTlsConfig(mat);
        auto* ssl = new QSslServer(this);
        ssl->setSslConfiguration(sc);
        ssl->setHandshakeTimeout(cfg_.handshakeTimeoutMs);
        connect(ssl, &QSslServer::errorOccurred, this, [](QSslSocket*, QAbstractSocket::SocketError e) {
            logDebug("tls_error", {{QStringLiteral("error"), static_cast<int>(e)}});
        });
        listener_ = ssl;
        tlsReloader_ = new TlsReloader(ssl, cfg_.tlsCert, cfg_.tlsKey, mat, cfg_.tlsReloadPollSec, cfg_.tlsReloadDebounceMs, this);
        tlsReloader_->start();
    } else {
        listener_ = new QTcpServer(this);
        logWarn("insecure_dev_mode", {{QStringLiteral("msg"), QStringLiteral("plain ws:// enabled by --dev")}});
    }
    listener_->setListenBacklogSize(cfg_.listenBacklog);
    listener_->setMaxPendingConnections(4096);
    if (!listener_->listen(QHostAddress(cfg_.bind), cfg_.port)) { *err = QStringLiteral("cannot listen: %1").arg(listener_->errorString()); return false; }
    connect(listener_, &QTcpServer::pendingConnectionAvailable, this, [this]() {
        while (QTcpSocket* sock = listener_->nextPendingConnection()) ws_->handleConnection(sock);
    });
    connect(ws_, &QWebSocketServer::newConnection, this, &Server::onNewConnection);
    connect(listener_, &QTcpServer::acceptError, this, [](QAbstractSocket::SocketError e) {
        logWarn("accept_error", {{QStringLiteral("error"), static_cast<int>(e)}});
    });

    if (cfg_.opsPort != 0) {
        ops_ = new OpsHttpServer([this](const OpsHttpServer::Request& rq, OpsHttpServer::Respond respond) {
            handleOps(rq, std::move(respond));
        }, ReplayLimits().maxBytes, this);
        if (!ops_->listen(QHostAddress(cfg_.opsBind), cfg_.opsPort, err)) { *err = QStringLiteral("ops port: ") + *err; return false; }
    }
    outbox_ = new SettlementOutbox(nest_, cfg_.spoolDir, this);
    outbox_->onSettled = [this](const QString& id, const QJsonObject& resp) { onSettled(id, resp); };
    outbox_->onRejected = [this](const QString& id, const QString&) { onSettlementRejected(id); };
    if (!outbox_->init(err)) return false;
    // The manager also runs when the flag is off but earlier reservations are still on disk:
    // their commit/release retries and GET reconciliation must never be dropped. Only NEW
    // matches are gated by item-reservations (newMatchReservations()).
    const QString resDir = cfg_.spoolDir + QStringLiteral("/reservations");
    const bool leftovers = !cfg_.spoolDir.isEmpty() &&
        !QDir(resDir).entryList({QStringLiteral("*-*-*-*-*.json")}, QDir::Files).isEmpty();
    if (cfg_.itemReservations || leftovers) {
        const QString gate = cfg_.itemReservations ? reservationGateError(cfg_.matchMaxSeconds, cfg_.spoolDir) : QString();
        if (!gate.isEmpty()) { *err = gate; return false; }
        reservations_ = new ReservationManager(nest_, resDir,
                                               QUuid::createUuid().toString(QUuid::WithoutBraces), cfg_.matchMaxSeconds, this);
        reservations_->onSettled = [this](const QString& id, const QJsonObject& resp) { onSettled(id, resp); };
        reservations_->onRejected = [this](const QString& id, const QString&) { onSettlementRejected(id); };
        if (!reservations_->init(err)) return false;
        logInfo("item_reservations", {{QStringLiteral("workerId"), reservations_->workerId()},
                                      {QStringLiteral("newMatches"), cfg_.itemReservations}, {QStringLiteral("recovering"), leftovers}});
    }
    if (cfg_.p2pVerifyPollMs > 0) {
        std::map<QString, QByteArray> keys;
        if (!cfg_.p2pIssuerKeys.isEmpty()) parseIssuerKeys(cfg_.p2pIssuerKeys, &keys);
        P2pLeaseOptions lease;
        lease.enabled = cfg_.p2pVerifyLease;   // off: legacy GET pending queue, unchanged
        lease.workerId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        p2pVerifier_ = new P2pVerifier(nest_, keys, cfg_.p2pVerifyPollMs, &metrics_, this, lease);
        p2pVerifier_->start();
    }
    if (cfg_.presenceIntervalMs > 0) {
        presence_ = new PresenceReporter(nest_, [this]() { return presenceSnapshot(); }, cfg_.presenceIntervalMs,
                                         cfg_.presenceDebounceMs, cfg_.nestTimeoutMs, this);
        presence_->start();
    }
    house_ = new QTimer(this);
    house_->setInterval(200);
    connect(house_, &QTimer::timeout, this, &Server::housekeeping);
    house_->start();
    logInfo("server_listening", {{QStringLiteral("port"), port()}, {QStringLiteral("tls"), tls},
                                 {QStringLiteral("opsPort"), opsPort()}, {QStringLiteral("strategy"), garbageStrategyName(strategy_)}});
    return true;
}

quint16 Server::port() const { return listener_ ? listener_->serverPort() : 0; }
quint16 Server::opsPort() const { return ops_ ? ops_->port() : 0; }

MatchRoom* Server::roomOf(const QString& acc) const {
    auto it = accountMatch_.find(acc);
    if (it == accountMatch_.end()) return nullptr;
    auto r = rooms_.find(it->second);
    return r == rooms_.end() ? nullptr : r->second;
}

PresenceSnapshot Server::presenceSnapshot() const {
    PresenceSnapshot snap;
    snap.connections = static_cast<int>(sessions_.size());
    snap.players.reserve(byAccount_.size());
    for (const auto& kv : byAccount_) {
        auto it = sessions_.find(kv.second);
        // byAccount_ only maps to the live, newest socket; replaced sockets are detached and
        // disconnected (grace) players are removed on disconnect, so neither is reported.
        if (it == sessions_.end() || it->second.accountId != kv.first) continue;
        const QString state = accountMatch_.count(kv.first) ? QStringLiteral("match")
                              : (mm_.isQueued(kv.first) || it->second.queuePending) ? QStringLiteral("queue")
                                                                                     : QStringLiteral("lobby");
        snap.players.emplace_back(kv.first, state);
    }
    return snap;
}

// ---------------- connections ----------------

void Server::onNewConnection() {
    while (QWebSocket* ws = ws_->nextPendingConnection()) {
        ++metrics_.connectionsTotal;
        const QString ip = ws->peerAddress().toString();
        if (static_cast<int>(sessions_.size()) >= cfg_.maxConnections || perIp_[ip] >= cfg_.maxConnectionsPerIp) {
            ++metrics_.connectionsRejected;
            ws->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("t"), QStringLiteral("error")},
                {QStringLiteral("code"), QStringLiteral("server_full")}, {QStringLiteral("msg"), errorText(QStringLiteral("server_full"))}}).toJson(QJsonDocument::Compact)));
            ws->close(static_cast<QWebSocketProtocol::CloseCode>(1013)  /* Try Again Later */);
            ws->deleteLater();
            continue;
        }
        ws->setParent(this);
        ws->setMaxAllowedIncomingMessageSize(static_cast<quint64>(cfg_.maxMessageBytes));
        ws->setMaxAllowedIncomingFrameSize(static_cast<quint64>(cfg_.maxMessageBytes));
        ws->setReadBufferSize(cfg_.maxMessageBytes * 4);
        Session s;
        s.ws = ws;
        s.ip = ip;
        s.bucket.configure(cfg_.rateBurst, cfg_.rateMsgsPerSec);
        s.lastActivityMs = nowMs();
        sessions_[ws] = s;
        ++perIp_[ip];
        connect(ws, &QWebSocket::textMessageReceived, this, [this, ws](const QString& t) { onText(ws, t); });
        connect(ws, &QWebSocket::binaryMessageReceived, this, [this, ws](const QByteArray&) {
            if (Session* s = sessionOf(ws)) violation(*s, QStringLiteral("bad_request"), {}, {});
        });
        connect(ws, &QWebSocket::pong, this, [this, ws](quint64, const QByteArray&) {
            if (Session* s = sessionOf(ws)) s->lastActivityMs = nowMs();
        });
        connect(ws, &QWebSocket::disconnected, this, [this, ws]() { onDisconnected(ws); });
    }
}

Server::Session* Server::sessionOf(QWebSocket* ws) {
    auto it = sessions_.find(ws);
    return it == sessions_.end() ? nullptr : &it->second;
}

Server::Session* Server::sessionOfAccount(const QString& acc) {
    auto it = byAccount_.find(acc);
    return it == byAccount_.end() ? nullptr : sessionOf(it->second);
}

void Server::onDisconnected(QWebSocket* ws) {
    auto it = sessions_.find(ws);
    if (it == sessions_.end()) return;
    Session& s = it->second;
    if (!s.accountId.isEmpty()) {
        auto b = byAccount_.find(s.accountId);
        if (b != byAccount_.end() && b->second == ws) {
            byAccount_.erase(b);
            cancelQueueFor(s.accountId, QStringLiteral("member_disconnected"));
            leaveParty(s);
            if (MatchRoom* r = roomOf(s.accountId)) r->setConnected(s.accountId, false);
            for (auto p = p2p_.begin(); p != p2p_.end();) {
                if (p->second.hostAccount == s.accountId) p = p2p_.erase(p);
                else ++p;
            }
            p2pPendingDropAccount(s.accountId);
        }
    }
    if (--perIp_[s.ip] <= 0) perIp_.erase(s.ip);
    sessions_.erase(it);
    presenceChanged();
    ws->deleteLater();
    maybeFinishShutdown();
}

void Server::send(QWebSocket* ws, const QJsonObject& m) {
    if (!ws) return;
    ++metrics_.messagesOut;
    ws->sendTextMessage(QString::fromUtf8(QJsonDocument(m).toJson(QJsonDocument::Compact)));
}

void Server::sendTo(const QString& acc, const QJsonObject& m) {
    auto it = byAccount_.find(acc);
    if (it != byAccount_.end()) send(it->second, m);
}

void Server::sendRawTo(const QString& acc, const QByteArray& m) {
    auto it = byAccount_.find(acc);
    if (it == byAccount_.end()) return;
    ++metrics_.messagesOut;
    it->second->sendTextMessage(QString::fromUtf8(m));
}

void Server::sendError(QWebSocket* ws, const QString& code, const QString& text, const QJsonValue& rid) {
    QJsonObject e = withRid(msg("error"), rid);
    e.insert(QStringLiteral("code"), code);
    e.insert(QStringLiteral("msg"), text.isEmpty() ? errorText(code) : text);
    send(ws, e);
}

void Server::violation(Session& s, const QString& code, const QString& text, const QJsonValue& rid) {
    ++metrics_.badMessages;
    sendError(s.ws, code, text, rid);
    if (++s.violations >= cfg_.maxViolations) {
        logWarn("session_kicked", {{QStringLiteral("ip"), s.ip}, {QStringLiteral("accountId"), s.accountId},
                                   {QStringLiteral("reason"), code}});
        s.ws->close(QWebSocketProtocol::CloseCodePolicyViolated);
    }
}

void Server::onText(QWebSocket* ws, const QString& text) {
    Session* sp = sessionOf(ws);
    if (!sp) return;
    Session& s = *sp;
    ++metrics_.messagesIn;
    const qint64 now = nowMs();
    s.lastActivityMs = now;
    if (!s.bucket.take(now)) {
        ++metrics_.rateLimited;
        violation(s, QStringLiteral("rate_limited"), {}, {});
        return;
    }
    if (text.size() > cfg_.maxMessageBytes) { violation(s, QStringLiteral("too_large"), {}, {}); return; }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) { violation(s, QStringLiteral("bad_json"), {}, {}); return; }
    const QJsonObject m = doc.object();
    const QJsonValue rid = m.value(QStringLiteral("rid"));
    if (m.size() > 16 || !validRid(rid)) { violation(s, QStringLiteral("bad_request"), {}, {}); return; }
    QString type;
    if (!readString(m, "t", &type, 32, true)) { violation(s, QStringLiteral("bad_request"), {}, rid); return; }
    if (type == QLatin1String("hello")) { handleHello(s, m, rid); return; }
    if (type == QLatin1String("ping")) { send(ws, withRid(msg("pong"), rid)); return; }
    if (s.accountId.isEmpty()) { violation(s, QStringLiteral("auth_required"), {}, rid); return; }
    dispatch(s, type, m, rid);
}

void Server::dispatch(Session& s, const QString& type, const QJsonObject& m, const QJsonValue& rid) {
    if (type == QLatin1String("input")) handleInput(s, m, rid);
    else if (type == QLatin1String("queue")) handleQueue(s, m, rid);
    else if (type == QLatin1String("queue_cancel")) handleQueueCancel(s, rid);
    else if (type.startsWith(QLatin1String("party_"))) handleParty(s, type, m, rid);
    else if (type == QLatin1String("p2p_offer") || type == QLatin1String("p2p_join")) handleP2p(s, type, m, rid);
    else if (type == QLatin1String("item_use")) handleItemUse(s, m, rid);
    else if (type == QLatin1String("shop_list") || type == QLatin1String("buy") || type == QLatin1String("equip") ||
             type == QLatin1String("profile")) handleShop(s, type, m, rid);
    else if (type == QLatin1String("forfeit") || type == QLatin1String("resume")) {
        QString matchId;
        if (!readString(m, "matchId", &matchId, 64, true)) { violation(s, QStringLiteral("bad_request"), {}, rid); return; }
        MatchRoom* r = roomOf(s.accountId);
        if (!r || r->id() != matchId) { sendError(s.ws, QStringLiteral("not_in_match"), {}, rid); return; }
        if (type == QLatin1String("forfeit")) {
            r->forfeit(s.accountId);
        } else {
            send(s.ws, r->matchFoundFor(s.accountId, true));
            QJsonObject o = withRid(msg("resumed"), rid);
            o.insert(QStringLiteral("matchId"), matchId);
            o.insert(QStringLiteral("frame"), r->frame());
            send(s.ws, o);
        }
    } else {
        violation(s, QStringLiteral("unknown_type"), {}, rid);
    }
}

// ---------------- hello / auth ----------------

void Server::handleHello(Session& s, const QJsonObject& m, const QJsonValue& rid) {
    if (!s.accountId.isEmpty() || s.authPending) { sendError(s.ws, QStringLiteral("already_authenticated"), {}, rid); return; }
    QString name, token;
    if (!readString(m, "name", &name, 256, false) || !readString(m, "token", &token, 256, false)) {
        violation(s, QStringLiteral("bad_request"), {}, rid);
        return;
    }
    for (const QChar c : token)   // bearer tokens are printable ASCII without spaces
        if (c.unicode() <= 0x20 || c.unicode() >= 0x7f) { violation(s, QStringLiteral("bad_request"), {}, rid); return; }
    if (token.isEmpty()) {   // new guest: the backend requires a name (1..24 visible characters)
        if (name.isEmpty()) name = QStringLiteral("Guest");
        auto n = normalizeDisplayName(name);
        if (!n) { sendError(s.ws, QStringLiteral("bad_name"), {}, rid); return; }
        name = *n;
    }
    s.authPending = true;
    QPointer<QWebSocket> ws(s.ws);
    const qint64 t0 = nowMs();
    auto done = [this, ws, rid, token, t0](const NestResult& r) {
        metrics_.upstreamSeconds.observe((nowMs() - t0) / 1000.0);
        Session* sp = ws ? sessionOf(ws) : nullptr;
        if (!sp) return;
        Session& s = *sp;
        s.authPending = false;
        if (!r.ok) {
            if (r.error == QLatin1String("upstream_unavailable")) ++metrics_.upstreamErrors;
            sendError(ws, r.error, {}, rid);
            return;
        }
        const QJsonObject profile = r.body.value(QStringLiteral("profile")).toObject();
        // New guest: {playerId, token, profile}; returning guest (GET /v1/profile): {profile}.
        const QString acc = token.isEmpty() ? r.body.value(QStringLiteral("playerId")).toString()
                                            : profile.value(QStringLiteral("id")).toString();
        const QString playerToken = token.isEmpty() ? r.body.value(QStringLiteral("token")).toString() : token;
        if (!isValidUuid(acc) || profile.value(QStringLiteral("id")).toString() != acc || playerToken.isEmpty()) {
            ++metrics_.upstreamErrors;
            sendError(ws, QStringLiteral("upstream_unavailable"), {}, rid);
            return;
        }
        // single active session per account: the newer connection wins
        auto old = byAccount_.find(acc);
        if (old != byAccount_.end() && old->second != ws) {
            QWebSocket* ows = old->second;
            if (Session* os = sessionOf(ows)) {
                sendError(ows, QStringLiteral("session_replaced"), {}, {});
                cancelQueueFor(acc, QStringLiteral("member_disconnected"));
                leaveParty(*os);
                os->accountId.clear();  // detach so its disconnect does not affect the account
                os->playerToken.clear();
            }
            byAccount_.erase(old);
            ows->close(QWebSocketProtocol::CloseCodeNormal);
        }
        s.accountId = acc;
        s.playerToken = playerToken;
        s.name = profile.value(QStringLiteral("name")).toString();
        byAccount_[acc] = ws;
        presenceChanged();
        QJsonObject w = withRid(msg("welcome"), rid);
        w.insert(QStringLiteral("playerId"), acc);
        w.insert(QStringLiteral("token"), playerToken);   // the client's own token; the backend never rotates it
        w.insert(QStringLiteral("tokenRotated"), false);
        w.insert(QStringLiteral("profile"), profile);
        send(ws, w);
        logInfo("session_auth", {{QStringLiteral("accountId"), acc}, {QStringLiteral("ip"), s.ip}});
        if (MatchRoom* room = roomOf(acc)) {   // reconnect inside the grace window resumes
            room->setConnected(acc, true);
            send(ws, room->matchFoundFor(acc, true));
        }
    };
    if (token.isEmpty()) nest_->createGuest(name, s.ip, done);
    else nest_->profile(token, s.ip, done);
}

// ---------------- shop / profile (forwarded) ----------------

void Server::handleShop(Session& s, const QString& type, const QJsonObject& m, const QJsonValue& rid) {
    QPointer<QWebSocket> ws(s.ws);
    const QString token = s.playerToken, ip = s.ip;
    auto onFail = [this, ws, rid](const NestResult& r) {
        if (r.error == QLatin1String("upstream_unavailable")) ++metrics_.upstreamErrors;
        if (ws) sendError(ws, r.error, {}, rid);
    };
    if (type == QLatin1String("shop_list")) {
        if (!catalogCache_.isEmpty() && nowMs() - catalogCacheMs_ < 60000) {
            send(s.ws, withRid(catalogCache_, rid));
            return;
        }
        nest_->catalog(ip, [this, ws, rid, onFail](const NestResult& r) {
            if (!r.ok) return onFail(r);
            QJsonObject c = msg("shop_catalog");
            c.insert(QStringLiteral("items"), r.body.value(QStringLiteral("items")).toArray());
            // backend rules document relayed unchanged (client hotbar uses the backend rules)
            c.insert(QStringLiteral("rules"), r.body.value(QStringLiteral("rules")).toObject());
            // virtual-currency policy (display name, grant/reward amounts) relayed unchanged; the
            // client renders it and never derives balances from it. Absent on older backends.
            const QJsonValue wp = r.body.value(QStringLiteral("walletPolicy"));
            if (wp.isObject()) c.insert(QStringLiteral("walletPolicy"), wp.toObject());
            // shop_catalog has its own 1 MiB cap (localized text); over it -> clean error, never truncated / cached
            if (QJsonDocument(withRid(c, rid)).toJson(QJsonDocument::Compact).size() > kMaxShopCatalogBytes) {
                logWarn("catalog_too_large", {{QStringLiteral("limit"), kMaxShopCatalogBytes}});
                if (ws) sendError(ws, QStringLiteral("catalog_too_large"), QStringLiteral("catalog unavailable"), rid);
                return;
            }
            QString e;
            if (auto b = parseItemRules(r.body.value(QStringLiteral("rules")).toObject(), &e)) { rules_ = *b; rulesMs_ = nowMs(); }
            catalogCache_ = c;
            catalogCacheMs_ = nowMs();
            if (ws) send(ws, withRid(c, rid));
        });
    } else if (type == QLatin1String("buy")) {
        QString sku, pid;
        qint64 qty = 1;
        if (!readString(m, "sku", &sku, 64, true) || !readString(m, "purchaseId", &pid, 128, true) ||
            !readInt(m, "qty", &qty, 1, 99, false) || !isValidSku(sku) || !isValidPurchaseId(pid)) {
            violation(s, QStringLiteral("bad_request"), {}, rid);
            return;
        }
        const QString acc = s.accountId;
        ++s.profileGen;   // balance about to change: profile reads issued before this are stale
        nest_->purchase(token, sku, static_cast<int>(qty), pid, ip, [this, ws, rid, pid, acc, onFail](const NestResult& r) {
            if (!r.ok) return onFail(r);
            QJsonObject o = withRid(msg("purchase_ok"), rid);
            o.insert(QStringLiteral("purchaseId"), pid);   // backend replays return the saved historical profile
            o.insert(QStringLiteral("profile"), r.body.value(QStringLiteral("profile")).toObject());
            if (!ws) return;
            send(ws, o);   // idempotent ack, unchanged
            // The ack's profile is the snapshot saved with that purchaseId (historical on a replay):
            // follow up with the current authoritative profile instead of trusting it as "now".
            Session* cur = sessionOf(ws);
            if (cur && cur->accountId == acc)
                requestAuthoritativeProfile(acc, QStringLiteral("purchase"), {{QStringLiteral("purchaseId"), pid}});
        });
    } else if (type == QLatin1String("equip")) {
        QString slot, sku;
        if (!readString(m, "slot", &slot, 16, true) || !readString(m, "sku", &sku, 64, true) || !isValidSku(sku)) {
            violation(s, QStringLiteral("bad_request"), {}, rid);
            return;
        }
        ++s.profileGen;   // a profile write: older background reads in flight are superseded
        nest_->equip(token, slot, sku, ip, [this, ws, rid, onFail](const NestResult& r) {
            if (!r.ok) return onFail(r);
            QJsonObject o = withRid(msg("profile"), rid);
            o.insert(QStringLiteral("profile"), r.body.value(QStringLiteral("profile")).toObject());
            if (ws) send(ws, o);
        });
    } else {  // profile
        ++s.profileGen;   // explicit read issued now: older background reads in flight are superseded
        nest_->profile(token, ip, [this, ws, rid, onFail](const NestResult& r) {
            if (!r.ok) return onFail(r);
            QJsonObject o = withRid(msg("profile"), rid);
            o.insert(QStringLiteral("profile"), r.body.value(QStringLiteral("profile")).toObject());
            if (ws) send(ws, o);
        });
    }
}

// ---------------- matchmaking / parties ----------------

void Server::bumpQueueGen(const QStringList& accounts) {
    for (const QString& a : accounts)
        if (Session* ms = sessionOfAccount(a)) { ms->queueGen = ++genCounter_; ms->queuePending = false; }
}

void Server::handleQueue(Session& s, const QJsonObject& m, const QJsonValue& rid) {
    QString mode;
    qint64 teamSize = 1;
    if (!readString(m, "mode", &mode, 16, true) || !readInt(m, "teamSize", &teamSize, 1, 5, true)) {
        violation(s, QStringLiteral("bad_request"), {}, rid);
        return;
    }
    if (!Matchmaker::validMode(mode)) { sendError(s.ws, QStringLiteral("bad_mode"), {}, rid); return; }
    if (draining_) { sendError(s.ws, QStringLiteral("shutting_down"), {}, rid); return; }
    QStringList members{s.accountId};
    QString partyCode;
    quint64 partyRev = 0;
    if (!s.partyCode.isEmpty()) {
        const Party& p = parties_[s.partyCode];
        if (p.leader != s.accountId) { sendError(s.ws, QStringLiteral("not_party_leader"), {}, rid); return; }
        members = p.members;
        partyCode = p.code;
        partyRev = p.revision;
    }
    if (members.size() > teamSize) { sendError(s.ws, QStringLiteral("party_too_large"), {}, rid); return; }
    for (const QString& a : members) {
        if (mm_.isQueued(a)) { sendError(s.ws, QStringLiteral("already_queued"), {}, rid); return; }
        if (accountMatch_.count(a)) { sendError(s.ws, a == s.accountId ? QStringLiteral("in_match") : QStringLiteral("party_busy"), {}, rid); return; }
        Session* ms = sessionOfAccount(a);
        if (!ms || ms->queuePending) { sendError(s.ws, QStringLiteral("party_busy"), {}, rid); return; }
    }
    // Ratings: backend has no ratings endpoint; matchmaking uses profile.mmr (GET /v1/profile with
    // each member's own token). Each member's request generation and the party revision are
    // captured: a queue_cancel / party change / reconnect before the replies arrive invalidates them.
    struct Pending { int left = 0; bool failed = false; QString error; std::map<QString, double> mmr; };
    auto pending = std::make_shared<Pending>();
    pending->left = static_cast<int>(members.size());
    std::map<QString, quint64> gens;
    for (const QString& a : members) {
        Session* ms = sessionOfAccount(a);
        ms->queuePending = true;
        gens[a] = ms->queueGen = ++genCounter_;   // server-wide: never reused by a new session
    }
    presenceChanged();
    QPointer<QWebSocket> ws(s.ws);
    const QString leader = s.accountId;
    auto finish = [this, ws, rid, members, mode, teamSize, leader, gens, partyCode, partyRev, pending]() {
        // stale? (cancelled, party changed, member gone/replaced, new request)
        for (const QString& a : members) {
            Session* ms = sessionOfAccount(a);
            auto g = gens.find(a);
            if (!ms || ms->queueGen != g->second) return;
        }
        if (!partyCode.isEmpty()) {
            auto p = parties_.find(partyCode);
            if (p == parties_.end() || p->second.revision != partyRev || p->second.leader != leader) return;
        }
        for (const QString& a : members) sessionOfAccount(a)->queuePending = false;
        presenceChanged();
        if (pending->failed) {
            if (pending->error == QLatin1String("upstream_unavailable")) ++metrics_.upstreamErrors;
            if (ws) sendError(ws, pending->error, {}, rid);
            return;
        }
        if (draining_) { if (ws) sendError(ws, QStringLiteral("shutting_down"), {}, rid); return; }
        MmTicket t;
        t.id = leader;
        t.mode = mode;
        t.teamSize = static_cast<int>(teamSize);
        t.enqueuedMs = nowMs();
        for (const QString& a : members) {
            if (accountMatch_.count(a) || mm_.isQueued(a)) { if (ws) sendError(ws, QStringLiteral("party_busy"), {}, rid); return; }
            t.members << a;
            t.ratings.push_back(pending->mmr[a]);
        }
        QString err;
        if (!mm_.enqueue(t, &err)) { if (ws) sendError(ws, err, {}, rid); return; }
        for (const QString& a : members) {
            QJsonObject q = msg("queued");
            if (a == leader) q = withRid(q, rid);
            q.insert(QStringLiteral("mode"), mode);
            q.insert(QStringLiteral("teamSize"), static_cast<int>(teamSize));
            q.insert(QStringLiteral("waiting"), mm_.queueSize(mode, static_cast<int>(teamSize)));
            sendTo(a, q);
        }
    };
    for (const QString& a : members) {
        Session* ms = sessionOfAccount(a);
        nest_->profile(ms->playerToken, ms->ip, [a, pending, finish](const NestResult& r) {
            if (!r.ok) {
                if (!pending->failed) { pending->failed = true; pending->error = r.error; }
            } else {
                const QJsonValue v = r.body.value(QStringLiteral("profile")).toObject().value(QStringLiteral("mmr"));
                if (!v.isDouble()) { pending->failed = true; pending->error = QStringLiteral("upstream_unavailable"); }
                else pending->mmr[a] = v.toDouble();
            }
            if (--pending->left == 0) finish();
        });
    }
}

void Server::cancelQueueFor(const QString& acc, const QString& reason) {
    const QStringList members = mm_.removeMember(acc);
    if (!members.isEmpty()) presenceChanged();
    for (const QString& a : members) {
        QJsonObject o = msg("queue_cancelled");
        o.insert(QStringLiteral("reason"), reason);
        sendTo(a, o);
    }
}

void Server::handleQueueCancel(Session& s, const QJsonValue& rid) {
    QStringList members;
    if (mm_.isQueued(s.accountId)) {
        members = mm_.removeMember(s.accountId);
    } else if (s.queuePending) {   // profile lookups still running: invalidate them
        members = s.partyCode.isEmpty() ? QStringList{s.accountId} : parties_[s.partyCode].members;
        bumpQueueGen(members);
    } else {
        sendError(s.ws, QStringLiteral("not_queued"), {}, rid);
        return;
    }
    presenceChanged();
    for (const QString& a : members) {
        QJsonObject o = msg("queue_cancelled");
        if (a == s.accountId) o = withRid(o, rid);
        o.insert(QStringLiteral("reason"), QStringLiteral("cancelled"));
        sendTo(a, o);
    }
}

void Server::broadcastParty(const Party& p) {
    QJsonArray members;
    for (const QString& a : p.members) {
        Session* ms = sessionOfAccount(a);
        members.append(QJsonObject{{QStringLiteral("playerId"), a}, {QStringLiteral("name"), ms ? ms->name : QString()},
                                   {QStringLiteral("leader"), a == p.leader}});
    }
    QJsonObject o = msg("party");
    o.insert(QStringLiteral("code"), p.code);
    o.insert(QStringLiteral("leader"), p.leader);
    o.insert(QStringLiteral("members"), members);
    for (const QString& a : p.members) sendTo(a, o);
}

void Server::leaveParty(Session& s) {
    if (s.partyCode.isEmpty()) return;
    auto it = parties_.find(s.partyCode);
    s.partyCode.clear();
    if (it == parties_.end()) return;
    Party& p = it->second;
    cancelQueueFor(s.accountId, QStringLiteral("party_changed"));
    ++p.revision;
    bumpQueueGen(p.members);   // pending queue lookups of this party are now stale
    p.members.removeAll(s.accountId);
    if (p.members.isEmpty()) { parties_.erase(it); return; }
    if (p.leader == s.accountId) p.leader = p.members.first();
    broadcastParty(p);
}

void Server::handleParty(Session& s, const QString& type, const QJsonObject& m, const QJsonValue& rid) {
    if (type == QLatin1String("party_create")) {
        if (!s.partyCode.isEmpty()) { sendError(s.ws, QStringLiteral("in_party"), {}, rid); return; }
        if (mm_.isQueued(s.accountId)) { sendError(s.ws, QStringLiteral("already_queued"), {}, rid); return; }
        QString code;
        do { code = randomCode(6); } while (parties_.count(code));
        bumpQueueGen({s.accountId});
        parties_[code] = Party{code, s.accountId, {s.accountId}, 0};
        s.partyCode = code;
        broadcastParty(parties_[code]);
    } else if (type == QLatin1String("party_join")) {
        QString code;
        if (!readString(m, "code", &code, 6, true) || !isValidCode(code.toUpper(), 6)) { violation(s, QStringLiteral("bad_request"), {}, rid); return; }
        code = code.toUpper();
        if (!s.partyCode.isEmpty()) { sendError(s.ws, QStringLiteral("in_party"), {}, rid); return; }
        if (mm_.isQueued(s.accountId)) { sendError(s.ws, QStringLiteral("already_queued"), {}, rid); return; }
        auto it = parties_.find(code);
        if (it == parties_.end()) { sendError(s.ws, QStringLiteral("party_not_found"), {}, rid); return; }
        if (it->second.members.size() >= 5) { sendError(s.ws, QStringLiteral("party_full"), {}, rid); return; }
        cancelQueueFor(it->second.leader, QStringLiteral("party_changed"));
        ++it->second.revision;
        bumpQueueGen(it->second.members);
        bumpQueueGen({s.accountId});
        it->second.members << s.accountId;
        s.partyCode = code;
        broadcastParty(it->second);
    } else if (type == QLatin1String("party_leave")) {
        if (s.partyCode.isEmpty()) { sendError(s.ws, QStringLiteral("not_in_party"), {}, rid); return; }
        leaveParty(s);
        QJsonObject o = withRid(msg("party"), rid);
        o.insert(QStringLiteral("code"), QString());
        o.insert(QStringLiteral("members"), QJsonArray());
        send(s.ws, o);
    } else {
        violation(s, QStringLiteral("unknown_type"), {}, rid);
    }
}

void Server::withRules(const QString& clientIp, std::function<void(const ItemRulesBinding*)> cb) {
    if (rules_ && nowMs() - rulesMs_ < 60000) { cb(&*rules_); return; }
    QPointer<Server> self(this);
    nest_->catalog(clientIp, [self, cb](const NestResult& r) {
        if (!self) return;
        if (!r.ok) { ++self->metrics_.upstreamErrors; cb(nullptr); return; }
        QString e;
        auto b = parseItemRules(r.body.value(QStringLiteral("rules")).toObject(), &e);
        if (!b) {
            logError("item_rules_rejected", {{QStringLiteral("error"), e}});
            cb(nullptr);
            return;
        }
        self->rules_ = *b;
        self->rulesMs_ = nowMs();
        cb(&*self->rules_);
    });
}

// Every mode allows combat items (docs/PROTOCOL.md), so a match only starts once each player's
// loadout is established from the validated backend rules + the player's current inventory
// (GET /v1/profile). If anything is missing the match is refused with a visible, retryable error;
// it is never silently started without items. Items are debited per use through
// /internal/v1/items/consume (no reservation endpoint exists yet; see NEST_CONTRACT.md proposal).
void Server::startMatch(const MmMatch& mm) {
    // reservation mode: matchId is a lowercase UUID (ONLINE_RESERVATIONS_V1 "Common rules")
    const QString matchId = newMatchReservations() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : newId("m_");
    QStringList ids;
    for (int t = 0; t < 2; ++t)
        for (const auto& tk : mm.teams[t]) ids << tk.members;
    for (const QString& a : ids) accountMatch_[a] = matchId;  // busy while the loadout is fetched
    struct Pending { int left = 0; bool failed = false; std::map<QString, QJsonObject> profiles; };
    auto pending = std::make_shared<Pending>();
    QPointer<Server> self(this);
    Session* first = sessionOfAccount(ids.value(0));
    withRules(first ? first->ip : QString(), [self, mm, matchId, ids, pending](const ItemRulesBinding* rules) {
        if (!self) return;
        if (!rules) { self->refuseStart(mm, matchId, QStringLiteral("rules_unavailable")); return; }
        const ItemRulesBinding binding = *rules;
        for (const QString& a : ids)
            if (!self->sessionOfAccount(a)) { self->refuseStart(mm, matchId, QStringLiteral("player_gone")); return; }
        pending->left = static_cast<int>(ids.size());
        for (const QString& a : ids) {
            Session* ms = self->sessionOfAccount(a);
            self->nest_->profile(ms->playerToken, ms->ip, [self, mm, matchId, a, pending, binding](const NestResult& r) {
                if (!self) return;
                if (!r.ok || r.body.value(QStringLiteral("profile")).toObject().value(QStringLiteral("id")).toString() != a)
                    pending->failed = true;
                else
                    pending->profiles[a] = r.body.value(QStringLiteral("profile")).toObject();
                if (--pending->left > 0) return;
                if (pending->failed) { self->refuseStart(mm, matchId, QStringLiteral("profile_unavailable")); return; }
                self->createRoom(mm, matchId, binding, pending->profiles);
            });
        }
    });
}

void Server::refuseStart(const MmMatch& mm, const QString& matchId, const QString& why) {
    ++metrics_.upstreamErrors;
    presenceChanged();
    logWarn("match_start_refused", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("reason"), why}});
    for (int t = 0; t < 2; ++t)
        for (const auto& tk : mm.teams[t])
            for (const QString& a : tk.members) {
                if (accountMatch_.count(a) && accountMatch_[a] == matchId) accountMatch_.erase(a);
                QJsonObject e = msg("error");
                e.insert(QStringLiteral("code"), QStringLiteral("loadout_unavailable"));
                e.insert(QStringLiteral("msg"), errorText(QStringLiteral("loadout_unavailable")));
                e.insert(QStringLiteral("retryable"), true);
                sendTo(a, e);
                QJsonObject q = msg("queue_cancelled");
                q.insert(QStringLiteral("reason"), QStringLiteral("loadout_unavailable"));
                sendTo(a, q);
            }
    maybeFinishShutdown();
}

void Server::createRoom(const MmMatch& mm, const QString& matchId, const ItemRulesBinding& rules,
                        const std::map<QString, QJsonObject>& profiles) {
    std::vector<RoomPlayer> players;
    std::vector<Loadout> lo;
    std::vector<std::map<int, QString>> slotSkus;
    for (int t = 0; t < 2; ++t) {
        int slot = 0;
        for (const auto& tk : mm.teams[t]) {
            for (int i = 0; i < tk.members.size(); ++i) {
                RoomPlayer p;
                p.accountId = tk.members[i];
                Session* ms = sessionOfAccount(p.accountId);
                p.name = ms ? ms->name : QString();
                p.team = t;
                p.slot = slot++;
                p.rating.rating = tk.ratings[static_cast<size_t>(i)];
                players.push_back(p);
                // Loadout slot = index of the SKU in the rules document; uses = owned quantity (<= 99).
                Loadout l;
                std::map<int, QString> skus;
                std::map<QString, qint64> inv;
                for (const auto& v : profiles.at(p.accountId).value(QStringLiteral("inventory")).toArray())
                    inv[v.toObject().value(QStringLiteral("sku")).toString()] = v.toObject().value(QStringLiteral("qty")).toInteger();
                for (size_t k = 0; k < rules.items.size(); ++k) {
                    const qint64 q = inv[rules.items[k].sku];
                    if (q <= 0) continue;
                    l.push_back({static_cast<int>(k), rules.items[k].itemId, static_cast<int>(std::min<qint64>(q, 99))});
                    skus[static_cast<int>(k)] = rules.items[k].sku;
                }
                lo.push_back(l);
                slotSkus.push_back(skus);
            }
        }
    }
    const quint64 seed = randomU64();
    RoomConfig rc;
    rc.reconnectGraceMs = cfg_.reconnectGraceMs;
    rc.maxFrames = static_cast<qint64>(cfg_.matchMaxSeconds) * blockclash::kTicksPerSecond;
    rc.inputWindowFrames = cfg_.inputWindowFrames;
    rc.maxInputsPerSec = cfg_.maxInputsPerSec;
    rc.maxCatchUpTicks = cfg_.maxCatchUpTicks;
    rc.strategy = strategy_;
    rc.rulesVersion = rules.coreRulesVersion;
    rc.rulesDocVersion = rules.rulesVersion;
    rc.loadouts = lo;
    rc.slotSkus = slotSkus;
    INestClient* nest = nest_;
    rc.consume = [nest](const ItemConsumeRequest& rq, NestCallback cb) { nest->consumeItem(rq, std::move(cb)); };
    {
        MatchSim probe(seed, std::vector<int>(players.size(), 0), strategy_, lo, rc.rulesVersion);
        if (!probe.valid()) {   // never start without the loadout the players own
            logError("loadout_invalid", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("error"), probe.error()}});
            refuseStart(mm, matchId, QStringLiteral("loadout_invalid"));
            return;
        }
    }
    if (newMatchReservations()) {
        const QString rerr = reservationRulesError(rules);
        if (!rerr.isEmpty()) {
            logError("reservation_rules_unsupported", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("error"), rerr}});
            refuseStart(mm, matchId, QStringLiteral("rules_unsupported"));
            return;
        }
        // Reserve every participant's allowance atomically before play; never start on a
        // failed/unknown reservation and never fall back to the legacy consume path.
        QJsonArray ps;
        for (size_t i = 0; i < players.size(); ++i) {
            QJsonArray items;
            for (const auto& e : lo[i]) {
                if (e.slot < 0 || e.slot > 7) {   // contract: slots 0..7 (rules index); larger catalogs are unsupported
                    logError("reservation_slot_out_of_range", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("slot"), e.slot}});
                    refuseStart(mm, matchId, QStringLiteral("rules_unsupported"));
                    return;
                }
                items.append(QJsonObject{{QStringLiteral("slot"), e.slot}, {QStringLiteral("sku"), slotSkus[i].at(e.slot)},
                                         {QStringLiteral("uses"), e.uses}});
            }
            ps.append(QJsonObject{{QStringLiteral("playerId"), players[i].accountId}, {QStringLiteral("team"), players[i].team},
                                  {QStringLiteral("items"), items}});
        }
        const QJsonObject body{{QStringLiteral("matchId"), matchId}, {QStringLiteral("workerId"), reservations_->workerId()},
                               {QStringLiteral("rulesVersion"), rules.rulesVersion}, {QStringLiteral("players"), ps}};
        rc.consume = nullptr;
        QPointer<ReservationManager> mgr(reservations_);
        rc.journalUse = [mgr, matchId](const QJsonObject& ev) { return mgr && mgr->appendUse(matchId, ev); };
        ++reservesInFlight_;
        QPointer<Server> self(this);
        const QString rv = rules.rulesVersion;
        reservations_->reserve(body, [self, mm, matchId, seed, players, rc, rv](bool ok, const QString& why) {
            if (!self) return;
            --self->reservesInFlight_;
            if (!ok) {
                if (why == QLatin1String("reservations_disabled") || why == QLatin1String("reservation_unavailable"))
                    logError("reservation_route_unavailable", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("why"), why},
                                                               {QStringLiteral("msg"), QStringLiteral("fail closed; no legacy downgrade")}});
                self->refuseStart(mm, matchId, QStringLiteral("reservation_") + why);
                return;
            }
            if (self->draining_) {
                self->reservations_->release(matchId, QStringLiteral("start_failed"));
                self->refuseStart(mm, matchId, QStringLiteral("shutting_down"));
                return;
            }
            self->launchRoom(mm, matchId, seed, players, rc, rv);
        });
        return;
    }
    launchRoom(mm, matchId, seed, players, rc, rules.rulesVersion);
}

void Server::launchRoom(const MmMatch& mm, const QString& matchId, quint64 seed, const std::vector<RoomPlayer>& players,
                        const RoomConfig& rc, const QString& rulesVersion) {
    auto* room = new MatchRoom(matchId, mm.mode, mm.teamSize, seed, players, rc, &metrics_,
                               [this](const QString& a, const QByteArray& b) { sendRawTo(a, b); },
                               [this](const MatchOutcome& o) { onMatchFinished(o); }, this);
    rooms_[matchId] = room;
    for (const auto& p : players) {
        accountMatch_[p.accountId] = matchId;
        if (!sessionOfAccount(p.accountId)) room->setConnected(p.accountId, false);
    }
    ++metrics_.matchesStarted;
    logInfo("match_start", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("mode"), mm.mode},
                            {QStringLiteral("teamSize"), mm.teamSize}, {QStringLiteral("avg0"), mm.teamAvg(0)},
                            {QStringLiteral("avg1"), mm.teamAvg(1)}, {QStringLiteral("rulesVersion"), rulesVersion},
                            {QStringLiteral("reserved"), newMatchReservations()}});
    for (const auto& p : players) sendTo(p.accountId, room->matchFoundFor(p.accountId, false));
    room->start();
}

// Rewards are decided by the backend only. match_end never announces coins/MMR: it carries
// settlement:"awaiting" and the backend-confirmed amounts follow in match_settled.
void Server::onMatchFinished(const MatchOutcome& o) {
    ++metrics_.matchesFinished;
    presenceChanged();
    if (onMatchFinishedForTest) onMatchFinishedForTest(o);
    QJsonArray results, settleResults;
    QStringList ids;
    for (size_t i = 0; i < o.players.size(); ++i) {
        const RoomPlayer& p = o.players[i];
        const bool won = !o.aborted && o.winnerTeam >= 0 && p.team == o.winnerTeam;
        results.append(QJsonObject{{QStringLiteral("playerId"), p.accountId}, {QStringLiteral("team"), p.team},
                                   {QStringLiteral("forfeited"), static_cast<bool>(o.forfeited[i])}});
        settleResults.append(QJsonObject{{QStringLiteral("playerId"), p.accountId}, {QStringLiteral("won"), won}});
        ids << p.accountId;
    }
    QString status = QStringLiteral("none");
    if (reservations_ && reservations_->has(o.matchId)) {
        // commit (durable outbox, byte-identical retries) or release; never legacy settle
        bool committed = false;
        if (!o.aborted && o.players.size() >= 2) {
            awaitingSettlement_[o.matchId] = ids;
            committed = reservations_->commit(o.matchId, settleResults, o.useEvents);
            if (!committed) awaitingSettlement_.erase(o.matchId);
        }
        if (committed) status = QStringLiteral("awaiting");
        else reservations_->release(o.matchId, draining_ ? QStringLiteral("shutdown") : QStringLiteral("aborted"));
    } else if (!o.aborted && o.players.size() >= 2) {   // aborted matches earn nothing and are not settled
        const QJsonObject settlement{{QStringLiteral("matchId"), o.matchId}, {QStringLiteral("results"), settleResults}};
        awaitingSettlement_[o.matchId] = ids;
        outbox_->enqueue(o.matchId, settlement);
        status = awaitingSettlement_.count(o.matchId) ? QStringLiteral("awaiting") : QStringLiteral("settled");
    }
    QJsonObject end = msg("match_end");
    end.insert(QStringLiteral("matchId"), o.matchId);
    end.insert(QStringLiteral("winnerTeam"), o.winnerTeam);
    end.insert(QStringLiteral("aborted"), o.aborted);
    end.insert(QStringLiteral("frames"), o.frames);
    end.insert(QStringLiteral("results"), results);
    end.insert(QStringLiteral("settlement"), status == QLatin1String("none") ? status : QStringLiteral("awaiting"));
    for (const auto& p : o.players) {
        sendTo(p.accountId, end);
        accountMatch_.erase(p.accountId);
    }
    auto it = rooms_.find(o.matchId);
    if (it != rooms_.end()) {
        it->second->deleteLater();
        rooms_.erase(it);
    }
    maybeFinishShutdown();
}

void Server::onSettlementRejected(const QString& id) {
    auto a = awaitingSettlement_.find(id);
    if (a == awaitingSettlement_.end()) return;
    QJsonObject m = msg("match_settled");
    m.insert(QStringLiteral("matchId"), id);
    m.insert(QStringLiteral("results"), QJsonArray());
    m.insert(QStringLiteral("rejected"), true);
    for (const QString& p : a->second) sendTo(p, m);
    awaitingSettlement_.erase(a);
}

void Server::onSettled(const QString& matchId, const QJsonObject& response) {
    QStringList ids;
    auto a = awaitingSettlement_.find(matchId);
    if (a != awaitingSettlement_.end()) { ids = a->second; awaitingSettlement_.erase(a); }
    QJsonArray results;   // relay exactly what the backend confirmed
    for (const auto& v : response.value(QStringLiteral("results")).toArray()) {
        const QJsonObject r = v.toObject();
        results.append(QJsonObject{{QStringLiteral("playerId"), r.value(QStringLiteral("playerId"))},
                                   {QStringLiteral("coins"), r.value(QStringLiteral("coins"))},
                                   {QStringLiteral("mmrDelta"), r.value(QStringLiteral("mmrDelta"))}});
        const QString pid = r.value(QStringLiteral("playerId")).toString();
        if (!ids.contains(pid)) ids << pid;
    }
    QJsonObject m = msg("match_settled");
    m.insert(QStringLiteral("matchId"), matchId);
    m.insert(QStringLiteral("results"), results);
    for (const QString& id : ids) {
        sendTo(id, m);
        requestAuthoritativeProfile(id, QStringLiteral("match_settled"), {{QStringLiteral("matchId"), matchId}});
    }
}

// After a settlement or purchase the authoritative balance changed on the backend: re-read the
// player's profile with their own token and push it. The client replaces its profile with this (it
// never adds deltas itself), so replays/duplicates cannot double-count. Latest-wins: only the
// reply of the newest read for this session is pushed.
void Server::requestAuthoritativeProfile(const QString& acc, const QString& reason, const QJsonObject& extra) {
    Session* s = sessionOfAccount(acc);
    if (!s || s->playerToken.isEmpty()) return;   // offline: the next login reads the profile
    QPointer<QWebSocket> ws(s->ws);
    const quint64 gen = ++s->profileGen;
    nest_->profile(s->playerToken, s->ip, [this, ws, acc, gen, reason, extra](const NestResult& r) {
        Session* cur = ws ? sessionOf(ws) : nullptr;
        if (!cur || cur->accountId != acc) return;   // replaced / gone meanwhile
        if (cur->profileGen != gen) return;          // superseded by a newer read/purchase/equip
        const QJsonObject profile = r.body.value(QStringLiteral("profile")).toObject();
        if (!r.ok || profile.value(QStringLiteral("id")).toString() != acc) {
            if (r.error == QLatin1String("upstream_unavailable")) ++metrics_.upstreamErrors;
            return;   // client keeps its last profile; a manual refresh still works
        }
        QJsonObject o = msg("profile");
        o.insert(QStringLiteral("profile"), profile);
        o.insert(QStringLiteral("reason"), reason);
        for (auto it = extra.begin(); it != extra.end(); ++it) o.insert(it.key(), it.value());
        send(ws, o);
    });
}

// ---------------- in-match messages ----------------

void Server::handleInput(Session& s, const QJsonObject& m, const QJsonValue& rid) {
    QString matchId;
    qint64 frame = 0, keys = 0;
    if (!readString(m, "matchId", &matchId, 64, true) || !readInt(m, "frame", &frame, 0, 1LL << 40, true) ||
        !readInt(m, "keys", &keys, 0, 0xFFFF, true)) {
        violation(s, QStringLiteral("bad_request"), {}, rid);
        return;
    }
    MatchRoom* r = roomOf(s.accountId);
    if (!r || r->id() != matchId) { sendError(s.ws, QStringLiteral("not_in_match"), {}, rid); return; }
    const auto res = r->submitInput(s.accountId, frame, keys);
    if (res == InputBuffer::Result::Accepted || res == InputBuffer::Result::AcceptedLate) return;
    const char* why = res == InputBuffer::Result::RejectFuture ? "frame too far ahead"
                    : res == InputBuffer::Result::RejectRewrite ? "frame already submitted or simulated"
                    : res == InputBuffer::Result::RejectBadKeys ? "invalid key mask" : "input rate exceeded";
    QJsonObject e = withRid(msg("error"), rid);
    e.insert(QStringLiteral("code"), QStringLiteral("input_rejected"));
    e.insert(QStringLiteral("msg"), QLatin1String(why));
    e.insert(QStringLiteral("frame"), r->frame());
    send(s.ws, e);
    if (res == InputBuffer::Result::RejectBadKeys || res == InputBuffer::Result::RejectFuture) ++s.violations;
    if (s.violations >= cfg_.maxViolations) s.ws->close(QWebSocketProtocol::CloseCodePolicyViolated);
}

void Server::handleItemUse(Session& s, const QJsonObject& m, const QJsonValue& rid) {
    QString matchId, target;
    qint64 frame = 0, slot = 0;
    if (!readString(m, "matchId", &matchId, 64, true) || !readInt(m, "frame", &frame, 0, 1LL << 40, true) ||
        !readInt(m, "slot", &slot, 0, 15, true) || !readString(m, "target", &target, 64, false)) {
        violation(s, QStringLiteral("bad_request"), {}, rid);
        return;
    }
    MatchRoom* r = roomOf(s.accountId);
    if (!r || r->id() != matchId) { sendError(s.ws, QStringLiteral("not_in_match"), {}, rid); return; }
    const QString err = r->queueItemUse(s.accountId, frame, static_cast<int>(slot), target);
    if (!err.isEmpty()) sendError(s.ws, err == QLatin1String("not_in_match") ? err : QStringLiteral("item_rejected"), err, rid);
}

// ---------------- P2P signaling ----------------

namespace {
constexpr int kP2pRegisterUncertainRetries = 2;    // 3 sends in total for timeout/transport/429/5xx
constexpr qint64 kP2pRegisterMaxDelayMs = 5000;    // Retry-After beyond this exceeds the pairing budget
}

void Server::handleP2p(Session& s, const QString& type, const QJsonObject& m, const QJsonValue& rid) {
    QString code, key;
    qint64 port = 0;
    if (!readString(m, "code", &code, 8, false) || !readInt(m, "port", &port, 0, 65535, false) ||
        !readString(m, "sessionPubKey", &key, 64, false)) {
        violation(s, QStringLiteral("bad_request"), {}, rid);
        return;
    }
    // Registration mode: the session key is bound into the backend registration (tickets check it).
    // A malformed key is a protocol violation; a missing key is an old client -> clear, non-fatal error.
    if (cfg_.p2pRegister) {
        if (key.isEmpty()) { sendError(s.ws, QStringLiteral("session_key_required"), {}, rid); return; }
        if (!isValidSessionPubKey(key)) { violation(s, QStringLiteral("bad_request"), {}, rid); return; }
    } else {
        key.clear();   // legacy signaling: ignored
    }
    code = code.toUpper();
    const QString addr = sessionOf(s.ws) ? s.ws->peerAddress().toString() : QString();
    if (type == QLatin1String("p2p_offer")) {
        if (draining_) { sendError(s.ws, QStringLiteral("shutting_down"), {}, rid); return; }
        if (!code.isEmpty() && !isValidCode(code, 6)) { violation(s, QStringLiteral("bad_request"), {}, rid); return; }
        for (auto it = p2p_.begin(); it != p2p_.end();) {  // one open offer per account
            if (it->second.hostAccount == s.accountId) it = p2p_.erase(it);
            else ++it;
        }
        if (code.isEmpty()) { do { code = randomCode(6); } while (p2p_.count(code)); }
        else if (p2p_.count(code)) { sendError(s.ws, QStringLiteral("code_in_use"), {}, rid); return; }
        P2pRoom r{code, s.accountId, addr, key, static_cast<quint16>(port), randomU64(), nowMs() + cfg_.p2pCodeTtlSec * 1000LL};
        p2p_[code] = r;
        QJsonObject o = withRid(msg("p2p_room"), rid);
        o.insert(QStringLiteral("code"), code);
        o.insert(QStringLiteral("expiresInSec"), cfg_.p2pCodeTtlSec);
        send(s.ws, o);
        return;
    }
    if (!isValidCode(code, 6)) { violation(s, QStringLiteral("bad_request"), {}, rid); return; }
    auto it = p2p_.find(code);
    if (it == p2p_.end() || it->second.expiresMs <= nowMs() || it->second.hostAccount == s.accountId ||
        !sessionOfAccount(it->second.hostAccount)) {
        sendError(s.ws, QStringLiteral("code_not_found"), {}, rid);
        return;
    }
    if (cfg_.p2pRegister && key == it->second.hostKey) { violation(s, QStringLiteral("bad_request"), {}, rid); return; }  // backend: keys distinct
    const P2pRoom r = it->second;
    p2p_.erase(it);  // single use (also while the registration is in flight)
    if (!cfg_.p2pRegister) {
        auto peer = [&](const QString& a, quint16 p, bool host, const QString& peerId, const QString& peerName) {
            QJsonObject o = msg("p2p_peer");
            o.insert(QStringLiteral("addr"), a);
            o.insert(QStringLiteral("port"), p);
            o.insert(QStringLiteral("seed"), QString::number(r.seed));
            o.insert(QStringLiteral("host"), host);
            o.insert(QStringLiteral("peerId"), peerId);
            o.insert(QStringLiteral("peerName"), peerName);
            return o;
        };
        Session* hs = sessionOfAccount(r.hostAccount);
        sendTo(r.hostAccount, peer(addr, static_cast<quint16>(port), true, s.accountId, s.name));
        send(s.ws, withRid(peer(r.hostAddr, r.hostPort, false, r.hostAccount, hs ? hs->name : QString()), rid));
        return;
    }
    Session* hs = sessionOfAccount(r.hostAccount);
    P2pPending pd;
    pd.room = r;
    pd.hostWs = hs ? hs->ws : nullptr;
    pd.guestWs = s.ws;
    pd.guestAccount = s.accountId;
    pd.guestAddr = addr;
    pd.guestKey = key;
    pd.guestPort = static_cast<quint16>(port);
    pd.guestRid = rid;
    const quint64 id = ++p2pPendingSeq_;
    p2pPending_[id] = pd;
    p2pRegisterAttempt(id, true);
}

// Registered p2pCode: a fresh 16-symbol server code ([A-Z0-9], ~80 bits), NOT the 6-char room code
// the players typed. The backend never recycles p2p codes (p2p_matches.p2p_code UNIQUE), so short
// human codes would collide forever after; the registered code is only ever sent to the two
// players in p2p_peer and used by them for POST /v1/p2p/tickets. matchId "p2p-<uuid>" cannot
// collide with ordinary (bare-UUID / "m_") match ids. A conflict still retries with new values.
void Server::p2pRegisterAttempt(quint64 pendingId, bool newCode) {
    auto it = p2pPending_.find(pendingId);
    if (it == p2pPending_.end()) return;
    P2pPending& p = it->second;
    // One registration identity per pairing: matchId/seed/keys fixed for its lifetime; only a definite
    // 409 code_conflict regenerates the code. Uncertain failures resend the byte-identical body
    // (the backend registration is idempotent for the same normalized body).
    if (p.matchId.isEmpty()) p.matchId = QStringLiteral("p2p-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (newCode || p.p2pCode.isEmpty()) {
        ++p.codeAttempts;
        p.p2pCode = randomCode(16);
        p.body = QJsonObject{
            {QStringLiteral("matchId"), p.matchId},
            {QStringLiteral("p2pCode"), p.p2pCode},
            {QStringLiteral("seed"), QString::number(p.room.seed)},
            {QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")},
            {QStringLiteral("players"), QJsonArray{
                QJsonObject{{QStringLiteral("playerId"), p.room.hostAccount.toLower()}, {QStringLiteral("sessionPubKey"), p.room.hostKey}},
                QJsonObject{{QStringLiteral("playerId"), p.guestAccount.toLower()}, {QStringLiteral("sessionPubKey"), p.guestKey}}}}};
    }
    p2pRegisterSend(pendingId);
}

void Server::p2pRegisterSend(quint64 pendingId) {
    auto it = p2pPending_.find(pendingId);
    if (it == p2pPending_.end()) return;
    P2pPending& p = it->second;
    const int sentAttempt = ++p.attempt;
    QPointer<Server> self(this);
    // Guard: (pendingId, attempt) identifies exactly this request; pendingIds are never reused, so a late
    // reply after disconnect/cancel (entry gone) or for a superseded attempt is ignored.
    nest_->p2pRegister(p.body, [self, pendingId, sentAttempt](const NestResult& res) {
        if (!self) return;
        auto pit = self->p2pPending_.find(pendingId);
        if (pit == self->p2pPending_.end() || pit->second.attempt != sentAttempt) return;
        P2pPending& pr = pit->second;
        if (!res.ok) {
            logWarn("p2p_register_failed", {{QStringLiteral("matchId"), pr.matchId}, {QStringLiteral("status"), res.httpStatus},
                                            {QStringLiteral("code"), res.upstreamCode}, {QStringLiteral("attempt"), pr.attempt}});
            const bool uncertain = res.httpStatus == 0 || res.httpStatus == 429 || res.httpStatus >= 500;
            if (uncertain && pr.uncertainRetries < kP2pRegisterUncertainRetries) {
                // bounded backoff 250/500 ms, never earlier than Retry-After; give up if that exceeds the budget
                const qint64 backoff = 250LL << pr.uncertainRetries;
                const qint64 delay = std::max<qint64>(backoff, res.retryAfterSec > 0 ? res.retryAfterSec * 1000LL : 0);
                if (delay <= kP2pRegisterMaxDelayMs) {
                    ++pr.uncertainRetries;
                    const int token = pr.attempt;
                    QTimer::singleShot(static_cast<int>(delay), self, [self, pendingId, token]() {
                        if (!self) return;
                        auto t = self->p2pPending_.find(pendingId);
                        if (t == self->p2pPending_.end() || t->second.attempt != token) return;   // cancelled meanwhile
                        self->p2pRegisterSend(pendingId);                                         // same bytes
                    });
                    return;
                }
            }
            const bool conflict = res.httpStatus == 409 && res.upstreamCode == QLatin1String("code_conflict");
            if (conflict && pr.codeAttempts < 3) { self->p2pRegisterAttempt(pendingId, true); return; }   // same matchId, fresh code
            const P2pPending p = pr;
            self->p2pPending_.erase(pit);
            self->p2pPendingFail(p, uncertain ? QStringLiteral("retryable") : QStringLiteral("rejected"));
            return;
        }
        const P2pPending p = pr;
        self->p2pPending_.erase(pit);
        Session* hs = self->sessionOf(p.hostWs);
        Session* gs = self->sessionOf(p.guestWs);
        if (!hs || hs->accountId != p.room.hostAccount || !gs || gs->accountId != p.guestAccount) {
            self->p2pPendingFail(p, QStringLiteral("peer_disconnected"));
            return;
        }
        const qint64 expiresAt = res.body.value(QStringLiteral("expiresAt")).toInteger();
        auto peer = [&](const QString& a, quint16 port, bool host, const QString& peerId, const QString& peerName) {
            QJsonObject o = msg("p2p_peer");
            o.insert(QStringLiteral("addr"), a);
            o.insert(QStringLiteral("port"), port);
            o.insert(QStringLiteral("seed"), QString::number(p.room.seed));
            o.insert(QStringLiteral("host"), host);
            o.insert(QStringLiteral("peerId"), peerId);
            o.insert(QStringLiteral("peerName"), peerName);
            o.insert(QStringLiteral("matchId"), p.matchId);
            o.insert(QStringLiteral("p2pCode"), p.p2pCode);
            o.insert(QStringLiteral("expiresAt"), static_cast<double>(expiresAt));
            return o;
        };
        logInfo("p2p_registered", {{QStringLiteral("matchId"), p.matchId}, {QStringLiteral("host"), p.room.hostAccount},
                                   {QStringLiteral("guest"), p.guestAccount}});
        self->send(p.hostWs, peer(p.guestAddr, p.guestPort, true, p.guestAccount, gs->name));
        self->send(p.guestWs, withRid(peer(p.room.hostAddr, p.room.hostPort, false, p.room.hostAccount, hs->name), p.guestRid));
    });
}

// Error to both sides: p2p_unavailable, msg = retryable (backend 5xx/429/transport: try a new room
// later) | rejected (permanent 4xx/conflicts exhausted) | peer_disconnected. No p2p_peer is sent.
void Server::p2pPendingFail(const P2pPending& p, const QString& m) {
    if (Session* hs = sessionOf(p.hostWs); hs && hs->accountId == p.room.hostAccount)
        sendError(p.hostWs, QStringLiteral("p2p_unavailable"), m, {});
    if (Session* gs = sessionOf(p.guestWs); gs && gs->accountId == p.guestAccount)
        sendError(p.guestWs, QStringLiteral("p2p_unavailable"), m, p.guestRid);
}

void Server::p2pPendingDropAccount(const QString& accountId) {
    for (auto it = p2pPending_.begin(); it != p2pPending_.end();) {
        if (it->second.room.hostAccount == accountId || it->second.guestAccount == accountId) {
            const P2pPending p = it->second;
            it = p2pPending_.erase(it);
            p2pPendingFail(p, QStringLiteral("peer_disconnected"));   // the leaver's own socket is skipped by sessionOf/accountId
        } else ++it;
    }
}

// ---------------- housekeeping / shutdown ----------------

void Server::housekeeping() {
    const qint64 now = nowMs();
    std::vector<QWebSocket*> idle;
    for (auto& kv : sessions_)
        if (now - kv.second.lastActivityMs > cfg_.idleTimeoutSec * 1000LL) idle.push_back(kv.first);
    for (QWebSocket* ws : idle) {
        sendError(ws, QStringLiteral("idle_timeout"), {}, {});
        ws->close(QWebSocketProtocol::CloseCodeGoingAway);
    }
    for (auto it = p2p_.begin(); it != p2p_.end();) {
        if (it->second.expiresMs <= now) it = p2p_.erase(it);
        else ++it;
    }
    if (!draining_)
        for (const MmMatch& m : mm_.tick(now)) { startMatch(m); presenceChanged(); }
}

void Server::beginShutdown() {
    if (draining_) return;
    draining_ = true;
    logInfo("shutdown_begin", {{QStringLiteral("activeMatches"), activeMatches()},
                               {QStringLiteral("timeoutSec"), cfg_.shutdownTimeoutSec}});
    QStringList queued;
    for (const auto& kv : sessions_)
        if (!kv.second.accountId.isEmpty() && mm_.isQueued(kv.second.accountId)) queued << kv.second.accountId;
    for (const QString& a : queued) cancelQueueFor(a, QStringLiteral("shutting_down"));
    p2p_.clear();
    shutdownTimer_ = new QTimer(this);
    shutdownTimer_->setSingleShot(true);
    connect(shutdownTimer_, &QTimer::timeout, this, [this]() {
        logWarn("shutdown_timeout", {{QStringLiteral("abortingMatches"), activeMatches()}});
        std::vector<MatchRoom*> rs;
        for (auto& kv : rooms_) rs.push_back(kv.second);
        for (MatchRoom* r : rs) r->abort();
        maybeFinishShutdown();
    });
    shutdownTimer_->start(cfg_.shutdownTimeoutSec * 1000);
    maybeFinishShutdown();
}

void Server::maybeFinishShutdown() {
    if (!draining_ || shutdownDone_ || !rooms_.empty() || reservesInFlight_ > 0) return;
    shutdownDone_ = true;
    if (shutdownTimer_) shutdownTimer_->stop();
    if (listener_) listener_->close();
    std::vector<QWebSocket*> all;
    for (auto& kv : sessions_) all.push_back(kv.first);
    for (QWebSocket* w : all) {
        sendError(w, QStringLiteral("shutting_down"), {}, {});
        w->close(QWebSocketProtocol::CloseCodeGoingAway);
    }
    if (presence_) presence_->stop(true);   // last empty snapshot, not awaited; TTL covers loss
    // give in-flight settlements a moment; anything left stays in the spool for next start
    outbox_->flushNow();
    if (reservations_) reservations_->flushNow();
    if (p2pVerifier_) p2pVerifier_->stop();
    auto* wait = new QTimer(this);
    const qint64 deadline = nowMs() + 5000;
    connect(wait, &QTimer::timeout, this, [this, wait, deadline]() {
        if ((outbox_->pending() == 0 && (!reservations_ || reservations_->pending() == 0)) || nowMs() >= deadline) {
            wait->stop();
            logInfo("shutdown_complete", {{QStringLiteral("pendingSettlements"), outbox_->pending()}});
            emit shutdownComplete();
        }
    });
    wait->start(50);
}

void Server::reloadTls(const QString& reason, std::function<void(bool, const QString&)> done) {
    if (!tlsReloader_) {
        logWarn("tls_reload_ignored", {{QStringLiteral("reason"), reason}, {QStringLiteral("msg"), QStringLiteral("TLS not enabled")}});
        if (done) done(false, QStringLiteral("tls_disabled"));
        return;
    }
    tlsReloader_->reload(reason, true, std::move(done));
}

void Server::handleOps(const OpsHttpServer::Request& rq, OpsHttpServer::Respond respond) {
    const bool read = rq.method == "GET" || rq.method == "HEAD";
    if (rq.path == "/healthz" && read) {
        if (draining_) return respond({503, "application/json", "{\"status\":\"draining\"}\n"});
        if (reservations_ && reservations_->unspooled() > 0)
            return respond({503, "application/json", "{\"status\":\"degraded\",\"reasons\":[\"reservation_spool_unwritable\"]}\n"});
        if (outbox_ && outbox_->degraded())   // results held in memory only: not durable
            return respond({503, "application/json", "{\"status\":\"degraded\",\"reasons\":[\"settlement_spool_unwritable\"]}\n"});
        // Presence over the contract capacity: the worker still serves players (stays 200 so it is
        // not pulled from rotation) but reports degraded; the backend shows it as unknown.
        if (presence_ && presence_->degraded())
            return respond({200, "application/json", "{\"status\":\"degraded\",\"reasons\":[\"presence_over_capacity\"]}\n"});
        return respond({200, "application/json", "{\"status\":\"ok\"}\n"});
    }
    if (rq.path == "/metrics" && read) return respond({200, "text/plain; version=0.0.4", metricsText()});
    if (rq.path == "/internal/v1/tls/reload") {
        if (rq.method != "POST") return respond({405, "text/plain", "method not allowed\n"});
        const QByteArray auth = rq.headers.count("authorization") ? rq.headers.at("authorization") : QByteArray();
        const QByteArray expected = "Bearer " + cfg_.nestToken.toUtf8();
        if (cfg_.nestToken.isEmpty() || !constantTimeEquals(auth, expected))
            return respond({401, "application/json", "{\"error\":\"unauthorized\"}\n"});
        if (!tlsReloader_) return respond({409, "application/json", "{\"error\":\"tls_disabled\"}\n"});
        QPointer<Server> self(this);
        reloadTls(QStringLiteral("ops"), [self, respond](bool ok, const QString& e) {
            if (!self) return;
            QJsonObject o{{QStringLiteral("ok"), ok}, {QStringLiteral("fingerprint"), self->tlsReloader_->fingerprint()},
                          {QStringLiteral("notAfter"), self->tlsReloader_->notAfter().toString(Qt::ISODate)}};
            if (!ok) o.insert(QStringLiteral("error"), e);
            respond({ok ? 200 : 422, "application/json", QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'});
        });
        return;
    }
    if (rq.path == "/internal/v1/replay/verify") {
        if (rq.method != "POST") return respond({405, "text/plain", "method not allowed\n"});
        // service-to-service auth: same bearer token the backend accepts from us
        const QByteArray auth = rq.headers.count("authorization") ? rq.headers.at("authorization") : QByteArray();
        const QByteArray expected = "Bearer " + cfg_.nestToken.toUtf8();
        if (cfg_.nestToken.isEmpty() || !constantTimeEquals(auth, expected))
            return respond({401, "application/json", "{\"error\":\"unauthorized\"}\n"});
        if (verifyInFlight_ >= 2) return respond({503, "application/json", "{\"error\":\"busy\"}\n"});
        ++verifyInFlight_;
        ++metrics_.replayVerifications;
        QPointer<Server> self(this);
        const QByteArray body = rq.body;
        QThreadPool::globalInstance()->start([self, body, respond]() {
            const ReplayCheck c = verifyReplay(body, false);
            const QByteArray out = QJsonDocument(c.toJson()).toJson(QJsonDocument::Compact) + '\n';
            const int status = c.ok ? 200 : (c.error == QLatin1String("too_large") ? 413 : 422);
            if (!self) return;
            QMetaObject::invokeMethod(self, [self, respond, status, out, c]() {
                if (!self) return;
                --self->verifyInFlight_;
                if (!c.ok) ++self->metrics_.replayRejected;
                logInfo("replay_verify", {{QStringLiteral("ok"), c.ok}, {QStringLiteral("error"), c.error},
                                          {QStringLiteral("frames"), c.frames}});
                respond({status, "application/json", out});
            }, Qt::QueuedConnection);
        });
        return;
    }
    respond({404, "text/plain", "not found\n"});
}

QByteArray Server::metricsText() const {
    QByteArray o;
    o += renderGauge("blockclash_connections", "Open WebSocket connections", sessionCount());
    o += renderGauge("blockclash_players_online", "Authenticated sessions", authedCount());
    o += renderGauge("blockclash_matches_active", "Running match rooms", activeMatches());
    o += renderGauge("blockclash_queue_players", "Players waiting in all queues", queuedPlayers());
    o += "# HELP blockclash_queue_players_by_queue Players waiting per queue\n# TYPE blockclash_queue_players_by_queue gauge\n";
    for (const auto& kv : mm_.sizes())
        o += "blockclash_queue_players_by_queue{mode=\"" + kv.first.first.toLatin1() + "\",team_size=\"" +
             QByteArray::number(kv.first.second) + "\"} " + QByteArray::number(kv.second) + '\n';
    o += renderGauge("blockclash_draining", "1 while shutting down", draining_ ? 1 : 0);
    o += renderGauge("blockclash_settlements_pending", "Match settlements waiting for the backend", outbox_ ? outbox_->pending() : 0);
    o += renderGauge("blockclash_settlements_unspooled", "Settlements held only in memory (spool write failed)", outbox_ ? outbox_->unspooled() : 0);
    o += renderCounter("blockclash_p2p_verified_total", "P2P transcripts verified and accepted", static_cast<double>(metrics_.p2pVerified));
    o += renderCounter("blockclash_p2p_rejected_total", "P2P transcripts rejected", static_cast<double>(metrics_.p2pRejected));
    o += renderGauge("blockclash_reservations_pending", "Online reservations not yet terminal (reserving/running/commit/release)", reservations_ ? reservations_->pending() : 0);
    o += renderGauge("blockclash_reservations_unspooled", "Reservation records held only in memory (spool write failed)", reservations_ ? reservations_->unspooled() : 0);
    o += renderGauge("blockclash_p2p_quarantined", "P2P verifications quarantined by the backend (lease mode stats; -1 unknown)", p2pVerifier_ ? static_cast<int>(p2pVerifier_->quarantined()) : -1);
    o += renderCounter("blockclash_p2p_unverifiable_total", "P2P transcripts left pending (worker cannot decide)", static_cast<double>(metrics_.p2pUnverifiable));
    o += renderCounter("blockclash_connections_total", "Accepted connections", static_cast<double>(metrics_.connectionsTotal));
    o += renderCounter("blockclash_connections_rejected_total", "Connections rejected by limits", static_cast<double>(metrics_.connectionsRejected));
    o += renderCounter("blockclash_messages_in_total", "Client messages received", static_cast<double>(metrics_.messagesIn));
    o += renderCounter("blockclash_messages_out_total", "Messages sent", static_cast<double>(metrics_.messagesOut));
    o += renderCounter("blockclash_rate_limited_total", "Messages dropped by rate limit", static_cast<double>(metrics_.rateLimited));
    o += renderCounter("blockclash_bad_messages_total", "Protocol violations", static_cast<double>(metrics_.badMessages));
    o += renderCounter("blockclash_matches_started_total", "Matches started", static_cast<double>(metrics_.matchesStarted));
    o += renderCounter("blockclash_matches_finished_total", "Matches finished", static_cast<double>(metrics_.matchesFinished));
    o += renderCounter("blockclash_ticks_total", "Simulation ticks", static_cast<double>(metrics_.ticks));
    if (tlsReloader_) {
        o += renderCounter("blockclash_tls_reloads_total", "TLS certificate reloads applied", static_cast<double>(tlsReloader_->reloads()));
        o += renderCounter("blockclash_tls_reload_failures_total", "TLS reloads rejected (old pair kept)", static_cast<double>(tlsReloader_->failures()));
        o += renderGauge("blockclash_tls_cert_not_after_seconds", "Active certificate expiry (unix seconds)",
                         static_cast<double>(tlsReloader_->notAfter().toSecsSinceEpoch()));
    }
    o += renderCounter("blockclash_tick_slips_total", "Ticks skipped by catch-up cap", static_cast<double>(metrics_.tickSlips));
    o += renderCounter("blockclash_inputs_late_total", "Inputs applied late", static_cast<double>(metrics_.inputsLate));
    o += renderCounter("blockclash_inputs_rejected_total", "Inputs rejected", static_cast<double>(metrics_.inputsRejected));
    o += renderCounter("blockclash_replay_verifications_total", "Replay/P2P log verifications", static_cast<double>(metrics_.replayVerifications));
    o += renderCounter("blockclash_replay_rejected_total", "Replay/P2P logs rejected as invalid or tampered", static_cast<double>(metrics_.replayRejected));
    o += renderCounter("blockclash_upstream_errors_total", "Backend errors", static_cast<double>(metrics_.upstreamErrors));
    if (presence_) {
        o += renderGauge("blockclash_presence_degraded", "1 while the presence snapshot exceeds the contract limits (not reported)", presence_->degraded() ? 1 : 0);
        o += renderCounter("blockclash_presence_oversized_total", "Presence snapshots skipped as over capacity", static_cast<double>(presence_->oversizedSkips()));
    }
    metrics_.tickSeconds.render(o, "blockclash_tick_seconds", "Simulation time per tick");
    metrics_.tickLagSeconds.render(o, "blockclash_tick_lag_seconds", "Tick start delay versus schedule");
    metrics_.upstreamSeconds.render(o, "blockclash_upstream_seconds", "Backend request latency");
    return o;
}

}  // namespace bcs
