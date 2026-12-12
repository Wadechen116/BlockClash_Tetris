#include "P2PSession.h"
#include <QDateTime>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QTimer>
namespace P = blockclash::proto;

namespace {
const QByteArray kTranscriptLabel("BlockClash-P2P-v1");
}

P2PSession::P2PSession(QObject* parent) : QObject(parent) {
    status_ = tr("尚未連線"); localName_ = tr("玩家");
    newSession();
    server_.setMaxPendingConnections(1);
    connect(&server_, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket* s = server_.nextPendingConnection()) {
            if (sock_) { s->abort(); s->deleteLater(); continue; }   // one peer only
            adopt(s);
            server_.close();
            setState(Handshaking, tr("對手已連線，握手中…"));
            sendHello();
        }
    });
    watchdog_.setInterval(500);
    connect(&watchdog_, &QTimer::timeout, this, [this] {
        if (state_ == Running && lastRx_.isValid() && lastRx_.elapsed() > kTimeoutMs)
            fail(tr("對手無回應（逾時）"));
        else if ((state_ == Handshaking || state_ == Connecting) && handshake_.isValid() && handshake_.elapsed() > kHandshakeTimeoutMs)
            fail(tr("握手逾時"));
    });
}
P2PSession::~P2PSession() { if (sock_) sock_->abort(); }

qint64 P2PSession::now() const { return testNow_ ? testNow_ : QDateTime::currentSecsSinceEpoch(); }

QStringList P2PSession::localAddresses() const {
    QStringList out;
    for (const QHostAddress& a : QNetworkInterface::allAddresses())
        if (a.protocol() == QAbstractSocket::IPv4Protocol && !a.isLoopback()) out << a.toString();
    return out;
}

void P2PSession::newSession() {
    identity_ = std::make_unique<bcp2p::SessionIdentity>();
    ownTicketJson_ = {}; ownTicket_ = {};
    ticketStatus_ = tr("無道具票證（道具停用）");
    emit ticketChanged();
}

bool P2PSession::setOwnTicket(const QJsonObject& t, qint64 nowSecs) {
    auto parsed = bcp2p::TicketVerifier::parse(t);
    // Our own ticket arrived over the authenticated backend TLS session. It must be signed by a trusted
    // issuer key (kid), name our account, bind our current session key, use a supported rules version,
    // agree with the signaling seed/peer, and be currently valid.
    bcp2p::TicketVerifier::Expect e;
    e.sessionPubKey = sessionPublicKey(); e.nowSecs = nowSecs;
    e.rulesVersion = QStringLiteral("bc-rules-1");
    e.playerId = localPlayerId_;
    if (parsed) {
        e.matchId = parsed->matchId;   // the backend's match registration is the source; peer checks use it
        e.peerPlayerId = expectedPeerId_.isEmpty() ? parsed->peerPlayerId : expectedPeerId_;
        e.seed = signalSeed_ ? seed_ : parsed->seed;
    }
    const auto r = localPlayerId_.isEmpty() ? bcp2p::TicketError::WrongPlayer : verifier_.verify(t, e, &ownTicket_);
    if (!parsed || r != bcp2p::TicketError::Ok) {
        ownTicketJson_ = {}; ownTicket_ = {};
        ticketStatus_ = tr("票證無效：%1").arg(QString::fromLatin1(bcp2p::ticketErrorName(r)));
        emit ticketChanged();
        return false;
    }
    ownTicketJson_ = t;
    ticketStatus_ = tr("已取得道具票證（%1 項）").arg(ownTicket_.items.size());
    emit ticketChanged();
    return true;
}

void P2PSession::setState(State s, const QString& text) { state_ = s; status_ = text; emit stateChanged(); }
void P2PSession::fail(const QString& msg) {
    if (state_ == Error) return;
    watchdog_.stop();
    if (sock_) { sock_->disconnect(this); sock_->abort(); sock_->deleteLater(); sock_ = nullptr; }
    server_.close();
    itemsEnabled_ = false;
    setState(Error, msg);
    emit failed(msg);
}

// Joiner only: the host may still be choosing items / requesting its ticket, so a refused or
// unreachable connect is retried inside the window. One errorOccurred handler decides retry vs fail,
// so the outcome does not depend on slot connection order.
bool P2PSession::retryJoin(QAbstractSocket::SocketError e) {
    // Connecting, or Handshaking with nothing ever received: on macOS a refused loopback connect can
    // report connected() first and then NetworkError "Connection refused" (CI run 48982829059).
    const bool noPeerYet = state_ == Connecting || (state_ == Handshaking && peerHello_.isEmpty());
    if (isHost_ || !noPeerYet || retryWindowMs_ <= 0 || !retrySince_.isValid() || retrySince_.elapsed() > retryWindowMs_) return false;
    if (e != QAbstractSocket::ConnectionRefusedError && e != QAbstractSocket::SocketTimeoutError && e != QAbstractSocket::NetworkError) return false;
    sock_->disconnect(this); sock_->abort(); sock_->deleteLater(); sock_ = nullptr; watchdog_.stop();
    setState(Connecting, tr("等待對手準備（%1 秒）…").arg((retryWindowMs_ - retrySince_.elapsed()) / 1000));
    QTimer::singleShot(500, this, [this] { if (state_ == Connecting && !sock_) join(joinAddr_, joinPort_); });
    return true;
}

void P2PSession::resetConnection() {
    watchdog_.stop();
    if (sock_) {
        sock_->disconnect(this);
        if (state_ == Running) { writeSealed(P::p2pEnd()); sock_->flush(); }
        sock_->disconnectFromHost(); sock_->deleteLater(); sock_ = nullptr;
    }
    server_.close();
    reader_.clear(); remote_.clear(); localHash_.clear(); remoteHash_.clear();
    channel_.reset(); myHello_.clear(); peerHello_.clear(); peerSpk_.clear();
    peerAuthed_ = false; itemsEnabled_ = false; peerTicket_ = {};
    lastRemoteFrame_ = -1; consumed_ = -1; handshake_.invalidate();
}

void P2PSession::close() {
    resetConnection();
    signalSeed_ = false; requireTickets_ = false; retryWindowMs_ = 0; retrySince_.invalidate();
    newSession();   // a session key / ticket is single-use
    setState(Idle, tr("尚未連線"));
}

bool P2PSession::host(int port) {
    resetConnection();
    isHost_ = true;
    if (!signalSeed_) seed_ = hasTicket() ? ownTicket_.seed : QRandomGenerator::global()->generate64();
    if (port < 0 || port > 65535 || !server_.listen(QHostAddress::Any, quint16(port))) {
        fail(tr("無法在埠 %1 監聽：%2").arg(port).arg(server_.errorString()));
        return false;
    }
    setState(Listening, tr("等待對手連線（埠 %1）…").arg(server_.serverPort()));
    return true;
}

void P2PSession::join(const QString& addr, int port) {
    resetConnection();
    isHost_ = false;
    if (addr.trimmed().isEmpty() || port <= 0 || port > 65535) { fail(tr("位址或埠無效")); return; }
    if (!retrySince_.isValid() || joinAddr_ != addr.trimmed() || joinPort_ != port) retrySince_.start();
    joinAddr_ = addr.trimmed(); joinPort_ = port;
    auto* s = new QTcpSocket(this);
    adopt(s);   // its errorOccurred handler asks retryJoin() first
    setState(Connecting, tr("連線到 %1:%2…").arg(addr).arg(port));
    connect(s, &QTcpSocket::connected, this, [this] {
        setState(Handshaking, tr("已連線，握手中…"));
        sendHello();
    });
    s->connectToHost(addr.trimmed(), quint16(port));
}

bool P2PSession::prepareSignal(const QString& seed, const QString& peerId) {
    bool ok = false; const quint64 sd = seed.toULongLong(&ok);
    if (!ok) { fail(tr("配對資料無效")); return false; }
    seed_ = sd; signalSeed_ = true; expectedPeerId_ = peerId;
    return true;
}
bool P2PSession::startFromSignalStr(const QString& addr, int port, const QString& seed, bool asHost, const QString& peerId) {
    bool ok = false; const quint64 sd = seed.toULongLong(&ok);
    if (!ok) { fail(tr("配對資料無效")); return false; }
    expectedPeerId_ = peerId;
    startFromSignal(addr, port, sd, asHost);
    return true;
}
void P2PSession::joinHostPort(const QString& hp) {
    const QString t = hp.trimmed();
    const qsizetype i = t.lastIndexOf(QLatin1Char(':'));
    bool ok = false;
    const int port = i > 0 ? t.mid(i + 1).toInt(&ok) : 0;
    if (!ok) { fail(tr("請輸入 IP:埠，例如 192.168.1.5:7651")); return; }
    QString h = t.left(i);
    if (h.startsWith(QLatin1Char('[')) && h.endsWith(QLatin1Char(']'))) h = h.mid(1, h.size() - 2);
    join(h, port);
}

void P2PSession::startFromSignal(const QString& addr, int port, quint64 seed, bool asHost) {
    retrySince_.invalidate();
    seed_ = seed; signalSeed_ = true;
    if (asHost) host(port); else join(addr, port);
}

void P2PSession::adopt(QTcpSocket* s) {
    sock_ = s; s->setParent(this);
    s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    reader_.clear();
    channel_ = std::make_unique<bcp2p::SecureChannel>();
    handshake_.start(); watchdog_.start();
    connect(s, &QTcpSocket::readyRead, this, [this, s] { if (s == sock_) onBytes(s->readAll()); });
    connect(s, &QTcpSocket::disconnected, this, [this, s] {
        if (s != sock_ || state_ == Ended || state_ == Idle) return;
        fail(tr("與對手的連線中斷"));
    });
    connect(s, &QTcpSocket::errorOccurred, this, [this, s](QAbstractSocket::SocketError e) {
        if (s != sock_ || e == QAbstractSocket::RemoteHostClosedError || state_ == Ended) return;
        if (retryJoin(e)) return;
        fail(tr("連線錯誤：%1（%2，狀態 %3）").arg(s->errorString()).arg(int(e)).arg(int(state_)));
    });
}

void P2PSession::writePlain(const QByteArray& body) {
    lastSent_ = P::frameRaw(body);
    if (sock_ && sock_->state() == QAbstractSocket::ConnectedState) sock_->write(lastSent_);
}
void P2PSession::writeSealed(const QJsonObject& m) {
    if (!channel_ || !channel_->ready()) return;
    writePlain(channel_->seal(P::toBytes(m)));
}

void P2PSession::sendHello() {
    sentDas_ = das_; sentArr_ = arr_;
    QJsonObject h = isHost_ ? P::p2pHelloHost(localName_, seed_, das_, arr_) : P::p2pHelloJoin(localName_, das_, arr_);
    h.insert("kx", QString::fromLatin1(bcp2p::b64u(channel_->kxPublic())));
    h.insert("spk", sessionPublicKeyB64());
    if (hasTicket()) h.insert("ticket", ownTicketJson_);
    myHello_ = P::toBytes(h);
    writePlain(myHello_);
}

void P2PSession::onBytes(const QByteArray& data) {
    reader_.append(data);
    while (auto body = reader_.next()) {
        if (peerHello_.isEmpty()) { handleHello(*body); }
        else {
            bcp2p::SecureChannel::OpenError err;
            auto pt = channel_ ? channel_->open(*body, &err) : std::nullopt;
            if (!pt) {
                fail(err == bcp2p::SecureChannel::OpenError::Replay ? tr("收到重送或亂序的封包（已拒絕）") : tr("封包驗證失敗（資料遭竄改）"));
                return;
            }
            auto m = P::parse(*pt);
            if (!m) { fail(tr("收到無效訊息")); return; }
            handle(*m);
        }
        if (state_ == Error) return;
    }
    if (reader_.overflow()) fail(tr("收到異常資料（訊框過大）"));
}

void P2PSession::handleHello(const QByteArray& raw) {
    if (bcp2p::jsonHasDuplicateKeys(raw)) { fail(tr("對手的握手訊息無效（重複欄位）")); return; }
    auto m = P::parse(raw);
    auto h = m ? P::parseP2pHello(*m) : std::nullopt;
    if (!h) { fail(tr("對手的握手訊息無效")); return; }
    if (h->version != P::kVersion) { fail(tr("對手版本不同（%1 vs %2）").arg(h->version).arg(P::kVersion)); return; }
    auto kx = bcp2p::unb64u(m->value("kx").toString(), 32);
    auto spk = bcp2p::unb64u(m->value("spk").toString(), 32);
    if (!kx || !spk) { fail(tr("對手的握手訊息無效")); return; }
    if (!isHost_) {
        if (h->seed) seed_ = *h->seed; else if (!signalSeed_) { fail(tr("主機未提供種子")); return; }
    }
    peerName_ = h->name.left(24);
    peerDas_ = h->das.value_or(10); peerArr_ = h->arr.value_or(2);
    peerHello_ = raw; peerSpk_ = *spk;

    // peer ticket: if present it MUST verify (bound to their session key, to us, to this match)
    const QJsonValue tv = m->value("ticket");
    bool peerHasTicket = false;
    if (!tv.isUndefined()) {
        if (!tv.isObject()) { fail(tr("對手票證格式錯誤")); return; }
        peerHasTicket = true;
        if (hasTicket()) {
            // expected context comes from OUR verified ticket (backend registration), not from the peer's
            bcp2p::TicketVerifier::Expect e;
            e.matchId = ownTicket_.matchId; e.seed = seed_; e.rulesVersion = ownTicket_.rulesVersion;
            e.playerId = ownTicket_.peerPlayerId; e.peerPlayerId = ownTicket_.playerId;
            e.sessionPubKey = peerSpk_; e.nowSecs = now();
            const auto r = verifier_.verify(tv.toObject(), e, &peerTicket_);
            if (r != bcp2p::TicketError::Ok) { fail(tr("對手票證驗證失敗：%1").arg(QString::fromLatin1(bcp2p::ticketErrorName(r)))); return; }
        } else {
            // we cannot check identity binding without our own ticket; signature must still be valid
            if (!bcp2p::TicketVerifier::parse(tv.toObject())) { fail(tr("對手票證格式錯誤")); return; }
        }
    }
    if (hasTicket() && ownTicket_.seed != seed_) { fail(tr("票證種子與對局不符")); return; }
    if (requireTickets_ && (!hasTicket() || !peerHasTicket)) { fail(tr("對手沒有道具票證：雙方都必須更新到最新版 App")); return; }
    itemsEnabled_ = hasTicket() && peerHasTicket;   // both hellos are visible to both peers -> same decision

    if (!channel_->derive(*kx, isHost_)) { fail(tr("金鑰交換失敗")); return; }
    const QByteArray transcript = kTranscriptLabel + (isHost_ ? myHello_ + peerHello_ : peerHello_ + myHello_);
    QJsonObject auth{{"t", "p2p_auth"}, {"sig", QString::fromLatin1(identity_->sign(transcript).toBase64())}};
    writeSealed(auth);
}

void P2PSession::handle(const QJsonObject& m) {
    const QString t = P::typeOf(m);
    if (!peerAuthed_) {
        if (t != QLatin1String("p2p_auth")) { fail(tr("握手順序錯誤")); return; }
        auto sig = bcp2p::unb64(m.value("sig").toString(), 64);
        const QByteArray transcript = kTranscriptLabel + (isHost_ ? myHello_ + peerHello_ : peerHello_ + myHello_);
        if (!sig || !bcp2p::SessionIdentity::verify(peerSpk_, transcript, *sig)) { fail(tr("對手身分驗證失敗")); return; }
        peerAuthed_ = true;
        remote_.clear(); localHash_.clear(); remoteHash_.clear(); lastRemoteFrame_ = kInputDelay - 1;
        consumed_ = -1; lastRx_.start(); handshake_.invalidate();
        setState(Running, tr("對戰中：%1").arg(peerName_.isEmpty() ? tr("對手") : peerName_));
        emit started(seed_, isHost_);
        return;
    }
    if (t == QLatin1String(P::T::P2pInput)) {
        if (state_ != Running) return;
        auto in = P::parseP2pInputEx(m);
        if (!in) { fail(tr("收到無效輸入")); return; }
        if (in->frame != lastRemoteFrame_ + 1) { fail(tr("輸入序號錯誤（%1）").arg(in->frame)); return; }
        if (in->frame > consumed_ + kInputDelay + kMaxInputLead) { fail(tr("對手輸入超前過多")); return; }
        if (in->item && !itemsEnabled_) { fail(tr("對手在道具停用時使用道具")); return; }
        lastRemoteFrame_ = in->frame;
        remote_.insert(in->frame, InputRec{in->keys, in->item});
        lastRx_.start();
    } else if (t == QLatin1String(P::T::P2pHash)) {
        if (state_ != Running) return;
        auto h = P::parseP2pHash(m);
        if (!h) { fail(tr("收到異常的同步檢查")); return; }
        if (h->first % kHashInterval != 0 || h->first <= consumed_ - kMaxInputLead || h->first > lastRemoteFrame_ + 1 ||
            remoteHash_.contains(h->first)) { fail(tr("收到異常的同步檢查")); return; }
        remoteHash_.insert(h->first, h->second);
        if (remoteHash_.size() > kMaxPendingHashes) { fail(tr("同步檢查堆積過多")); return; }
        checkHash(h->first);
    } else if (t == QLatin1String(P::T::P2pEnd)) {
        if (state_ == Running) { watchdog_.stop(); setState(Ended, tr("對手已離開")); emit peerEnded(); }
    } else {
        fail(tr("收到未知訊息"));
    }
}

void P2PSession::sendInput(qint64 frame, const InputRec& in) {
    if (state_ != Running) return;
    writeSealed(P::p2pInput(frame, in.keys, itemsEnabled_ ? in.item : std::nullopt));
}
P2PSession::InputRec P2PSession::takeRemoteInput(qint64 frame) {
    consumed_ = qMax(consumed_, frame);
    return frame < kInputDelay ? InputRec{} : remote_.take(frame);
}
void P2PSession::submitHash(qint64 frame, quint32 crc) {
    if (state_ != Running) return;
    localHash_.insert(frame, crc);
    for (auto it = localHash_.begin(); it != localHash_.end();) it = it.key() < frame - kMaxInputLead ? localHash_.erase(it) : std::next(it);
    writeSealed(P::p2pHash(frame, crc));
    checkHash(frame);
}
void P2PSession::checkHash(qint64 frame) {
    if (!localHash_.contains(frame) || !remoteHash_.contains(frame)) return;
    const bool ok = localHash_.take(frame) == remoteHash_.take(frame);
    if (!ok) { emit desync(frame); fail(tr("同步錯誤：第 %1 幀狀態不一致").arg(frame)); }
}
void P2PSession::sendEnd() { writeSealed(P::p2pEnd()); if (sock_) sock_->flush(); }
void P2PSession::markEnded() { watchdog_.stop(); if (state_ == Running) setState(Ended, tr("對戰結束")); }
