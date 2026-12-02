#include "NestClient.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QSettings>
#include <QUrl>
#include <QUuid>
#include <QJsonArray>
#include "P2PCrypto.h"

NestClient::NestClient(QObject* parent) : QObject(parent) {
    base_ = QSettings().value(QStringLiteral("net/nestUrl")).toString();
    setTicket([this] { return tr("未申請"); }); setSettleText([this] { return tr("無需結算"); });
    nam_.setTransferTimeout(10000);
    poll_.setInterval(10000);
    connect(&poll_, &QTimer::timeout, this, &NestClient::pollMatch);
    if (qApp) qApp->installEventFilter(this);   // language switch: rebuild state texts
}
bool NestClient::eventFilter(QObject* o, QEvent* e) {
    if (o == qApp && e->type() == QEvent::LanguageChange) {
        if (ticketFn_) ticketState_ = ticketFn_();
        if (settleFn_) settleState_ = settleFn_();
        emit changed();
    }
    return QObject::eventFilter(o, e);
}
QNetworkReply* NestClient::get(const QString& path) {
    QNetworkRequest req(QUrl(base_ + path));
    if (net_) req.setRawHeader("Authorization", "Bearer " + net_->storedToken().toUtf8());
    return nam_.get(req);
}
// Only backend-reported states are shown; rewards are displayed only once the backend says "settled".
void NestClient::applyMatchState(const QJsonObject& o) {
    const QString st = o.value(QStringLiteral("state")).toString();
    if (st == QLatin1String("pending_peer")) setSettleText([this] { return tr("結算中（等待對手提交結果）"); });
    else if (st == QLatin1String("pending_verification")) setSettleText([this] { return tr("結算中（伺服器重播驗證）"); });
    else if (st == QLatin1String("settled")) {
        settled_ = true; coins_ = 0;
        const QString me = net_ ? net_->playerId() : QString();
        const QJsonValue res = o.value(QStringLiteral("results")).isArray() ? o.value(QStringLiteral("results"))
                                                                            : o.value(QStringLiteral("result")).toObject().value(QStringLiteral("results"));
        for (const auto& v : res.toArray()) if (v.toObject().value(QStringLiteral("playerId")).toString() == me) coins_ = v.toObject().value(QStringLiteral("coins")).toInt();
        setSettleText([this] { return tr("結算完成：本場獲得 +%1 遊戲幣").arg(coins_); });
        poll_.stop();
    } else if (st == QLatin1String("rejected") || st == QLatin1String("expired")) {
        setSettleText([this, st] { return tr("結算未通過（%1），道具已退回，無獎勵").arg(st); }); poll_.stop();
    } else setSettleText([this] { return tr("結算中"); });
    emit changed();
}
void NestClient::pollMatch() {
    if (matchId_.isEmpty() || ++polls_ > 180) { poll_.stop(); return; }   // registration deadline is 1800 s
    auto* r = get(QStringLiteral("/v1/p2p/matches/") + QString::fromLatin1(QUrl::toPercentEncoding(matchId_)));
    connect(r, &QNetworkReply::finished, this, [this, r] {
        r->deleteLater();
        if (r->error() != QNetworkReply::NoError) return;   // keep showing the last confirmed state
        const QJsonDocument d = QJsonDocument::fromJson(r->read(256 * 1024));
        if (d.isObject()) applyMatchState(d.object());
    });
}
bool NestClient::urlAllowed(const QString& url, bool dev) {
    const QUrl u(url);
    if (!u.isValid() || u.host().isEmpty()) return false;
    if (u.scheme() == QLatin1String("https")) return true;
    const QString h = u.host().toLower();
    return u.scheme() == QLatin1String("http") && (dev || h == QLatin1String("localhost") || h == QLatin1String("127.0.0.1"));
}
void NestClient::setBaseUrl(const QString& u) {
    const QString t = u.trimmed();
    if (t == base_) return;
    base_ = t; QSettings().setValue(QStringLiteral("net/nestUrl"), t); emit changed();
}
QNetworkReply* NestClient::post(const QString& path, const QJsonObject& body) {
    QNetworkRequest req(QUrl(base_ + path));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (net_) req.setRawHeader("Authorization", "Bearer " + net_->storedToken().toUtf8());
    return nam_.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));   // TLS errors are not ignored
}
void NestClient::requestTicket(const QString& code, const QVariantList& items) {
    if (!p2p_) return;
    if (base_.isEmpty() || !urlAllowed(base_, net_ && net_->devMode())) {
        setTicket([this] { return tr("未設定後端網址，道具停用"); }); emit changed(); return;
    }
    busy_ = true; setTicket([this] { return tr("申請票證中…"); }); emit changed();
    QJsonArray it; for (const auto& v : items) it.append(QJsonObject::fromVariantMap(v.toMap()));
    const QString requestId = QStringLiteral("ticket-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto* r = post(QStringLiteral("/v1/p2p/tickets"), QJsonObject{{"p2pCode", code}, {"sessionPubKey", p2p_->sessionPublicKeyB64()},
                                                                 {"items", it}, {"requestId", requestId}});
    connect(r, &QNetworkReply::finished, this, [this, r] {
        r->deleteLater(); busy_ = false;
        if (r->error() != QNetworkReply::NoError) { const QString err = r->errorString(); setTicket([this, err] { return tr("票證申請失敗：%1").arg(err); }); emit changed(); return; }
        const QByteArray body = r->read(64 * 1024);
        if (bcp2p::jsonHasDuplicateKeys(body)) { setTicket([this] { return tr("票證回應無效"); }); emit changed(); return; }
        const QJsonDocument d = QJsonDocument::fromJson(body);
        if (!d.isObject() || !p2p_) { setTicket([this] { return tr("票證回應無效"); }); emit changed(); return; }
        const QJsonObject t = d.object().contains(QStringLiteral("ticket")) ? d.object().value(QStringLiteral("ticket")).toObject() : d.object();
        if (net_) p2p_->setLocalPlayerId(net_->playerId());   // authenticated account id from our server session
        if (p2p_->setOwnTicket(t, QDateTime::currentSecsSinceEpoch())) { setTicket([this] { return tr("已取得票證"); }); emit ticketReceived(); }
        else { const QString ts = p2p_->ticketStatus(); setTicket([ts] { return ts; }); }
        emit changed();
    });
}
void NestClient::settle(const QJsonObject& payload) {
    if (payload.isEmpty()) return;
    if (base_.isEmpty() || !urlAllowed(base_, net_ && net_->devMode())) {
        setSettleText([this] { return tr("無法結算：未設定後端網址（道具保留將由伺服器逾時釋放）"); }); emit changed(); return;
    }
    busy_ = true; settled_ = false; coins_ = 0; polls_ = 0; setSettleText([this] { return tr("結算中（上傳結果）"); }); emit changed();
    matchId_ = payload.value(QStringLiteral("summary")).toObject().value(QStringLiteral("matchId")).toString();
    auto* r = post(QStringLiteral("/v1/p2p/settle"), payload);
    connect(r, &QNetworkReply::finished, this, [this, r] {
        r->deleteLater(); busy_ = false;
        const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (r->error() != QNetworkReply::NoError || code < 200 || code >= 300) {
            const QString err = r->errorString(); setSettleText([this, err] { return tr("結算上傳失敗：%1（未入帳）").arg(err); }); emit changed(); return;
        }
        const QJsonDocument d = QJsonDocument::fromJson(r->read(256 * 1024));
        if (d.isObject()) applyMatchState(d.object());
        if (!settled_) poll_.start();
    });
}
