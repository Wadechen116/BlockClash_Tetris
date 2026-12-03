// Edge gateway + authoritative match worker. One WebSocket endpoint (/ws) for clients:
// account/shop messages are forwarded to the business backend (INestClient); matchmaking,
// parties, match rooms, P2P signaling, rate limits, idle timeout, reconnect and graceful
// shutdown are handled here.
#pragma once
#include "Config.h"
#include "ItemRulesDoc.h"
#include "P2pVerifier.h"
#include "Matchmaker.h"
#include "MatchRoom.h"
#include "Metrics.h"
#include "OpsHttp.h"
#include "NestClient.h"
#include "Outbox.h"
#include "Presence.h"
#include "Reservations.h"
#include "RateLimiter.h"
#include <QHostAddress>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSslConfiguration>
#include <map>
#include <optional>
#include <functional>
#include <memory>
#include <unordered_map>

class QWebSocket;
class QWebSocketServer;
class QTcpServer;
class QTimer;

namespace bcs {

class TlsReloader;

bool constantTimeEquals(const QByteArray& a, const QByteArray& b);

class Server : public QObject {
    Q_OBJECT
public:
    // nest: borrowed, must outlive the server.
    Server(const Config& cfg, INestClient* nest, QObject* parent = nullptr);
    ~Server() override;

    bool start(QString* err);              // binds game port (+ ops port when opsPort != 0)
    quint16 port() const;
    quint16 opsPort() const;
    void beginShutdown();                  // stop new matches; finish running ones (timeout)
    bool draining() const { return draining_; }

    // introspection (ops, tests)
    int sessionCount() const { return static_cast<int>(sessions_.size()); }
    int authedCount() const { return static_cast<int>(byAccount_.size()); }
    int activeMatches() const { return static_cast<int>(rooms_.size()); }
    int queuedPlayers() const { return mm_.totalWaiting(); }
    QByteArray metricsText() const;
    const Metrics& metrics() const { return metrics_; }
    SettlementOutbox* outbox() const { return outbox_; }
    P2pVerifier* p2pVerifier() const { return p2pVerifier_; }
    ReservationManager* reservations() const { return reservations_; }
    bool newMatchReservations() const { return cfg_.itemReservations && reservations_; }   // null unless item-reservations
    PresenceReporter* presence() const { return presence_; }
    TlsReloader* tlsReloader() const { return tlsReloader_; }
    // Forced TLS reload (SIGHUP / ops). done(ok, error) may be empty. No-op error without TLS.
    void reloadTls(const QString& reason, std::function<void(bool, const QString&)> done = {});
    void requestAuthoritativeProfileForTest(const QString& acc, const QString& reason, const QJsonObject& extra) {
        requestAuthoritativeProfile(acc, reason, extra);
    }
    // Current presence snapshot: authenticated sessions that own their account right now
    // (replaced/unauthenticated sockets and disconnected-grace players excluded).
    PresenceSnapshot presenceSnapshot() const;
    Matchmaker& matchmaker() { return mm_; }
    MatchRoom* roomOf(const QString& accountId) const;
    // Test hook: called for every finished match before settlement.
    std::function<void(const MatchOutcome&)> onMatchFinishedForTest;

signals:
    void shutdownComplete();

private:
    struct Session {
        QWebSocket* ws = nullptr;
        QString ip;
        QString accountId, name;
        QString playerToken;            // backend player bearer token: memory only, never logged
        bool authPending = false, queuePending = false;
        quint64 queueGen = 0;           // bumped by queue_cancel / party changes: stale callbacks drop
        TokenBucket bucket;
        qint64 lastActivityMs = 0;
        int violations = 0;
        QString partyCode;
        quint64 profileGen = 0;         // bumped by every profile read/write: older background profile replies drop
    };
    struct Party { QString code, leader; QStringList members; quint64 revision = 0; };
    struct P2pRoom { QString code, hostAccount, hostAddr, hostKey; quint16 hostPort = 0; quint64 seed = 0; qint64 expiresMs = 0; };
    // A joined pair whose backend registration is in flight (Config::p2pRegister). Keyed by a local
    // id; p2p_peer is sent only after the backend accepted the registration.
    struct P2pPending {
        P2pRoom room;
        QWebSocket* hostWs = nullptr; QWebSocket* guestWs = nullptr;
        QString guestAccount, guestAddr, guestKey;
        quint16 guestPort = 0;
        QJsonValue guestRid;
        QString matchId, p2pCode;
        QJsonObject body;          // exact registration body; uncertain failures resend it unchanged
        int attempt = 0;           // request token (every send), guards late replies/timers
        int codeAttempts = 0, uncertainRetries = 0;
    };
    void p2pRegisterAttempt(quint64 pendingId, bool newCode);
    void p2pRegisterSend(quint64 pendingId);
    void p2pPendingFail(const P2pPending& p, const QString& msg);
    void p2pPendingDropAccount(const QString& accountId);

    void onNewConnection();
    void onText(QWebSocket* ws, const QString& text);
    void onDisconnected(QWebSocket* ws);
    void housekeeping();
    void dispatch(Session& s, const QString& type, const QJsonObject& m, const QJsonValue& rid);

    void handleHello(Session& s, const QJsonObject& m, const QJsonValue& rid);
    void handleQueue(Session& s, const QJsonObject& m, const QJsonValue& rid);
    void handleQueueCancel(Session& s, const QJsonValue& rid);
    void handleParty(Session& s, const QString& type, const QJsonObject& m, const QJsonValue& rid);
    void handleInput(Session& s, const QJsonObject& m, const QJsonValue& rid);
    void handleItemUse(Session& s, const QJsonObject& m, const QJsonValue& rid);
    void handleP2p(Session& s, const QString& type, const QJsonObject& m, const QJsonValue& rid);
    void handleShop(Session& s, const QString& type, const QJsonObject& m, const QJsonValue& rid);

    void send(QWebSocket* ws, const QJsonObject& m);
    void sendTo(const QString& accountId, const QJsonObject& m);
    void sendRawTo(const QString& accountId, const QByteArray& m);
    void sendError(QWebSocket* ws, const QString& code, const QString& msg, const QJsonValue& rid);
    void violation(Session& s, const QString& code, const QString& msg, const QJsonValue& rid);
    Session* sessionOf(QWebSocket* ws);
    Session* sessionOfAccount(const QString& acc);

    void cancelQueueFor(const QString& accountId, const QString& reason);
    void leaveParty(Session& s);
    void broadcastParty(const Party& p);
    void startMatch(const MmMatch& m);
    void refuseStart(const MmMatch& m, const QString& matchId, const QString& why);
    void createRoom(const MmMatch& m, const QString& matchId, const ItemRulesBinding& rules,
                    const std::map<QString, QJsonObject>& profiles);
    void launchRoom(const MmMatch& m, const QString& matchId, quint64 seed, const std::vector<RoomPlayer>& players,
                    const RoomConfig& rc, const QString& rulesVersion);
    void onSettlementRejected(const QString& matchId);
    void withRules(const QString& clientIp, std::function<void(const ItemRulesBinding*)> cb);
    void bumpQueueGen(const QStringList& accounts);
    void onSettled(const QString& matchId, const QJsonObject& response);
    void onMatchFinished(const MatchOutcome& o);
    void maybeFinishShutdown();
    void handleOps(const OpsHttpServer::Request& rq, OpsHttpServer::Respond respond);

    Config cfg_;
    INestClient* nest_;
    QWebSocketServer* ws_ = nullptr;
    QTcpServer* listener_ = nullptr;
    OpsHttpServer* ops_ = nullptr;
    SettlementOutbox* outbox_ = nullptr;
    QTimer* house_ = nullptr;
    QTimer* shutdownTimer_ = nullptr;
    std::unordered_map<QWebSocket*, Session> sessions_;
    std::map<QString, QWebSocket*> byAccount_;
    std::map<QString, int> perIp_;
    std::map<QString, Party> parties_;
    std::map<QString, P2pRoom> p2p_;
    std::map<quint64, P2pPending> p2pPending_;
    quint64 p2pPendingSeq_ = 0;
    std::map<QString, MatchRoom*> rooms_;          // matchId -> room
    std::map<QString, QString> accountMatch_;       // accountId -> matchId (also while reserving)
    std::map<QString, QStringList> awaitingSettlement_;   // matchId -> players to notify on match_settled
    std::optional<ItemRulesBinding> rules_;          // last validated backend rules document
    qint64 rulesMs_ = 0;
    P2pVerifier* p2pVerifier_ = nullptr;
    ReservationManager* reservations_ = nullptr;
    int reservesInFlight_ = 0;
    PresenceReporter* presence_ = nullptr;
    TlsReloader* tlsReloader_ = nullptr;
    void presenceChanged() { if (presence_) presence_->markDirty(); }
    // Re-reads the authoritative profile with the player's own token and pushes it as
    // {t:"profile", reason, ...extra}. Latest-wins per session (profileGen): a reply superseded by
    // a newer read/purchase/equip is dropped, so an older snapshot never overwrites a newer one.
    void requestAuthoritativeProfile(const QString& accountId, const QString& reason, const QJsonObject& extra);
    Matchmaker mm_;
    GarbageStrategy strategy_ = GarbageStrategy::Rotate;
    Metrics metrics_;
    QJsonObject catalogCache_;
    qint64 catalogCacheMs_ = 0;
    bool draining_ = false, shutdownDone_ = false;
    int verifyInFlight_ = 0;
    quint64 genCounter_ = 0;
};

}  // namespace bcs
