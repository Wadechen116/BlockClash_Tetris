#include "NetClient.h"
#include "CatalogText.h"
#include <QLocale>
#include <QTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFile>
#include <QCoreApplication>
#include <QEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QSslError>
#include <QSettings>
#include <QUrl>
#include <QUuid>
using namespace blockclash;
namespace P = blockclash::proto;

bool NetClient::urlAllowed(const QString& url, bool dev, QString* why) {
    const QUrl u(url);
    if (!u.isValid() || u.host().isEmpty()) { if (why) *why = tr("伺服器網址無效"); return false; }
    if (u.scheme() == QLatin1String("wss")) return true;
    if (u.scheme() == QLatin1String("ws")) {
        const QString h = u.host().toLower();
        if (dev || h == QLatin1String("localhost") || h == QLatin1String("127.0.0.1") || h == QLatin1String("::1")) return true;
    }
    if (why) *why = u.scheme() == QLatin1String("ws") ? tr("僅允許加密連線（wss://）；ws:// 只限本機或開發模式")
                                                     : tr("伺服器網址需以 wss:// 開頭");
    return false;
}

NetClient::NetClient(QObject* parent) : QObject(parent) {
    dev_ = QCoreApplication::arguments().contains(QStringLiteral("--dev")) || qEnvironmentVariableIntValue("BLOCKCLASH_DEV") == 1;
    QSettings s;
    url_ = s.value(QStringLiteral("net/serverUrl"),
                   dev_ ? QStringLiteral("ws://127.0.0.1:7650/ws") : QStringLiteral("wss://127.0.0.1:7650/ws")).toString();
    bucketClock_.start(); actionClock_.start();
    resumeTimer_.setInterval(500);
    connect(&resumeTimer_, &QTimer::timeout, this, [this] {
        if (!resumeClock_.isValid()) { resumeTimer_.stop(); return; }
        if (resumeClock_.elapsed() > kResumeWindowMs) {
            stopResume(); inMatch_ = false; currentMatch_.clear();
            emit disconnectedDuringMatch();
            scheduleReconnect();
            return;
        }
        if (sock_.state() == QAbstractSocket::UnconnectedState) sock_.open(QUrl(url_));
    });
    name_ = s.value(QStringLiteral("net/playerName"), tr("玩家")).toString();
    setStatus([this] { return tr("未連線"); });
    if (qApp) qApp->installEventFilter(this);   // language switch: rebuild status / wallet texts
    // --mockshop[=file]: dev-only offline shop preview for screenshots (docs/i18n/catalog_localized_draft.json).
    // Inert unless the flag is given on the command line; it also disables connecting for this run.
    for (const QString& a : QCoreApplication::arguments())
        if (a == QLatin1String("--mockshop") || a.startsWith(QLatin1String("--mockshop="))) {
            const QString f = a.size() > 11 ? a.mid(11)
                : QCoreApplication::applicationDirPath() + QStringLiteral("/../../docs/i18n/catalog_localized_draft.json");
            QTimer::singleShot(0, this, [this, f] { loadMockShop(f); });
        }
    pingTimer_.setInterval(kPingIntervalMs);
    connect(&pingTimer_, &QTimer::timeout, this, [this] {
        if (sock_.state() == QAbstractSocket::ConnectedState) sendRaw(P::ping());
    });
    reconnect_.setSingleShot(true);
    connect(&reconnect_, &QTimer::timeout, this, [this] { if (wanted_) sock_.open(QUrl(url_)); });
    connect(&sock_, &QWebSocket::connected, this, &NetClient::onConnected);
    connect(&sock_, &QWebSocket::connected, &pingTimer_, qOverload<>(&QTimer::start));
    connect(&sock_, &QWebSocket::disconnected, &pingTimer_, &QTimer::stop);
    connect(&sock_, &QWebSocket::disconnected, this, &NetClient::onDisconnected);
    connect(&sock_, &QWebSocket::textMessageReceived, this, &NetClient::onText);
    connect(&sock_, &QWebSocket::binaryMessageReceived, this, [this] { ++bad_; });
    connect(&sock_, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        { const QString err = sock_.errorString(); setStatus([this, err] { return tr("連線錯誤：%1").arg(err); }); }
    });
    // TLS errors are never ignored: the connection is aborted and reported.
    connect(&sock_, &QWebSocket::sslErrors, this, [this](const QList<QSslError>& errs) {
        fail(QStringLiteral("tls"), tr("TLS 憑證錯誤：%1").arg(errs.isEmpty() ? QString() : errs.first().errorString()));
    });
}
NetClient::~NetClient() { wanted_ = false; sock_.abort(); }

void NetClient::setServerUrl(const QString& u) {
    const QString t = u.trimmed();
    if (t == url_) return;
    url_ = t; QSettings().setValue(QStringLiteral("net/serverUrl"), url_);
    emit serverUrlChanged();
    if (wanted_) { disconnectFromServer(); connectToServer(); }
}
void NetClient::setPlayerName(const QString& n) {
    const QString t = n.trimmed().left(24);
    if (t.isEmpty() || t == name_) return;
    name_ = t; QSettings().setValue(QStringLiteral("net/playerName"), name_);
    emit playerNameChanged();
}
QString NetClient::origin(const QString& url) {
    const QUrl u(url);
    const int port = u.port(u.scheme() == QLatin1String("wss") ? 443 : 80);
    return u.scheme().toLower() + QStringLiteral("://") + u.host().toLower() + QLatin1Char(':') + QString::number(port);
}
QString NetClient::identity() const { return origin(url_) + QLatin1Char('|') + playerId_; }
QString NetClient::tokenKey() const {
    return QStringLiteral("tokens/") + QString::fromLatin1(QCryptographicHash::hash(origin(url_).toUtf8(), QCryptographicHash::Sha256).toHex());
}
void NetClient::setStatus(const QString& s) { setStatus([s] { return s; }); }
void NetClient::setStatus(std::function<QString()> f) { statusFn_ = std::move(f); status_ = statusFn_(); emit stateChanged(); }
bool NetClient::eventFilter(QObject* o, QEvent* e) {
    if (o == qApp && e->type() == QEvent::LanguageChange) {
        if (statusFn_) status_ = statusFn_();
        emit stateChanged(); emit walletPolicyChanged();
        if (!catalog_.isEmpty()) { relocalizeCatalog(); emit catalogChanged(); }
    }
    return QObject::eventFilter(o, e);
}
void NetClient::fail(const QString& code, const QString& msg) { lastError_ = msg; emit errorOccurred(code, msg); }

void NetClient::connectToServer() {
    if (mockShop_) return;   // --mockshop capture: never touch the network
    const QUrl u(url_);
    QString why;
    if (!urlAllowed(url_, dev_, &why)) { setStatus(why); fail(QStringLiteral("bad_url"), why); return; }
    wanted_ = true; backoffMs_ = 1000;
    if (sock_.state() != QAbstractSocket::UnconnectedState) return;
    setStatus([this] { return tr("連線中…"); });
    sock_.open(u);
}
void NetClient::disconnectFromServer() {
    wanted_ = false; reconnect_.stop(); stopResume();
    sock_.close();
    loggedIn_ = false; setStatus([this] { return tr("未連線"); });
    setWalletPolicy({});
}
QString NetClient::storedToken() const { return QSettings().value(tokenKey()).toString(); }
void NetClient::forgetToken() { QSettings().remove(tokenKey()); }

void NetClient::onConnected() {
    backoffMs_ = 1000;
    setStatus([this] { return tr("已連線，登入中…"); });
    const QString tok = QSettings().value(tokenKey()).toString();
    sendRaw(P::hello(name_, tok));
}
void NetClient::onDisconnected() {
    const bool wasQueued = queued_;
    loggedIn_ = false; queued_ = false;
    if (wasQueued) emit queueChanged();
    setWalletPolicy({});   // offline: policy unknown until the next shop_catalog
    if (inMatch_ && wanted_) {
        if (!resumeClock_.isValid()) {
            resumeClock_.start(); resumeTimer_.start(); emit resumingChanged();
            emit matchConnectionLost();
        }
        setStatus([this] { return tr("連線中斷，嘗試恢復對局…"); });
        return;   // resumeTimer_ drives fast reconnects
    }
    if (inMatch_) { inMatch_ = false; emit disconnectedDuringMatch(); }
    { const bool w = wanted_; setStatus([this, w] { return w ? tr("連線中斷，重新連線中…") : tr("未連線"); }); }
    scheduleReconnect();
}
void NetClient::scheduleReconnect() {
    if (!wanted_) return;
    reconnect_.start(backoffMs_);
    backoffMs_ = qMin(backoffMs_ * 2, 30000);
}

void NetClient::stopResume() {
    resumeTimer_.stop();
    if (resumeClock_.isValid()) { resumeClock_.invalidate(); emit resumingChanged(); }
}
bool NetClient::sendRaw(const QJsonObject& m) {
    if (!connected()) return false;
    return sock_.sendTextMessage(QString::fromUtf8(P::toBytes(m))) > 0;
}
bool NetClient::send(const QJsonObject& m) {
    const double dt = bucketClock_.restart() / 1000.0;
    bucket_ = qMin<double>(kBucketSize, bucket_ + dt * kBucketPerSec);
    if (bucket_ < 1.0) { emit rateLimited(); return false; }
    bucket_ -= 1.0;
    return sendRaw(m);
}
bool NetClient::debounce(const QString& key, int ms) {
    const qint64 now = actionClock_.elapsed();
    auto it = lastAction_.find(key);
    if (it != lastAction_.end() && now - it.value() < ms) return false;
    lastAction_.insert(key, now);
    return true;
}

void NetClient::requestShop() {
    if (!debounce(QStringLiteral("shop"), 1000)) return;
    if (send(P::shopList())) { catalogLoading_ = true; emit catalogChanged(); }
}
QStringList NetClient::pendingSkus() const {
    QStringList l; for (const auto& b : pendingBuys_) l << b.second.value(QStringLiteral("sku")).toString(); return l;
}
QString NetClient::buy(const QString& sku, int qty) {
    if (!debounce(QStringLiteral("buy:") + sku, 800)) return {};
    for (const auto& b : pendingBuys_) if (b.second.value(QStringLiteral("sku")).toString() == sku) return {};   // one in flight per sku
    const QString pid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!loggedIn_ || playerId_.isEmpty()) { fail(QStringLiteral("offline"), tr("尚未登入伺服器")); return {}; }
    const QJsonObject m = P::withRid(P::buy(sku, qMax(1, qty), pid), pid);   // rid = purchaseId so errors map back
    pendingBuys_.insert(pid, {identity(), m}); emit purchasesChanged();
    send(m);   // if the socket drops, replayed after the next welcome of the SAME origin + player
    return pid;
}
void NetClient::equip(const QString& slot, const QString& sku) { if (debounce(QStringLiteral("equip"), 400)) send(P::equip(slot, sku)); }
void NetClient::requeue() { joinQueue(queueTeamSize_ > 0 ? queueTeamSize_ : 1, lastRanked_); }
void NetClient::joinQueue(int teamSize, bool ranked) {
    lastRanked_ = ranked;
    if (!loggedIn_) { fail(QStringLiteral("offline"), tr("尚未連線到伺服器")); return; }
    if (!debounce(QStringLiteral("queue"), 1000)) return;
    queueTeamSize_ = qBound(1, teamSize, 5);
    send(P::queue(ranked ? QStringLiteral("ranked") : QStringLiteral("casual"), queueTeamSize_));
}
void NetClient::cancelQueue() {
    send(P::queueCancel());
    queued_ = false; emit queueChanged();   // optimistic; server confirms with queue_cancelled
}
void NetClient::createParty() { send(P::partyCreate()); }
void NetClient::joinParty(const QString& code) { if (!code.trimmed().isEmpty()) send(P::partyJoin(code.trimmed())); }
void NetClient::leaveParty() { send(P::partyLeave()); partyCode_.clear(); partyMembers_.clear(); emit partyChanged(); }
void NetClient::p2pOffer(const QString& code, const QString& spk) {
    if (!spk.isEmpty() && !P::isSessionPubKey(spk)) { fail(QStringLiteral("bad_session_key"), tr("P2P 工作階段金鑰無效")); return; }
    send(P::p2pOffer(code, spk));
}
void NetClient::p2pJoin(const QString& code, const QString& spk) {
    if (!spk.isEmpty() && !P::isSessionPubKey(spk)) { fail(QStringLiteral("bad_session_key"), tr("P2P 工作階段金鑰無效")); return; }
    send(P::p2pJoin(code.trimmed(), spk));
}
// Inputs are sent only when the held mask changes, plus a keepalive every kKeepaliveFrames;
// the server treats keys as held until the next input (see docs/ISSUES.md). Max 60/s by construction.
void NetClient::sendInput(const QString& matchId, qint64 frame, quint16 keys) {
    if (resuming() || !loggedIn_) return;
    if (keys == lastKeys_ && frame - lastInputFrame_ < kKeepaliveFrames && frame >= lastInputFrame_) return;
    if (sendRaw(P::input(matchId, frame, keys))) { lastKeys_ = keys; lastInputFrame_ = frame; }
}
bool NetClient::useItem(const QString& matchId, qint64 frame, int slot, const QString& target) {
    if (resuming() || !loggedIn_ || !debounce(QStringLiteral("item:%1").arg(slot), 250)) return false;
    return send(P::itemUse(matchId, frame, slot, target));
}
void NetClient::sendForfeit(const QString& matchId) { sendRaw(P::forfeit(matchId)); endMatch(); }

bool NetClient::owns(const QString& sku) const {
    for (const auto& v : profile_.value(QStringLiteral("inventory")).toList())
        if (v.toMap().value(QStringLiteral("sku")).toString() == sku) return true;
    return false;
}

QString NetClient::currencyName() const {
    // translated by currency code (only "coins" exists); walletPolicy.displayName is parsed for
    // compatibility but never overrides the selected UI language (Codex msg 054)
    return tr("遊戲幣");
}
// Applies CatalogText::pick for the current UI language (Lang sets QLocale::setDefault before it posts
// LanguageChange). name/description are the displayed text; legacyName/legacyDescription keep the backend base.
void NetClient::relocalizeCatalog() {
    const QString ui = QLocale().name();
    for (int k = 0; k < catalog_.size() && k < catalogText_.size(); ++k) {
        QVariantMap m = catalog_.at(k).toMap();
        const CatalogText::Entry e = CatalogText::pick(catalogText_.at(k), ui, m.value(QStringLiteral("legacyName")).toString(),
                                                       m.value(QStringLiteral("legacyDescription")).toString());
        m.insert(QStringLiteral("name"), e.name); m.insert(QStringLiteral("description"), e.description);
        m.insert(QStringLiteral("localizedName"), e.name); m.insert(QStringLiteral("localizedDescription"), e.description);
        catalog_[k] = m;
    }
}
QString NetClient::walletInfoText() const {
    if (!walletPolicyKnown()) return tr("連線後取得遊戲幣資訊");
    const QVariantMap& w = walletPolicy_;
    QString s = tr("新帳號贈送 %1 %2・完成線上對戰：勝 %3、其他 %4（目前暫定規則）")
                    .arg(w.value(QStringLiteral("initialGrant")).toLongLong()).arg(currencyName())
                    .arg(w.value(QStringLiteral("winReward")).toLongLong()).arg(w.value(QStringLiteral("otherReward")).toLongLong());
    if (!w.value(QStringLiteral("offlineRewards")).toBool()) s += tr("・離線成績不發放");
    if (!w.value(QStringLiteral("realMoneyEnabled")).toBool()) s += tr("・目前不開放儲值");
    return s;
}
QVariantMap NetClient::parseWalletPolicy(const QJsonValue& v) {
    if (!v.isObject()) return {};
    const QJsonObject o = v.toObject();
    const auto nonNegInt = [](const QJsonValue& x, qint64* out) {
        if (!x.isDouble()) return false;
        const double d = x.toDouble();
        if (d < 0 || d > 1e12 || d != double(qint64(d))) return false;
        *out = qint64(d); return true;
    };
    if (o.value(QStringLiteral("currency")).toString() != QLatin1String("coins")) return {};
    const QJsonValue dn = o.value(QStringLiteral("displayName"));
    if (!dn.isString() || dn.toString().trimmed().isEmpty() || dn.toString().size() > 32) return {};
    qint64 grant = 0, win = 0, other = 0;
    if (!nonNegInt(o.value(QStringLiteral("initialGrant")), &grant)) return {};
    const QJsonValue mr = o.value(QStringLiteral("matchRewards"));
    if (!mr.isObject() || !nonNegInt(mr.toObject().value(QStringLiteral("win")), &win)
        || !nonNegInt(mr.toObject().value(QStringLiteral("other")), &other)) return {};
    const QJsonValue rm = o.value(QStringLiteral("realMoneyEnabled")), off = o.value(QStringLiteral("offlineRewards"));
    if (!rm.isBool() || !off.isBool()) return {};
    return QVariantMap{{"currency", QStringLiteral("coins")}, {"displayName", dn.toString().trimmed()},
                       {"initialGrant", grant}, {"matchRewards", QVariantMap{{"win", win}, {"other", other}}},
                       {"winReward", win}, {"otherReward", other},
                       {"realMoneyEnabled", rm.toBool()}, {"offlineRewards", off.toBool()}};
}
QString NetClient::insufficientFundsMessage(qint64 need, qint64 have, const QString& currency) {
    if (need < 0) return tr("%1不足：目前 %2").arg(currency).arg(have);
    return tr("%1不足：需要 %2，目前 %3").arg(currency).arg(need).arg(have);
}

void NetClient::applyProfile(const P::Profile& p) {
    QVariantList inv;
    for (const auto& i : p.inventory) inv.append(QVariantMap{{"sku", i.sku}, {"qty", i.qty}});
    profile_ = QVariantMap{{"id", p.id}, {"name", p.name}, {"coins", p.coins}, {"gems", p.gems}, {"mmr", p.mmr},
                           {"inventory", inv}, {"theme", p.theme}, {"skin", p.skin}};
    emit profileChanged();
}

void NetClient::onText(const QString& text) {
    const auto parsed = P::parse(text.toUtf8());
    if (!parsed) {
        ++bad_; qWarning("NetClient: malformed message ignored");
        // an unusable (e.g. > 1 MiB) catalog reply must not leave the shop stuck on "loading"
        if ((catalogLoading_ || text.size() > P::kMaxMessageBytes) && text.contains(QLatin1String("\"shop_catalog\""))) {
            catalogLoading_ = false; emit catalogChanged(); fail(QStringLiteral("bad_catalog"), tr("商品目錄資料無效"));
        }
        return;
    }
    const QJsonObject& m = *parsed;
    const QString t = P::typeOf(m);
    using namespace P;
    if (t == QLatin1String(T::Welcome)) {
        QString tok;
        auto w = parseWelcome(m, &tok);
        if (!w) { ++bad_; return; }
        playerId_ = w->first;
        QSettings().setValue(tokenKey(), tok);
        loggedIn_ = true;
        applyProfile(w->second);
        setStatus([this] { return tr("已登入"); });
        if (resuming() && !currentMatch_.isEmpty()) sendRaw(P::resume(currentMatch_, lastInputFrame_));
        // idempotent replay, only to the identity that created the purchase; others are dropped
        const QString me = identity();
        for (auto it = pendingBuys_.begin(); it != pendingBuys_.end();) {
            if (it->first == me) { sendRaw(it->second); ++it; } else it = pendingBuys_.erase(it);
        }
        emit purchasesChanged();
        if (catalog_.isEmpty() || !walletPolicyKnown()) { lastAction_.remove(QStringLiteral("shop")); requestShop(); }
    } else if (t == QLatin1String(T::Error)) {
        auto e = parseError(m);
        // an error for a pending purchase settles it
        QString pid = m.value(QStringLiteral("purchaseId")).toString();
        if (pid.isEmpty() && e) pid = e->rid;
        if (!pid.isEmpty() && pendingBuys_.contains(pid)) {
            const QString sku = pendingBuys_.value(pid).second.value(QStringLiteral("sku")).toString();
            const QJsonObject buyMsg = pendingBuys_.value(pid).second;
            pendingBuys_.remove(pid); emit purchasesChanged();
            QString msg = e && !e->msg.isEmpty() ? e->msg : tr("購買失敗");
            if (e && e->code == QLatin1String("insufficient_funds")) {
                qint64 price = -1;
                for (const auto& v : catalog_) {
                    const QVariantMap it = v.toMap();
                    if (it.value(QStringLiteral("sku")).toString() == sku) { price = it.value(QStringLiteral("price")).toLongLong(); break; }
                }
                const qint64 qty = qMax<qint64>(1, buyMsg.value(QStringLiteral("qty")).toInteger(1));
                msg = insufficientFundsMessage(price < 0 ? -1 : price * qty, profile_.value(QStringLiteral("coins")).toLongLong(), currencyName());
            }
            emit purchaseFailed(sku, msg);
        }
        if (e && (e->code == QLatin1String("bad_token") || e->code == QLatin1String("invalid_token"))) {
            forgetToken(); sendRaw(P::hello(name_));
        }
        if (e && e->code == QLatin1String("session_replaced")) {
            // another login took over this account: do not auto-reconnect (would kick the other session)
            wanted_ = false; reconnect_.stop(); stopResume(); inMatch_ = false; currentMatch_.clear();
            setStatus([this] { return tr("此帳號已在其他裝置登入"); });
            emit sessionReplaced();
        }
        if (e && e->code == QLatin1String("loadout_unavailable")) {
            // server could not build the item loadout; a queue_cancelled follows. Retryable.
            emit loadoutUnavailable(e->msg);
            return;
        }
        if (e && e->code == QLatin1String("item_rejected")) {
            emit itemRejected(e->msg);
            return;   // not a connection failure
        }
        if (e && e->code == QLatin1String("resume_failed") && resuming()) {
            stopResume(); inMatch_ = false; currentMatch_.clear(); emit disconnectedDuringMatch();
        }
        fail(e ? e->code : QString(), e && !e->msg.isEmpty() ? e->msg : tr("伺服器錯誤"));
    } else if (t == QLatin1String(T::ShopCatalog)) {
        auto c = parseShopCatalog(m);
        if (!c) { ++bad_; catalogLoading_ = false; emit catalogChanged(); fail(QStringLiteral("bad_catalog"), tr("商品目錄資料無效")); return; }
        catalog_.clear(); catalogText_.clear();
        for (const auto& i : *c) {
            int dropped = 0;
            catalogText_.append(CatalogText::sanitize(i.localized, &dropped));
            if (dropped || (!i.localized.isUndefined() && !i.localized.isNull() && !i.localized.isObject())) ++bad_;   // ignored, legacy text used
            catalog_.append(QVariantMap{{"sku", i.sku}, {"name", i.name.isEmpty() ? i.sku : i.name}, {"kind", i.kind},
                                        {"price", i.price}, {"currency", i.currency}, {"stackable", i.stackable},
                                        {"description", i.description},
                                        {"iconId", i.presentation ? i.presentation->iconId : QString()},
                                        {"materialId", i.presentation ? i.presentation->materialId : QString()},
                                        {"rarity", i.presentation ? i.presentation->rarity : QString()},
                                        {"previewId", i.presentation ? i.presentation->previewId : QString()},
                                        {"legacyName", i.name.isEmpty() ? i.sku : i.name}, {"legacyDescription", i.description}});
        }
        relocalizeCatalog();
        catalogRules_.clear(); rulesVersion_.clear();
        if (auto r = parseCatalogRules(m)) {
            rulesVersion_ = r->rulesVersion;
            for (const auto& ri : r->items)
                catalogRules_.append(QVariantMap{{"sku", ri.sku}, {"itemId", ri.itemId}, {"kind", ri.kind}, {"target", ri.target},
                                                 {"cooldownFrames", ri.cooldownFrames}, {"durationFrames", ri.durationFrames}});
        } else if (m.contains(QStringLiteral("rules"))) ++bad_;   // present but invalid: ignore, items fall back to disabled
        const QVariantMap wp = parseWalletPolicy(m.value(QStringLiteral("walletPolicy")));
        if (wp.isEmpty() && m.contains(QStringLiteral("walletPolicy"))) ++bad_;   // present but invalid: treat as unknown
        setWalletPolicy(wp);
        catalogLoading_ = false;
        emit catalogChanged();
    } else if (t == QLatin1String(T::PurchaseOk)) {
        auto po = parsePurchaseOk(m);
        if (!po) { ++bad_; return; }
        if (pendingBuys_.remove(po->first)) emit purchasesChanged();
        // Ack only: on an idempotent replay po->second is the historical profile saved with that
        // purchaseId, so applying it could roll the wallet back. The server follows up with the
        // current authoritative {t:"profile", reason:"purchase"}, which is what we apply.
        emit purchaseSucceeded(po->first);
    } else if (t == QLatin1String(T::Profile)) {
        auto p = m.value(QStringLiteral("profile")).isObject() ? parseProfile(m.value(QStringLiteral("profile")).toObject()) : std::nullopt;
        if (!p) { ++bad_; return; }
        applyProfile(*p);
    } else if (t == QLatin1String(T::Queued)) {
        auto q = parseQueued(m);
        if (!q) { ++bad_; return; }
        queued_ = true; queueTeamSize_ = q->first; queueWaiting_ = q->second; emit queueChanged();
    } else if (t == QLatin1String(T::QueueCancelled)) {
        queued_ = false; lastCancelReason_ = m.value(QStringLiteral("reason")).toString().left(32); emit queueChanged();
    } else if (t == QLatin1String(T::Party)) {
        auto p = parseParty(m);
        if (!p) { ++bad_; return; }
        partyCode_ = p->code; partyMembers_.clear();
        for (const auto& pm : p->members) partyMembers_ << (pm.leader ? tr("%1（隊長）").arg(pm.name) : pm.name);
        emit partyChanged();
    } else if (t == QLatin1String(T::MatchFound)) {
        auto f = parseMatchFound(m);
        if (!f) { ++bad_; return; }
        queued_ = false; emit queueChanged();
        if (f->resume && f->matchId == currentMatch_) { emit matchFound(*f); return; }   // resume re-send; state from next snap
        inMatch_ = true; currentMatch_ = f->matchId; lastInputFrame_ = -1000; lastKeys_ = 0;
        emit matchFound(*f);
    } else if (t == QLatin1String(T::Snap)) {
        auto s = parseSnap(m);
        if (!s || s->matchId != currentMatch_) { ++bad_; return; }
        if (resuming()) { stopResume(); emit matchResumed(s->frame); }
        emit snapReceived(*s);
    } else if (t == QLatin1String(T::Garbage)) {
        auto g = parseGarbage(m);
        if (!g || g->matchId != currentMatch_) { ++bad_; return; }
        emit garbageReceived(*g);
    } else if (t == QLatin1String(T::MatchEnd)) {
        auto e = parseMatchEnd(m);
        if (!e || e->matchId != currentMatch_) { ++bad_; return; }
        settleMatch_ = e->settlement == QLatin1String("awaiting") ? e->matchId : QString();
        endMatch();
        emit matchEnded(*e);
    } else if (t == QLatin1String(T::MatchSettled)) {
        auto st = parseMatchSettled(m);
        if (!st || st->matchId != settleMatch_) { ++bad_; return; }   // only for the match we are awaiting
        settleMatch_.clear();
        emit matchSettled(*st);
    } else if (t == QLatin1String(T::Effect)) {
        auto e = parseEffect(m);
        if (!e || e->matchId != currentMatch_) { ++bad_; return; }
        emit effectReceived(*e);
    } else if (t == QLatin1String(T::Resumed)) {
        auto r = parseResumed(m);
        if (!r || r->matchId != currentMatch_) { ++bad_; return; }
        // PROTOCOL: resumed = {matchId, frame}; the full state arrives with the next snap, which ends resuming
        Q_UNUSED(r);
    } else if (t == QLatin1String(T::P2pRoom)) {
        if (auto c = parseP2pRoom(m)) emit p2pRoom(*c); else ++bad_;
    } else if (t == QLatin1String(T::P2pPeer)) {
        if (auto p = parseP2pPeer(m)) {
            p2pMatchId_ = p->matchId; p2pCode_ = p->p2pCode; p2pExpiresAt_ = p->expiresAt;
            emit p2pRegistrationChanged();
            emit p2pPeer(p->addr, p->port, QString::number(p->seed), p->host, p->peerId, p->peerName);
        } else ++bad_;
    } else {
        ++bad_;   // unknown type: ignore (forward compatible)
    }
}

// Dev-only (--mockshop): seed catalog (prices/kinds as the backend seed) + bc-rules-1 numbers, with
// items[].localized taken from the draft translation file. Goes through the real shop_catalog parser.
void NetClient::loadMockShop(const QString& file) {
    QFile fh(file);
    if (!fh.open(QIODevice::ReadOnly)) { qWarning("mockshop: cannot read %s", qPrintable(file)); return; }
    const QJsonObject draft = QJsonDocument::fromJson(fh.readAll()).object();
    mockShop_ = true;
    struct S { const char* sku; const char* kind; int price; bool stack; };
    const S seed[] = {{"item_haste", "item", 35, true}, {"item_slow", "item", 40, true}, {"item_obscure", "item", 45, true},
                      {"neon", "theme", 100, false}, {"ocean", "theme", 180, false}, {"sunset", "theme", 180, false}};
    QJsonArray items;
    for (const S& i : seed) {
        const QJsonObject loc = draft.value(QLatin1String(i.sku)).toObject();
        const QJsonObject tw = loc.value(QStringLiteral("zh-TW")).toObject();
        items.append(QJsonObject{{"sku", QLatin1String(i.sku)}, {"name", tw.value(QStringLiteral("name")).toString(QLatin1String(i.sku))},
                                 {"kind", QLatin1String(i.kind)}, {"price", i.price}, {"currency", "coins"}, {"stackable", i.stack},
                                 {"description", tw.value(QStringLiteral("description")).toString()}, {"localized", loc}});
    }
    auto rule = [](const char* sku, int id, const char* kind, int cd, int dur, const char* target) {
        return QJsonObject{{"sku", QLatin1String(sku)}, {"itemId", id}, {"kind", QLatin1String(kind)}, {"cooldownFrames", cd},
                           {"durationFrames", dur}, {"target", QLatin1String(target)}};
    };
    const QJsonObject rules{{"rulesVersion", "bc-rules-1"},
                            {"items", QJsonArray{rule("item_haste", 1, "gravity_up", 600, 300, "opponent"),
                                                 rule("item_slow", 2, "gravity_down", 900, 300, "self"),
                                                 rule("item_obscure", 3, "preview_hide", 600, 240, "opponent")}}};
    onText(QString::fromUtf8(QJsonDocument(QJsonObject{{"t", "shop_catalog"}, {"items", items}, {"rules", rules}})
                                 .toJson(QJsonDocument::Compact)));
}
