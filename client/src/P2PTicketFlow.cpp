#include "P2PTicketFlow.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>

namespace {
// bc-rules-1 ticketed P2P items (I-10: core item ids 1..3 only)
struct Rule { const char* sku; int itemId; };
constexpr Rule kRules[] = {{"item_haste", 1}, {"item_slow", 2}, {"item_obscure", 3}};
const char* kLastKey = "p2p/lastLoadout";

class LangWatch : public QObject {
public:
    explicit LangWatch(P2PTicketFlow* f) : QObject(f), f_(f) { if (qApp) qApp->installEventFilter(this); }
    bool eventFilter(QObject* o, QEvent* e) override {
        if (o == qApp && e->type() == QEvent::LanguageChange) emit f_->changed();
        return false;
    }
    P2PTicketFlow* f_;
};
}

P2PTicketFlow::P2PTicketFlow(QObject* parent) : QObject(parent) {
    new LangWatch(this);
    tick_.setInterval(250);
    connect(&tick_, &QTimer::timeout, this, [this] {
        if (phase_ == Choosing && now() >= deadline_) { confirm(); return; }   // deadline: submit current choice
        if (phase_ == Failed && expired()) { tick_.stop(); emit changed(); return; }
        emit changed();   // countdown
    });
}
qint64 P2PTicketFlow::now() const { return testNow_ ? testNow_ : QDateTime::currentSecsSinceEpoch(); }
int P2PTicketFlow::secondsLeft() const { return phase_ == Choosing ? int(qMax<qint64>(0, deadline_ - now())) : 0; }
int P2PTicketFlow::totalUses() const { int n = 0; for (const auto& v : loadout_) n += v.toMap().value(QStringLiteral("uses")).toInt(); return n; }

void P2PTicketFlow::setNet(NetClient* n) {
    if (net_ == n) return;
    if (net_) net_->disconnect(this);
    net_ = n;
    if (n) {
        connect(n, &NetClient::p2pPeer, this, [this](const QString& a, int port, const QString& seed, bool host, const QString& peerId, const QString&) {
            onPeer(a, port, seed, host, peerId);
        });
        connect(n, &NetClient::errorOccurred, this, &P2PTicketFlow::onNetError);
    }
    emit wiringChanged();
}
void P2PTicketFlow::setP2p(P2PSession* p) {
    if (p2p_ == p) return;
    if (p2p_) p2p_->disconnect(this);
    p2p_ = p;
    if (p) {
        connect(p, &P2PSession::started, this, [this] { if (phase_ == Connecting) setPhase(Idle); });
        connect(p, &P2PSession::failed, this, [this] { if (phase_ == Connecting) setPhase(Idle); });   // reason in p2p.statusText
    }
    emit wiringChanged();
}
void P2PTicketFlow::setNest(NestClient* n) {
    if (nest_ == n) return;
    if (nest_) nest_->disconnect(this);
    nest_ = n;
    if (n) {
        connect(n, &NestClient::ticketReceived, this, &P2PTicketFlow::onTicket);
        connect(n, &NestClient::ticketFailed, this, &P2PTicketFlow::onTicketFailed);
    }
    emit wiringChanged();
}

QVariantList P2PTicketFlow::buildLoadout(const QVariantList& inventory, const QVariantMap& last) {
    QVariantList out;
    for (const Rule& r : kRules) {
        const QString sku = QLatin1String(r.sku);
        int owned = 0;
        for (const auto& v : inventory) { const QVariantMap m = v.toMap(); if (m.value(QStringLiteral("sku")).toString() == sku) owned += qMax(0, m.value(QStringLiteral("qty")).toInt()); }
        const int uses = qBound(0, last.value(sku).toInt(), qMin(owned, 99));
        out.append(QVariantMap{{"sku", sku}, {"itemId", r.itemId}, {"owned", owned}, {"uses", uses}});
    }
    return out;
}
QVariantList P2PTicketFlow::ticketItems(const QVariantList& loadout) {
    QVariantList out; int slot = 0;
    for (const auto& v : loadout) {
        const QVariantMap m = v.toMap(); const int uses = m.value(QStringLiteral("uses")).toInt();
        if (uses > 0) out.append(QVariantMap{{"slot", slot++}, {"sku", m.value(QStringLiteral("sku"))}, {"uses", uses}});
    }
    return out;
}
QString P2PTicketFlow::signalErrorText(const QString& code, const QString& msg) {
    if (code == QLatin1String("session_key_required")) return tr("伺服器要求新版點對點協定，請更新 App 後再配對");
    if (code == QLatin1String("bad_session_key")) return tr("工作階段金鑰無效，請更新 App 後再配對");
    if (code == QLatin1String("p2p_unavailable")) {
        if (msg == QLatin1String("retryable")) return tr("後端暫時無法登記對局，請稍後重新建立房間");
        if (msg == QLatin1String("peer_disconnected")) return tr("對手在登記期間離線，請重新配對");
        return tr("後端拒絕登記此對局，請重新建立房間");
    }
    return {};
}

void P2PTicketFlow::onNetError(const QString& code, const QString& msg) {
    const QString t = signalErrorText(code, msg);
    if (t.isEmpty()) return;
    tick_.stop();
    code_ = code == QLatin1String("p2p_unavailable") ? QStringLiteral("p2p_unavailable:") + msg : code; rawMsg_ = msg;
    retryable_ = false; phase_ = Failed; emit changed();
}

void P2PTicketFlow::onPeer(const QString& addr, int port, const QString& seed, bool host, const QString& peerId) {
    if (!net_ || !p2p_ || net_->p2pCode().isEmpty()) return;   // legacy (unregistered) pairing: GameSession starts it
    if (nest_) nest_->cancelTicket();   // a new pairing invalidates any in-flight request
    peer_ = Peer{addr, port, seed, host, peerId};
    expiresAt_ = net_->p2pExpiresAt();
    code_.clear(); retryable_ = false;
    p2p_->setLocalPlayerId(net_->playerId());
    p2p_->setRequireTickets(true);
    if (!p2p_->prepareSignal(seed, peerId)) { fail(QStringLiteral("rejected"), false); return; }
    if (expiresAt_ > 0 && expiresAt_ - now() < kMarginSecs) { fail(QStringLiteral("expired"), false); return; }
    const QVariantMap last = QJsonDocument::fromJson(QSettings().value(QLatin1String(kLastKey)).toByteArray()).object().toVariantMap();
    loadout_ = buildLoadout(net_->profile().value(QStringLiteral("inventory")).toList(), last);
    deadline_ = now() + kChooseSecs;
    if (expiresAt_ > 0) deadline_ = qMin(deadline_, expiresAt_ - kMarginSecs);
    phase_ = Choosing; tick_.start(); emit changed();
}
void P2PTicketFlow::setUses(const QString& sku, int uses) {
    if (!canEdit()) return;
    for (int i = 0; i < loadout_.size(); ++i) {
        QVariantMap m = loadout_[i].toMap();
        if (m.value(QStringLiteral("sku")).toString() != sku) continue;
        m[QStringLiteral("uses")] = qBound(0, uses, qMin(m.value(QStringLiteral("owned")).toInt(), 99));
        loadout_[i] = m;
    }
    if (phase_ == Failed) { phase_ = Choosing; code_.clear(); deadline_ = qMax(deadline_, now() + 10); if (expiresAt_ > 0) deadline_ = qMin(deadline_, expiresAt_ - 5); tick_.start(); }
    emit changed();
}
void P2PTicketFlow::clearLoadout() { for (const auto& v : QVariantList(loadout_)) setUses(v.toMap().value(QStringLiteral("sku")).toString(), 0); }
void P2PTicketFlow::confirm() {
    if (!canEdit() || !nest_) return;
    QJsonObject last; for (const auto& v : loadout_) { const QVariantMap m = v.toMap(); last.insert(m.value(QStringLiteral("sku")).toString(), m.value(QStringLiteral("uses")).toInt()); }
    QSettings().setValue(QLatin1String(kLastKey), QJsonDocument(last).toJson(QJsonDocument::Compact));
    code_.clear(); phase_ = Requesting; emit changed();
    nest_->requestTicket({}, ticketItems(loadout_));   // new requestId: the loadout may have changed
}
void P2PTicketFlow::retry() {
    if (!canRetry()) return;
    code_.clear(); phase_ = Requesting; emit changed();
    if (!nest_->retryTicket()) fail(QStringLiteral("rejected"), false);   // same requestId + body (idempotent)
}
void P2PTicketFlow::cancel() {
    tick_.stop(); code_.clear(); retryable_ = false; loadout_.clear();
    phase_ = Idle; emit changed();
    if (nest_) nest_->cancelTicket();
    if (p2p_) p2p_->close();
}
void P2PTicketFlow::onTicket() {
    if (phase_ != Requesting || !p2p_) return;
    tick_.stop();
    phase_ = Connecting; emit changed();
    p2p_->setConnectRetryWindowMs(peer_.host ? 0 : kConnectRetryMs);
    p2p_->startFromSignalStr(peer_.addr, peer_.port, peer_.seed, peer_.host, peer_.peerId);
}
void P2PTicketFlow::onTicketFailed(const QString& code, bool retryable) {
    if (phase_ != Requesting) return;
    fail(code, retryable);
}
void P2PTicketFlow::fail(const QString& code, bool retryable) {
    code_ = code; retryable_ = retryable; phase_ = Failed;
    if (!tick_.isActive()) tick_.start();
    emit changed();
}
QString P2PTicketFlow::message() const {
    if (code_.isEmpty()) return {};
    if (code_ == QLatin1String("session_key_required") || code_ == QLatin1String("bad_session_key")) return signalErrorText(code_, rawMsg_);
    if (code_.startsWith(QLatin1String("p2p_unavailable:"))) return signalErrorText(QStringLiteral("p2p_unavailable"), rawMsg_);
    if (phase_ == Failed && retryable_ && expired()) return NestClient::ticketFailureText(QStringLiteral("expired"));
    return NestClient::ticketFailureText(code_);
}
void P2PTicketFlow::previewForScreenshot(const QString& which) {
    loadout_ = buildLoadout(QVariantList{QVariantMap{{"sku", "item_haste"}, {"qty", 5}}, QVariantMap{{"sku", "item_slow"}, {"qty", 2}}},
                            QVariantMap{{"item_haste", 2}, {"item_slow", 1}});
    deadline_ = now() + kChooseSecs; expiresAt_ = now() + 1800;
    if (which == QLatin1String("failed")) { code_ = QStringLiteral("session_key_required"); retryable_ = false; phase_ = Failed; }
    else if (which == QLatin1String("retry")) { code_ = QStringLiteral("retryable_network"); retryable_ = true; previewRetry_ = true; phase_ = Failed; }
    else { code_.clear(); phase_ = Choosing; }
    emit changed();
}
