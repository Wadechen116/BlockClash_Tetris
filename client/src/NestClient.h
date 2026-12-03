#pragma once
#include <functional>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include "NetClient.h"
#include "P2PSession.h"

// REST client for the Nest backend: P2P item tickets and match settlement.
// Base URL comes from QSettings "net/nestUrl" (must be https://, or http://localhost in dev mode).
// Until the backend exists every call reports a real error; success is never faked.
class NestClient : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString baseUrl READ baseUrl WRITE setBaseUrl NOTIFY changed)
    Q_PROPERTY(NetClient* net MEMBER net_ NOTIFY changed)
    Q_PROPERTY(P2PSession* p2p MEMBER p2p_ NOTIFY changed)
    Q_PROPERTY(QString ticketState READ ticketState NOTIFY changed)
    Q_PROPERTY(QString settleState READ settleState NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    // backend-confirmed settlement only: settled==true after state "settled"; coins = credited amount for us
    Q_PROPERTY(bool settled READ settled NOTIFY changed)
    Q_PROPERTY(int creditedCoins READ creditedCoins NOTIFY changed)
public:
    explicit NestClient(QObject* parent = nullptr);
    QString baseUrl() const { return base_; }
    void setBaseUrl(const QString& u);
    QString ticketState() const { return ticketState_; }
    QString settleState() const { return settleState_; }
    bool busy() const { return busy_; }
    bool settled() const { return settled_; }
    int creditedCoins() const { return coins_; }
    // items: [{slot, sku, uses}] loadout to reserve; requestId is generated per request (idempotency key).
    // p2pCode empty -> net.p2pCode (registration code from p2p_peer).
    Q_INVOKABLE void requestTicket(const QString& p2pCode, const QVariantList& items = {});
    // Re-send the last ticket request byte-identically (same requestId): the backend returns the stored
    // response if the first attempt was committed, so an unknown outcome never debits twice.
    Q_INVOKABLE bool retryTicket();
    // Abort the in-flight ticket request and forget its body (cancel / new pairing): a late reply is dropped.
    Q_INVOKABLE void cancelTicket();
    Q_PROPERTY(QString ticketError READ ticketError NOTIFY changed)       // last failure code ("" = none)
    Q_PROPERTY(bool ticketRetryable READ ticketRetryable NOTIFY changed)
    QString ticketError() const { return ticketErr_; }
    bool ticketRetryable() const { return ticketRetry_; }
    // Failure classification of POST /v1/p2p/tickets (pure; tested). httpStatus 0 = no HTTP response.
    // code: retryable_network | insufficient_items | expired | session_key_mismatch | ticket_conflict |
    //       unsupported_item | ticket_invalid | rejected.
    struct TicketFailure { QString code; bool retryable = false; };
    static TicketFailure classifyTicketFailure(int httpStatus, bool transportError, const QByteArray& body);
    static QString ticketFailureText(const QString& code);
    Q_INVOKABLE void settle(const QJsonObject& payload);
    static bool urlAllowed(const QString& url, bool dev);
    // test-only (C++ only, opt-in live E2E): bearer + authenticated player id used when no NetClient is wired.
    // Production always wires `net` (QML) and never calls this; with `net` set it is ignored.
    void setAuthForTest(const QString& bearer, const QString& playerId) { testBearer_ = bearer; testPlayerId_ = playerId; }
signals:
    void changed();
    void ticketReceived();
    void ticketFailed(const QString& code, bool retryable);
protected:
    bool eventFilter(QObject* o, QEvent* e) override;
private:
    using TrFn = std::function<QString()>;
    void setTicket(TrFn f) { ticketFn_ = std::move(f); ticketState_ = ticketFn_(); }
    void setSettleText(TrFn f) { settleFn_ = std::move(f); settleState_ = settleFn_(); }
    TrFn ticketFn_, settleFn_;
    QNetworkReply* post(const QString& path, const QJsonObject& body);
    QNetworkReply* get(const QString& path);
    void applyMatchState(const QJsonObject& o);
    void pollMatch();
    QTimer poll_;
    QString matchId_;
    int polls_ = 0, coins_ = 0;
    bool settled_ = false;
    QNetworkAccessManager nam_;
    QPointer<NetClient> net_;
    QPointer<P2PSession> p2p_;
    QString base_, ticketState_, settleState_;
    QString testBearer_, testPlayerId_;   // setAuthForTest only
    QByteArray bearer() const { return net_ ? net_->storedToken().toUtf8() : testBearer_.toUtf8(); }
    QString authPlayerId() const { return net_ ? net_->playerId() : testPlayerId_; }
    bool busy_ = false;
    QJsonObject lastTicketBody_;
    quint64 ticketGen_ = 0;                 // bumped on every send/cancel; stale replies are dropped
    QPointer<QNetworkReply> ticketReply_;   // for retryTicket (same requestId)
    QString ticketErr_; bool ticketRetry_ = false;
    void sendTicket(const QJsonObject& body);
    void ticketFail(const QString& code, bool retryable);
};
