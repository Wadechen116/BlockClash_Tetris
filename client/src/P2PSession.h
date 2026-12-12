#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include <memory>
#include <blockclash/Protocol.h>
#include "P2PCrypto.h"

// Direct 1v1 transport (docs/PROTOCOL.md "P2P 1v1" + "P2P 道具合法性").
// Handshake: both peers send a plaintext p2p_hello {version, name, kx, spk, das, arr, seed(host), ticket?};
// keys are derived with X25519 (host = server role); every later frame is ChaCha20-Poly1305 sealed with
// strict counters. Each side then sends p2p_auth {sig}: an Ed25519 signature by its ephemeral session key
// over "BlockClash-P2P-v1" || host hello bytes || join hello bytes. Items are enabled only when BOTH hellos
// carry server-signed tickets that verify; a peer ticket that fails verification aborts the connection.
// Lockstep input buffer (p2p_input with optional item), desync detection (p2p_hash). Slot 0 = host.
class P2PSession : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString peerName READ peerName NOTIFY stateChanged)
    Q_PROPERTY(bool isHost READ isHost NOTIFY stateChanged)
    Q_PROPERTY(int listenPort READ listenPort NOTIFY stateChanged)
    Q_PROPERTY(QStringList localAddresses READ localAddresses CONSTANT)
    Q_PROPERTY(QString localName READ localName WRITE setLocalName NOTIFY localNameChanged)
    Q_PROPERTY(bool itemsEnabled READ itemsEnabled NOTIFY stateChanged)
    Q_PROPERTY(bool hasTicket READ hasTicket NOTIFY ticketChanged)
    Q_PROPERTY(QString ticketStatus READ ticketStatus NOTIFY ticketChanged)
    Q_PROPERTY(QString sessionPublicKey READ sessionPublicKeyB64 NOTIFY ticketChanged)
    Q_PROPERTY(bool trustedIssuerConfigured READ trustedIssuerConfigured CONSTANT)
public:
    enum State { Idle, Listening, Connecting, Handshaking, Running, Ended, Error };
    Q_ENUM(State)
    static constexpr int kInputDelay = 3;
    static constexpr int kHashInterval = 60;
    static constexpr int kTimeoutMs = 10000;          // no valid progress while running
    static constexpr int kHandshakeTimeoutMs = 10000; // connect -> authenticated
    static constexpr int kMaxInputLead = 600;         // peer may run at most 10 s ahead of our consumption
    static constexpr int kMaxPendingHashes = 32;

    struct InputRec { quint16 keys = 0; std::optional<blockclash::proto::P2pItem> item; };

    explicit P2PSession(QObject* parent = nullptr);
    ~P2PSession() override;

    Q_INVOKABLE bool host(int port);
    Q_INVOKABLE void join(const QString& addr, int port);
    Q_INVOKABLE void joinHostPort(const QString& hostPort);   // "1.2.3.4:7651"
    Q_INVOKABLE void close();                                  // also discards session key + ticket
    void startFromSignal(const QString& addr, int port, quint64 seed, bool asHost);
    // QML entry for server signaling (p2p_peer): seed as decimal string (u64), peerId binds the expected ticket
    Q_INVOKABLE bool startFromSignalStr(const QString& addr, int port, const QString& seed, bool asHost, const QString& peerId);

    // Registered (backend) P2P: bind seed + peer before requesting our ticket, and require both peers to
    // present a ticket (a peer without one is an outdated app -> explicit failure, never a silent item-less match).
    bool prepareSignal(const QString& seed, const QString& peerId);
    void setRequireTickets(bool on) { requireTickets_ = on; }
    bool requireTickets() const { return requireTickets_; }
    // Joiner: keep retrying a refused/unreachable connect for this long (the host may still be choosing items).
    void setConnectRetryWindowMs(int ms) { retryWindowMs_ = ms; }
    // tickets: call newSession() first, obtain a ticket for sessionPublicKey(), then setOwnTicket().
    Q_INVOKABLE void newSession();
    QByteArray sessionPublicKey() const { return identity_ ? identity_->publicKey() : QByteArray(); }
    QString sessionPublicKeyB64() const { return QString::fromLatin1(bcp2p::b64u(sessionPublicKey())); }   // canonical base64url
    bool setOwnTicket(const QJsonObject& ticket, qint64 nowSecs);   // false if it does not match our key / is invalid
    void setTicketVerifier(const bcp2p::TicketVerifier& v) { verifier_ = v; }
    void setClockForTest(qint64 nowSecs) { testNow_ = nowSecs; }
    void forceOwnTicketForTest(const QJsonObject& t) { ownTicketJson_ = t; if (auto p = bcp2p::TicketVerifier::parse(t)) ownTicket_ = *p; }
    bool hasTicket() const { return !ownTicketJson_.isEmpty(); }
    QString ticketStatus() const { return ticketStatus_; }
    bool trustedIssuerConfigured() const { return verifier_.hasTrustedKeys(); }
    // authenticated context from our backend session / signaling (never copied from a ticket)
    void setLocalPlayerId(const QString& id) { localPlayerId_ = id; }
    Q_INVOKABLE void setLocalPlayerIdFromQml(const QString& id) { localPlayerId_ = id; }
    void setExpectedPeerId(const QString& id) { expectedPeerId_ = id; }
    bool itemsEnabled() const { return itemsEnabled_; }
    const bcp2p::Ticket& ownTicket() const { return ownTicket_; }
    const bcp2p::Ticket& peerTicket() const { return peerTicket_; }
    QByteArray signWithSession(const QByteArray& msg) const { return identity_ ? identity_->sign(msg) : QByteArray(); }

    int state() const { return state_; }
    QString statusText() const { return status_; }
    QString peerName() const { return peerName_; }
    bool isHost() const { return isHost_; }
    int listenPort() const { return server_.isListening() ? server_.serverPort() : 0; }
    QStringList localAddresses() const;
    QString localName() const { return localName_; }
    void setLocalName(const QString& n) { if (n != localName_) { localName_ = n; emit localNameChanged(); } }
    quint64 seed() const { return seed_; }
    void setLocalTiming(int das, int arr) { das_ = das; arr_ = arr; }
    int localDas() const { return sentDas_; }
    int localArr() const { return sentArr_; }
    int peerDas() const { return peerDas_; }
    int peerArr() const { return peerArr_; }

    // lockstep API (used by GameSession)
    void sendInput(qint64 frame, const InputRec& in);
    bool hasRemoteInput(qint64 frame) const { return frame < kInputDelay || remote_.contains(frame); }
    InputRec takeRemoteInput(qint64 frame);
    qint64 remoteBufferedUntil() const { return remote_.isEmpty() ? kInputDelay - 1 : remote_.lastKey(); }
    qint64 consumedFrame() const { return consumed_; }
    void submitHash(qint64 frame, quint32 crc);
    void sendEnd();
    void markEnded();

    // test hooks
    void injectFrame(const QByteArray& rawFrameWithLength) { onBytes(rawFrameWithLength); }
    QByteArray sealForTest(const QJsonObject& m) { return channel_ ? blockclash::proto::frameRaw(channel_->seal(blockclash::proto::toBytes(m))) : QByteArray(); }
    QByteArray lastSentFrameForTest() const { return lastSent_; }

signals:
    void stateChanged();
    void localNameChanged();
    void ticketChanged();
    void started(quint64 seed, bool isHost);
    void desync(qint64 frame);
    void failed(const QString& message);
    void peerEnded();

private:
    void setState(State s, const QString& text);
    void resetConnection();
    void adopt(QTcpSocket* s);
    bool retryJoin(QAbstractSocket::SocketError e);
    void sendHello();
    void onBytes(const QByteArray& data);
    void handleHello(const QByteArray& raw);
    void handle(const QJsonObject& m);
    void fail(const QString& msg);
    void writeSealed(const QJsonObject& m);
    void writePlain(const QByteArray& body);
    void checkHash(qint64 frame);
    qint64 now() const;

    QTcpServer server_;
    QPointer<QTcpSocket> sock_;
    blockclash::proto::RawFrameReader reader_;
    std::unique_ptr<bcp2p::SessionIdentity> identity_;
    std::unique_ptr<bcp2p::SecureChannel> channel_;
    bcp2p::TicketVerifier verifier_;
    QJsonObject ownTicketJson_;
    bcp2p::Ticket ownTicket_, peerTicket_;
    QString ticketStatus_;
    QByteArray myHello_, peerHello_, peerSpk_, lastSent_;
    bool peerAuthed_ = false, itemsEnabled_ = false;
    qint64 testNow_ = 0;

    State state_ = Idle;
    QString status_, peerName_, localName_;
    bool isHost_ = false, signalSeed_ = false, requireTickets_ = false;
    int retryWindowMs_ = 0;
    QElapsedTimer retrySince_;
    QString joinAddr_; int joinPort_ = 0;
    QString localPlayerId_, expectedPeerId_;
    quint64 seed_ = 0;
    int das_ = 10, arr_ = 2, sentDas_ = 10, sentArr_ = 2, peerDas_ = 10, peerArr_ = 2;
    QMap<qint64, InputRec> remote_;
    QHash<qint64, quint32> localHash_, remoteHash_;
    qint64 lastRemoteFrame_ = -1, consumed_ = -1;
    QTimer watchdog_;
    QElapsedTimer lastRx_, handshake_;
};
