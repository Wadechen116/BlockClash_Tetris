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
    if (net_ || !testBearer_.isEmpty()) req.setRawHeader("Authorization", "Bearer " + bearer());
    return nam_.get(req);
}
// Only backend-reported states are shown; rewards are displayed only once the backend says "settled".
void NestClient::applyMatchState(const QJsonObject& o) {
    const QString st = o.value(QStringLiteral("state")).toString();
    if (st == QLatin1String("pending_peer")) setSettleText([this] { return tr("結算中（等待對手提交結果）"); });
    else if (st == QLatin1String("pending_verification")) setSettleText([this] { return tr("結算中（伺服器重播驗證）"); });
    else if (st == QLatin1String("settled")) {
        settled_ = true; coins_ = 0;
        const QString me = authPlayerId();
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
    if (net_ || !testBearer_.isEmpty()) req.setRawHeader("Authorization", "Bearer " + bearer());
    return nam_.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));   // TLS errors are not ignored
}
NestClient::TicketFailure NestClient::classifyTicketFailure(int http, bool transportError, const QByteArray& body) {
    if (http == 0 || (transportError && http == 0)) return {QStringLiteral("retryable_network"), true};
    if (http >= 500 || http == 429) return {QStringLiteral("retryable_network"), true};
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    const QString c = o.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString();
    if (c == QLatin1String("transaction_busy")) return {QStringLiteral("retryable_network"), true};
    if (c == QLatin1String("not_owned") || c == QLatin1String("insufficient_items")) return {QStringLiteral("insufficient_items"), false};
    if (c == QLatin1String("match_closed") || c == QLatin1String("match_not_found") || c == QLatin1String("expired")
        || c == QLatin1String("reservation_expired")) return {QStringLiteral("expired"), false};
    if (c == QLatin1String("session_key_mismatch")) return {QStringLiteral("session_key_mismatch"), false};
    if (c == QLatin1String("ticket_exists") || c == QLatin1String("idempotency_conflict")) return {QStringLiteral("ticket_conflict"), false};
    if (c == QLatin1String("unsupported_item") || c == QLatin1String("invalid_items")) return {QStringLiteral("unsupported_item"), false};
    if (http >= 200 && http < 300) return {QStringLiteral("ticket_invalid"), false};
    return {QStringLiteral("rejected"), false};
}
QString NestClient::ticketFailureText(const QString& c) {
    if (c == QLatin1String("retryable_network")) return tr("連線後端失敗，可重試（不會重複扣道具）");
    if (c == QLatin1String("insufficient_items")) return tr("道具數量不足，請調整配置");
    if (c == QLatin1String("expired")) return tr("對局登記已逾時，請重新配對");
    if (c == QLatin1String("session_key_mismatch")) return tr("工作階段金鑰不符，請重新配對");
    if (c == QLatin1String("ticket_conflict")) return tr("本場票證已申請過，請重新配對");
    if (c == QLatin1String("unsupported_item")) return tr("道具不支援，請更新 App");
    if (c == QLatin1String("ticket_invalid")) return tr("票證驗證失敗，請更新 App");
    if (c == QLatin1String("no_registration")) return tr("伺服器未登記此對局，道具停用");
    if (c == QLatin1String("no_backend")) return tr("未設定後端網址，道具停用");
    return tr("後端拒絕票證申請");
}
void NestClient::ticketFail(const QString& code, bool retryable) {
    busy_ = false; ticketErr_ = code; ticketRetry_ = retryable;
    setTicket([code] { return ticketFailureText(code); });
    emit changed(); emit ticketFailed(code, retryable);
}
void NestClient::requestTicket(const QString& codeIn, const QVariantList& items) {
    if (!p2p_) return;
    // Default: the backend registration code the server sent in p2p_peer (never the typed room code).
    const QString code = codeIn.isEmpty() && net_ ? net_->p2pCode() : codeIn;
    lastTicketBody_ = {};
    if (code.isEmpty()) { ticketFail(QStringLiteral("no_registration"), false); return; }
    if (base_.isEmpty() || !urlAllowed(base_, net_ && net_->devMode())) { ticketFail(QStringLiteral("no_backend"), false); return; }
    QJsonArray it; for (const auto& v : items) it.append(QJsonObject::fromVariantMap(v.toMap()));
    const QString requestId = QStringLiteral("ticket-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    lastTicketBody_ = QJsonObject{{"p2pCode", code}, {"sessionPubKey", p2p_->sessionPublicKeyB64()}, {"items", it}, {"requestId", requestId}};
    sendTicket(lastTicketBody_);
}
bool NestClient::retryTicket() {
    if (!p2p_ || busy_ || lastTicketBody_.isEmpty() || !ticketRetry_) return false;
    sendTicket(lastTicketBody_);
    return true;
}
void NestClient::cancelTicket() {
    ++ticketGen_;
    if (ticketReply_) { QNetworkReply* r = ticketReply_; ticketReply_ = nullptr; r->abort(); }
    lastTicketBody_ = {}; busy_ = false; ticketErr_.clear(); ticketRetry_ = false;
    setTicket([this] { return tr("未申請"); }); emit changed();
}
void NestClient::sendTicket(const QJsonObject& body) {
    if (ticketReply_) { QNetworkReply* old = ticketReply_; ticketReply_ = nullptr; ++ticketGen_; old->abort(); }
    const quint64 gen = ++ticketGen_;
    busy_ = true; ticketErr_.clear(); ticketRetry_ = false;
    setTicket([this] { return tr("申請票證中…"); }); emit changed();
    auto* r = post(QStringLiteral("/v1/p2p/tickets"), body);
    ticketReply_ = r;
    connect(r, &QNetworkReply::finished, this, [this, r, gen, body] {
        r->deleteLater();
        // stale-reply guard: same request generation + body, same session key and registration code
        if (gen != ticketGen_ || lastTicketBody_ != body || !p2p_
            || p2p_->sessionPublicKeyB64() != body.value(QStringLiteral("sessionPubKey")).toString()
            || (net_ && net_->p2pCode() != body.value(QStringLiteral("p2pCode")).toString())) return;
        ticketReply_ = nullptr; busy_ = false;
        const int http = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray payload = r->read(64 * 1024);
        if (r->error() != QNetworkReply::NoError || http < 200 || http >= 300) {
            const auto f = classifyTicketFailure(http, r->error() != QNetworkReply::NoError, payload);
            ticketFail(f.code, f.retryable); return;
        }
        if (bcp2p::jsonHasDuplicateKeys(payload)) { ticketFail(QStringLiteral("ticket_invalid"), false); return; }
        const QJsonDocument d = QJsonDocument::fromJson(payload);
        if (!d.isObject() || !p2p_) { ticketFail(QStringLiteral("ticket_invalid"), false); return; }
        const QJsonObject t = d.object().contains(QStringLiteral("ticket")) ? d.object().value(QStringLiteral("ticket")).toObject() : d.object();
        if (net_ || !testPlayerId_.isEmpty()) p2p_->setLocalPlayerId(authPlayerId());   // authenticated account id from our server session
        if (p2p_->setOwnTicket(t, QDateTime::currentSecsSinceEpoch())) {
            ticketErr_.clear(); setTicket([this] { return tr("已取得票證"); }); emit changed(); emit ticketReceived();
        } else { ticketFail(QStringLiteral("ticket_invalid"), false); }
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
