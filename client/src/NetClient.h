#pragma once
#include "CatalogText.h"
#include <functional>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QWebSocket>
#include <QtQml/qqmlregistration.h>
#include <blockclash/Protocol.h>

// WebSocket client for the BlockClash server (docs/PROTOCOL.md).
// - TLS only (wss://). Plain ws:// is accepted only in dev mode (--dev or BLOCKCLASH_DEV=1).
// - Auto-reconnects with backoff while `wanted`, re-sends hello with the persisted token
//   (QSettings, keyed per server URL), replays unconfirmed purchases (idempotent purchaseId).
// - Match resume: if the socket drops mid-match it retries every 0.5 s and sends `resume` after
//   welcome; if not resumed within kResumeWindowMs the match is reported lost.
// - Client-side rate limits: inputs are sent only on change (+ keepalive), other requests go
//   through a token bucket, buy/queue/equip are debounced.
// - Malformed / unexpected messages are counted and ignored (strict parsers in bc_protocol).
class NetClient : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString serverUrl READ serverUrl WRITE setServerUrl NOTIFY serverUrlChanged)
    Q_PROPERTY(QString playerName READ playerName WRITE setPlayerName NOTIFY playerNameChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(bool loggedIn READ loggedIn NOTIFY stateChanged)
    Q_PROPERTY(QString status READ status NOTIFY stateChanged)
    Q_PROPERTY(QString playerId READ playerId NOTIFY profileChanged)
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY profileChanged)
    Q_PROPERTY(QVariantList catalog READ catalog NOTIFY catalogChanged)
    Q_PROPERTY(QVariantList catalogRules READ catalogRules NOTIFY catalogChanged)
    Q_PROPERTY(QString rulesVersion READ rulesVersion NOTIFY catalogChanged)
    // Backend wallet metadata relayed in shop_catalog.walletPolicy. Empty map / known=false when absent,
    // malformed, or not connected: UI must not invent reward numbers then.
    Q_PROPERTY(QVariantMap walletPolicy READ walletPolicy NOTIFY walletPolicyChanged)
    Q_PROPERTY(bool walletPolicyKnown READ walletPolicyKnown NOTIFY walletPolicyChanged)
    Q_PROPERTY(QString currencyName READ currencyName NOTIFY walletPolicyChanged)
    Q_PROPERTY(QString walletInfoText READ walletInfoText NOTIFY walletPolicyChanged)   // how-to-earn line, from metadata only
    Q_PROPERTY(QString lastCancelReason READ lastCancelReason NOTIFY queueChanged)
    Q_PROPERTY(bool queued READ queued NOTIFY queueChanged)
    Q_PROPERTY(int queueTeamSize READ queueTeamSize NOTIFY queueChanged)
    Q_PROPERTY(int queueWaiting READ queueWaiting NOTIFY queueChanged)
    Q_PROPERTY(QString partyCode READ partyCode NOTIFY partyChanged)
    Q_PROPERTY(QStringList partyMembers READ partyMembers NOTIFY partyChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY errorOccurred)
    Q_PROPERTY(int pendingPurchases READ pendingPurchases NOTIFY purchasesChanged)
    Q_PROPERTY(bool devMode READ devMode CONSTANT)
    Q_PROPERTY(bool catalogLoading READ catalogLoading NOTIFY catalogChanged)
    Q_PROPERTY(QStringList pendingSkus READ pendingSkus NOTIFY purchasesChanged)
    Q_PROPERTY(bool resuming READ resuming NOTIFY resumingChanged)
    // Backend P2P registration from the last p2p_peer (empty on legacy servers): p2pCode is the
    // registration code for POST /v1/p2p/tickets (NOT the typed room code), matchId the backend match.
    Q_PROPERTY(QString p2pMatchId READ p2pMatchId NOTIFY p2pRegistrationChanged)
    Q_PROPERTY(QString p2pCode READ p2pCode NOTIFY p2pRegistrationChanged)
public:
    static constexpr int kResumeWindowMs = 15000;
    static constexpr int kKeepaliveFrames = 30;     // resend held keys at least every 0.5 s
    static constexpr int kBucketSize = 20;          // non-input requests: burst
    static constexpr int kBucketPerSec = 10;        //   and sustained rate
    explicit NetClient(QObject* parent = nullptr);
    ~NetClient() override;

    QString serverUrl() const { return url_; }
    void setServerUrl(const QString& u);
    QString playerName() const { return name_; }
    void setPlayerName(const QString& n);
    bool connected() const { return sock_.state() == QAbstractSocket::ConnectedState; }
    bool loggedIn() const { return loggedIn_; }
    QString status() const { return status_; }
    QString playerId() const { return playerId_; }
    QVariantMap profile() const { return profile_; }
    QVariantList catalog() const { return catalog_; }
    QVariantList catalogRules() const { return catalogRules_; }
    QVariantMap walletPolicy() const { return walletPolicy_; }
    bool walletPolicyKnown() const { return !walletPolicy_.isEmpty(); }
    QString currencyName() const;
    QString walletInfoText() const;
    // Validates {currency:"coins", displayName, initialGrant, matchRewards{win,other}, realMoneyEnabled, offlineRewards};
    // returns an empty map if invalid.
    static QVariantMap parseWalletPolicy(const QJsonValue& v);
    static QString insufficientFundsMessage(qint64 need, qint64 have, const QString& currency);
    QString rulesVersion() const { return rulesVersion_; }
    QString lastCancelReason() const { return lastCancelReason_; }
    bool queued() const { return queued_; }
    int queueTeamSize() const { return queueTeamSize_; }
    int queueWaiting() const { return queueWaiting_; }
    QString partyCode() const { return partyCode_; }
    QStringList partyMembers() const { return partyMembers_; }
    QString lastError() const { return lastError_; }
    int pendingPurchases() const { return int(pendingBuys_.size()); }
    bool devMode() const { return dev_; }
    bool catalogLoading() const { return catalogLoading_; }
    QStringList pendingSkus() const;
    bool resuming() const { return resumeClock_.isValid(); }
    static QString origin(const QString& url);   // normalized scheme://host:port
    QString identity() const;
    static bool urlAllowed(const QString& url, bool dev, QString* why = nullptr);

    Q_INVOKABLE void connectToServer();
    Q_INVOKABLE void disconnectFromServer();
    Q_INVOKABLE void forgetToken();
    Q_INVOKABLE void requestShop();
    Q_INVOKABLE QString buy(const QString& sku, int qty = 1);   // returns purchaseId
    Q_INVOKABLE void equip(const QString& slot, const QString& sku);
    Q_INVOKABLE void joinQueue(int teamSize, bool ranked = false);
    Q_INVOKABLE void cancelQueue();
    Q_INVOKABLE void requeue();   // retry after loadout_unavailable with the same settings
    Q_INVOKABLE void createParty();
    Q_INVOKABLE void joinParty(const QString& code);
    Q_INVOKABLE void leaveParty();
    // sessionPubKey = P2PSession::sessionPublicKey (canonical base64url raw32); sent so the server can
    // register it with the backend. An invalid non-empty key is not sent (error instead).
    Q_INVOKABLE void p2pOffer(const QString& code = {}, const QString& sessionPubKey = {});
    Q_INVOKABLE void p2pJoin(const QString& code, const QString& sessionPubKey = {});
    QString p2pMatchId() const { return p2pMatchId_; }
    QString p2pCode() const { return p2pCode_; }
    qint64 p2pExpiresAt() const { return p2pExpiresAt_; }
    Q_INVOKABLE bool owns(const QString& sku) const;

    void sendInput(const QString& matchId, qint64 frame, quint16 keys);
    void sendForfeit(const QString& matchId);
    bool useItem(const QString& matchId, qint64 frame, int slot, const QString& target);
    bool send(const QJsonObject& m);          // rate-limited (token bucket)
    void endMatch() { inMatch_ = false; currentMatch_.clear(); stopResume(); }
    int badMessages() const { return bad_; }
    QString storedToken() const;   // for the Nest REST API (Bearer)

    // test hook: feed a raw server text message as if received
    Q_INVOKABLE void injectMessage(const QString& text) { onText(text); }

protected:
    bool eventFilter(QObject* o, QEvent* e) override;
signals:
    void sessionReplaced();
    void itemRejected(const QString& reason);
    void serverUrlChanged();
    void playerNameChanged();
    void stateChanged();
    void profileChanged();
    void catalogChanged();
    void walletPolicyChanged();
    void queueChanged();
    void partyChanged();
    void purchasesChanged();
    void errorOccurred(const QString& code, const QString& message);
    void purchaseSucceeded(const QString& purchaseId);
    void purchaseFailed(const QString& sku, const QString& message);
    void matchFound(const blockclash::proto::MatchFound& match);
    void snapReceived(const blockclash::proto::Snap& snap);
    void garbageReceived(const blockclash::proto::GarbageMsg& g);
    void effectReceived(const blockclash::proto::EffectMsg& e);
    void matchEnded(const blockclash::proto::MatchEnd& end);
    void matchSettled(const blockclash::proto::MatchSettled& settled);
    void loadoutUnavailable(const QString& msg);
    void p2pRoom(const QString& code);
    void p2pRegistrationChanged();
    void p2pPeer(const QString& addr, int port, const QString& seed, bool host, const QString& peerId, const QString& peerName);
    void disconnectedDuringMatch();   // resume window expired
    void matchConnectionLost();       // resume attempt started
    void matchResumed(qint64 serverFrame);
    void resumingChanged();
    void rateLimited();

private:
    void onText(const QString& text);
    void onConnected();
    void onDisconnected();
    void setStatus(const QString& s);
    void setStatus(std::function<QString()> f);
    std::function<QString()> statusFn_;
    void applyProfile(const blockclash::proto::Profile& p);
    void scheduleReconnect();
    QString tokenKey() const;
    void fail(const QString& code, const QString& msg);
    bool sendRaw(const QJsonObject& m);
    bool debounce(const QString& key, int ms);
    void stopResume();

    QWebSocket sock_;
    QTimer reconnect_;
    int backoffMs_ = 1000;
    bool wanted_ = false, loggedIn_ = false, queued_ = false, inMatch_ = false;
    QString url_, name_, status_, playerId_, partyCode_, lastError_;
    QStringList partyMembers_;
    QVariantMap profile_;
    QVariantList catalog_;
    QList<CatalogText::Table> catalogText_;   // validated items[].localized, parallel to catalog_
    void relocalizeCatalog();
    void loadMockShop(const QString& file);   // dev-only --mockshop
    bool mockShop_ = false;
    QVariantList catalogRules_;
    QVariantMap walletPolicy_;
    void setWalletPolicy(const QVariantMap& p) { if (p != walletPolicy_) { walletPolicy_ = p; emit walletPolicyChanged(); } }
    QString settleMatch_, lastCancelReason_;
    bool lastRanked_ = false;
    QString rulesVersion_;
    int queueTeamSize_ = 1, queueWaiting_ = 0, bad_ = 0;
    QHash<QString, std::pair<QString, QJsonObject>> pendingBuys_;   // purchaseId -> (origin|playerId, buy msg) until purchase_ok/error
    QString currentMatch_;
    QString p2pMatchId_, p2pCode_;
    qint64 p2pExpiresAt_ = 0;
    bool dev_ = false, catalogLoading_ = false;
    QElapsedTimer resumeClock_;
    QTimer resumeTimer_;
    QTimer pingTimer_;   // PROTOCOL: ping every 15 s (server idle timeout 60 s)
public:
    static constexpr int kPingIntervalMs = 15000;
private:
    qint64 lastInputFrame_ = -1000; quint16 lastKeys_ = 0;
    double bucket_ = kBucketSize; QElapsedTimer bucketClock_;
    QHash<QString, qint64> lastAction_; QElapsedTimer actionClock_;
};
