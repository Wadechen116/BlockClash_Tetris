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
    // items: [{slot, sku, uses}] loadout to reserve; requestId is generated per request (idempotency key)
    Q_INVOKABLE void requestTicket(const QString& p2pCode, const QVariantList& items = {});
    Q_INVOKABLE void settle(const QJsonObject& payload);
    static bool urlAllowed(const QString& url, bool dev);
signals:
    void changed();
    void ticketReceived();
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
    bool busy_ = false;
};
