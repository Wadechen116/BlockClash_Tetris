#pragma once
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include "NestClient.h"
#include "NetClient.h"
#include "P2PSession.h"

// Registered P2P (I-35): p2p_peer with matchId/p2pCode/expiresAt -> choose item loadout (short deadline) ->
// POST /v1/p2p/tickets -> P2PSession::setOwnTicket -> only then connect. Both hellos must carry a ticket
// (P2PSession::setRequireTickets); an empty loadout is still a ticket (items: []).
// Signaling errors session_key_required / bad_session_key / p2p_unavailable map to explicit messages.
class P2PTicketFlow : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NetClient* net READ net WRITE setNet NOTIFY wiringChanged)
    Q_PROPERTY(P2PSession* p2p READ p2p WRITE setP2p NOTIFY wiringChanged)
    Q_PROPERTY(NestClient* nest READ nest WRITE setNest NOTIFY wiringChanged)
    Q_PROPERTY(int phase READ phase NOTIFY changed)
    Q_PROPERTY(int secondsLeft READ secondsLeft NOTIFY changed)
    Q_PROPERTY(QVariantList loadout READ loadout NOTIFY changed)   // [{sku, itemId, owned, uses}]
    Q_PROPERTY(int totalUses READ totalUses NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)        // localized failure / signaling error ("" = none)
    Q_PROPERTY(QString errorCode READ errorCode NOTIFY changed)
    Q_PROPERTY(bool canRetry READ canRetry NOTIFY changed)
    Q_PROPERTY(bool canEdit READ canEdit NOTIFY changed)
public:
    enum Phase { Idle, Choosing, Requesting, Connecting, Failed };
    Q_ENUM(Phase)
    static constexpr int kChooseSecs = 20;        // loadout pick; well inside the 1800 s registration window
    static constexpr int kMarginSecs = 30;        // never start a pick that cannot finish before expiresAt
    static constexpr int kConnectRetryMs = 60000; // joiner waits this long for the host's ticket + listen

    explicit P2PTicketFlow(QObject* parent = nullptr);
    NetClient* net() const { return net_; }
    P2PSession* p2p() const { return p2p_; }
    NestClient* nest() const { return nest_; }
    void setNet(NetClient* n);
    void setP2p(P2PSession* p);
    void setNest(NestClient* n);
    int phase() const { return phase_; }
    int secondsLeft() const;
    QVariantList loadout() const { return loadout_; }
    int totalUses() const;
    QString message() const;
    QString errorCode() const { return code_; }
    bool canRetry() const { return phase_ == Failed && retryable_ && (previewRetry_ || (nest_ && nest_->ticketRetryable())) && !expired(); }
    bool canEdit() const { return phase_ == Choosing || (phase_ == Failed && code_ == QLatin1String("insufficient_items") && !expired()); }

    Q_INVOKABLE void setUses(const QString& sku, int uses);
    Q_INVOKABLE void clearLoadout();
    Q_INVOKABLE void confirm();
    Q_INVOKABLE void retry();
    Q_INVOKABLE void cancel();

    // pure helpers (tested)
    static QVariantList buildLoadout(const QVariantList& inventory, const QVariantMap& lastUses);   // ids 1..3, clipped to owned
    static QVariantList ticketItems(const QVariantList& loadout);   // [{slot, sku, uses}] for uses > 0, slots 0..n-1
    static QString signalErrorText(const QString& code, const QString& msg);   // "" = not a P2P signaling error
    void setClockForTest(qint64 secs) { testNow_ = secs; }
    // --p2pflow=choose|failed screenshot hook only (sample inventory, never touches network or P2PSession)
    Q_INVOKABLE void previewForScreenshot(const QString& which);
signals:
    void wiringChanged();
    void changed();
private:
    void onPeer(const QString& addr, int port, const QString& seed, bool host, const QString& peerId);
    void onTicket();
    void onTicketFailed(const QString& code, bool retryable);
    void onNetError(const QString& code, const QString& msg);
    void fail(const QString& code, bool retryable);
    void setPhase(Phase p) { phase_ = p; emit changed(); }
    qint64 now() const;
    bool expired() const { return expiresAt_ > 0 && now() >= expiresAt_ - 5; }
    QPointer<NetClient> net_;
    QPointer<P2PSession> p2p_;
    QPointer<NestClient> nest_;
    Phase phase_ = Idle;
    QVariantList loadout_;
    QString code_, rawMsg_;
    bool retryable_ = false, previewRetry_ = false;
    qint64 deadline_ = 0, expiresAt_ = 0, testNow_ = 0;
    QTimer tick_;
    struct Peer { QString addr; int port = 0; QString seed; bool host = false; QString peerId; } peer_;
};
