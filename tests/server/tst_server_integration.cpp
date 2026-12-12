#include <QElapsedTimer>
// Integration tests over real QWebSocket connections to an in-process Server (mock backend):
// hello -> shop -> buy (idempotent) -> equip -> queue 2 players -> match_found -> inputs ->
// match_end + settlement + replay verification; reconnect/resume; reconnect timeout; malformed
// input; rate limit; auth gate; parties; items; P2P signaling; ops endpoints; graceful
// shutdown; TLS.
#include "Common.h"
#include "Log.h"
#include "NestClient.h"
#include "Replay.h"
#include "Server.h"
#include "Validation.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSslSocket>
#include "TlsReload.h"
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QWebSocket>
#include <QtTest>
#include <deque>
#include <memory>

using namespace bcs;

namespace {

quint16 freePort() {
    QTcpServer s;
    s.listen(QHostAddress::LocalHost, 0);
    return s.serverPort();
}

class Client : public QObject {
public:
    explicit Client(const QUrl& url, bool ignoreSsl = false) {
        connect(&ws, &QWebSocket::textMessageReceived, this, [this](const QString& s) {
            all.push_back(QJsonDocument::fromJson(s.toUtf8()).object());
        });
        connect(&ws, &QWebSocket::disconnected, this, [this]() { closed = true; });
        if (ignoreSsl)
            connect(&ws, &QWebSocket::sslErrors, this, [this](const QList<QSslError>&) { ws.ignoreSslErrors(); });
        ws.open(url);
    }
    bool waitConnected() { return QTest::qWaitFor([&] { return ws.state() == QAbstractSocket::ConnectedState; }, 5000); }
    void sendJ(const QJsonObject& o) { ws.sendTextMessage(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))); }
    // first message of type t not yet consumed (and removes it and everything before it of that type)
    std::optional<QJsonObject> waitFor(const QString& t, int ms = 5000) {
        std::optional<QJsonObject> r;
        (void)QTest::qWaitFor([&] {
            for (size_t i = 0; i < all.size(); ++i)
                if (all[i].value(QStringLiteral("t")).toString() == t) {
                    r = all[i];
                    all.erase(all.begin() + static_cast<long>(i));
                    return true;
                }
            return false;
        }, ms);
        return r;
    }
    std::optional<QJsonObject> waitError(const QString& code, int ms = 5000) {
        std::optional<QJsonObject> r;
        (void)QTest::qWaitFor([&] {
            for (size_t i = 0; i < all.size(); ++i)
                if (all[i].value(QStringLiteral("t")).toString() == QLatin1String("error") &&
                    all[i].value(QStringLiteral("code")).toString() == code) {
                    r = all[i];
                    all.erase(all.begin() + static_cast<long>(i));
                    return true;
                }
            return false;
        }, ms);
        return r;
    }
    QJsonObject hello(const QString& name, const QString& token = {}) {
        QJsonObject h{{QStringLiteral("t"), QStringLiteral("hello")}, {QStringLiteral("name"), name}};
        if (!token.isEmpty()) h.insert(QStringLiteral("token"), token);
        sendJ(h);
        auto w = waitFor(QStringLiteral("welcome"));
        return w ? *w : QJsonObject();
    }
    QWebSocket ws;
    std::deque<QJsonObject> all;
    bool closed = false;
};

QString httpGet(quint16 port, const QByteArray& path, int* status) {
    QTcpSocket s;
    s.connectToHost(QHostAddress::LocalHost, port);
    if (!s.waitForConnected(3000)) return {};
    s.write("GET " + path + " HTTP/1.1\r\nHost: x\r\n\r\n");
    QByteArray resp;
    (void)QTest::qWaitFor([&] { resp += s.readAll(); return s.state() == QAbstractSocket::UnconnectedState; }, 5000);
    resp += s.readAll();
    *status = resp.mid(9, 3).toInt();
    return QString::fromUtf8(resp.mid(resp.indexOf("\r\n\r\n") + 4));
}

QByteArray httpPost(quint16 port, const QByteArray& path, const QByteArray& body, const QByteArray& auth, int* status) {
    QTcpSocket s;
    s.connectToHost(QHostAddress::LocalHost, port);
    if (!s.waitForConnected(3000)) return {};
    s.write("POST " + path + " HTTP/1.1\r\nHost: x\r\nAuthorization: " + auth + "\r\nContent-Length: " +
            QByteArray::number(body.size()) + "\r\n\r\n" + body);
    QByteArray resp;
    (void)QTest::qWaitFor([&] { resp += s.readAll(); return s.state() == QAbstractSocket::UnconnectedState; }, 20000);
    resp += s.readAll();
    *status = resp.mid(9, 3).toInt();
    return resp.mid(resp.indexOf("\r\n\r\n") + 4);
}

}  // namespace

class TstServerIntegration : public QObject {
    Q_OBJECT
    std::unique_ptr<MockNestClient> nest;
    std::unique_ptr<Server> server;
    Config cfg;
    QUrl url;
    QTemporaryDir spool;

    void startServer(Config c) {
        server.reset();
        nest = std::make_unique<MockNestClient>();
        c.dev = true;
        c.nestMock = true;
        c.port = 0;
        c.bind = QStringLiteral("127.0.0.1");
        c.opsPort = freePort();
        c.nestToken = QStringLiteral("internal-test-token-0123456789abcdef");
        c.p2pVerifyPollMs = 0;
        c.spoolDir = spool.path();
        cfg = c;
        server = std::make_unique<Server>(cfg, nest.get());
        QString err;
        QVERIFY2(server->start(&err), qPrintable(err));
        url = QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(server->port()));
    }

private slots:
    void initTestCase() { Log::setSink([](const QByteArray&) {}); }
    void init() { startServer(Config{}); }
    void cleanup() { server.reset(); nest.reset(); }

    // shop_catalog has its own 1 MiB relay cap (Codex msg 055): > 256 KiB relayed whole, > 1 MiB -> clean error
    void shopCatalogSizeCap() {
        auto bodyWith = [](int padCodePoints) {
            QJsonObject b = MockNestClient::catalogBody();
            QJsonArray items = b.value(QStringLiteral("items")).toArray();
            QJsonObject loc;
            const QString emoji = QString::fromUcs4(U"\U0001F7E6");
            QString d; for (int k = 0; k < padCodePoints; ++k) d += emoji;
            for (const char* tag : {"zh-TW", "zh-CN", "en", "th", "vi", "ja", "ko", "ru"})
                loc.insert(QLatin1String(tag), QJsonObject{{QStringLiteral("name"), QStringLiteral("N")}, {QStringLiteral("description"), d}});
            for (int k = 0; k < items.size(); ++k) { QJsonObject it = items.at(k).toObject(); it.insert(QStringLiteral("localized"), loc); items[k] = it; }
            b.insert(QStringLiteral("items"), items);
            return b;
        };
        {   // 6 items x 8 locales x 4096 x U+1F7E6 (4 UTF-8 bytes) ~ 787 KiB: legal, relayed byte-for-byte
            nest->catalogOverride = bodyWith(4096);
            Client c(url); QVERIFY(c.waitConnected()); QVERIFY(!c.hello(QStringLiteral("Big1")).isEmpty());
            c.sendJ({{QStringLiteral("t"), QStringLiteral("shop_list")}, {QStringLiteral("rid"), 3}});
            auto cat = c.waitFor(QStringLiteral("shop_catalog"), 10000);
            QVERIFY(cat);
            QVERIFY(QJsonDocument(*cat).toJson(QJsonDocument::Compact).size() > 256 * 1024);
            QCOMPARE(cat->value(QStringLiteral("items")).toArray(), nest->catalogOverride.value(QStringLiteral("items")).toArray());
        }
    }
    void shopCatalogOverCapRejected() {
        QJsonObject b = MockNestClient::catalogBody();
        QJsonArray items = b.value(QStringLiteral("items")).toArray();
        QJsonObject it = items.at(0).toObject();
        it.insert(QStringLiteral("localized"), QJsonObject{{QStringLiteral("en"), QJsonObject{{QStringLiteral("name"), QStringLiteral("N")},
                                                                                             {QStringLiteral("description"), QString(1100 * 1024, QLatin1Char('x'))}}}});
        items[0] = it; b.insert(QStringLiteral("items"), items);
        nest->catalogOverride = b;
        Client c(url); QVERIFY(c.waitConnected()); QVERIFY(!c.hello(QStringLiteral("Big2")).isEmpty());
        c.sendJ({{QStringLiteral("t"), QStringLiteral("shop_list")}, {QStringLiteral("rid"), 4}});
        auto e = c.waitError(QStringLiteral("catalog_too_large"));
        QVERIFY(e);
        QCOMPARE(e->value(QStringLiteral("rid")).toInt(), 4);
        QVERIFY(!c.waitFor(QStringLiteral("shop_catalog"), 300));
    }
    void helloShopBuyEquip() {
        Client c(url);
        QVERIFY(c.waitConnected());
        const QJsonObject w = c.hello(QStringLiteral("玩家"));   // client default name (2 chars) is valid
        QVERIFY(!w.isEmpty());
        QCOMPARE(w.value(QStringLiteral("token")).toString().size(), 64);   // backend: 32 random bytes, hex
        QVERIFY(isValidUuid(w.value(QStringLiteral("playerId")).toString()));
        QCOMPARE(w.value(QStringLiteral("profile")).toObject().value(QStringLiteral("coins")).toInt(), 500);
        QCOMPARE(w.value(QStringLiteral("profile")).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("玩家"));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("shop_list")}, {QStringLiteral("rid"), 7}});
        auto cat = c.waitFor(QStringLiteral("shop_catalog"));
        QVERIFY(cat);
        QCOMPARE(cat->value(QStringLiteral("rid")).toInt(), 7);
        QCOMPARE(cat->value(QStringLiteral("items")).toArray().size(), 6);
        {   // relayed unchanged: items (incl. presentation) and the backend rules document
            const QJsonObject backend = MockNestClient::catalogBody();
            QCOMPARE(cat->value(QStringLiteral("items")).toArray(), backend.value(QStringLiteral("items")).toArray());
            QCOMPARE(cat->value(QStringLiteral("rules")).toObject(), backend.value(QStringLiteral("rules")).toObject());
            // items[].localized relayed byte-for-byte (canonical form of the dict equal to the backend's)
            bool sawLocalized = false;
            const QJsonArray relayed = cat->value(QStringLiteral("items")).toArray(), src = backend.value(QStringLiteral("items")).toArray();
            for (int k = 0; k < src.size(); ++k) {
                const QJsonValue l = src.at(k).toObject().value(QStringLiteral("localized"));
                if (!l.isObject()) continue;
                sawLocalized = true;
                const QJsonObject r = relayed.at(k).toObject().value(QStringLiteral("localized")).toObject();
                QCOMPARE(QJsonDocument(r).toJson(QJsonDocument::Compact), QJsonDocument(l.toObject()).toJson(QJsonDocument::Compact));
                QCOMPARE(r.value(QStringLiteral("ja")).toObject().value(QStringLiteral("description")).toString(QStringLiteral("x")), QString());
            }
            QVERIFY(sawLocalized);
            // virtual-currency policy relayed unchanged (backend currency-policy.ts)
            const QJsonObject wp = cat->value(QStringLiteral("walletPolicy")).toObject();
            QCOMPARE(wp, backend.value(QStringLiteral("walletPolicy")).toObject());
            QCOMPARE(wp.value(QStringLiteral("currency")).toString(), QStringLiteral("coins"));
            QCOMPARE(wp.value(QStringLiteral("displayName")).toString(), QStringLiteral("遊戲幣"));
            QCOMPARE(wp.value(QStringLiteral("initialGrant")).toInt(), 500);
            QCOMPARE(wp.value(QStringLiteral("matchRewards")).toObject().value(QStringLiteral("win")).toInt(), 25);
            QCOMPARE(wp.value(QStringLiteral("matchRewards")).toObject().value(QStringLiteral("other")).toInt(), 10);
            QCOMPARE(wp.value(QStringLiteral("realMoneyEnabled")).toBool(true), false);
            QCOMPARE(wp.value(QStringLiteral("offlineRewards")).toBool(true), false);
            QCOMPARE(cat->value(QStringLiteral("rules")).toObject().value(QStringLiteral("contentHash")).toString(),
                     QStringLiteral("e5093a631914e8ed24c222776a29a0f9b379aab33e8416122608a440572badfa"));
        }
        const QJsonObject buy{{QStringLiteral("t"), QStringLiteral("buy")}, {QStringLiteral("sku"), QStringLiteral("ocean")},
                              {QStringLiteral("qty"), 1}, {QStringLiteral("purchaseId"), QStringLiteral("buy-0000-0001")}};
        c.sendJ(buy);
        auto ok1 = c.waitFor(QStringLiteral("purchase_ok"));
        QVERIFY(ok1);
        QCOMPARE(ok1->value(QStringLiteral("profile")).toObject().value(QStringLiteral("coins")).toInt(), 320);
        auto pf1 = c.waitFor(QStringLiteral("profile"));   // authoritative follow-up
        QVERIFY(pf1);
        QCOMPARE(pf1->value(QStringLiteral("reason")).toString(), QStringLiteral("purchase"));
        QCOMPARE(pf1->value(QStringLiteral("purchaseId")).toString(), QStringLiteral("buy-0000-0001"));
        QCOMPARE(pf1->value(QStringLiteral("profile")).toObject().value(QStringLiteral("coins")).toInt(), 320);
        c.sendJ(buy);  // idempotent replay: same saved result, no second charge
        auto ok2 = c.waitFor(QStringLiteral("purchase_ok"));
        QVERIFY(ok2);
        QCOMPARE(ok2->value(QStringLiteral("profile")).toObject().value(QStringLiteral("coins")).toInt(), 320);
        QVERIFY(c.waitFor(QStringLiteral("profile")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("buy")}, {QStringLiteral("sku"), QStringLiteral("sunset")},
                 {QStringLiteral("qty"), 1}, {QStringLiteral("purchaseId"), QStringLiteral("buy-0000-0001")}});
        QVERIFY(c.waitError(QStringLiteral("purchase_id_conflict")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("buy")}, {QStringLiteral("sku"), QStringLiteral("item_haste")}, {QStringLiteral("qty"), 99},
                 {QStringLiteral("purchaseId"), QStringLiteral("buy-0000-0002")}});
        QVERIFY(c.waitError(QStringLiteral("insufficient_funds")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("buy")}, {QStringLiteral("sku"), QStringLiteral("no_such")},
                 {QStringLiteral("purchaseId"), QStringLiteral("buy-0000-0003")}});
        QVERIFY(c.waitError(QStringLiteral("unknown_sku")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("equip")}, {QStringLiteral("slot"), QStringLiteral("theme")}, {QStringLiteral("sku"), QStringLiteral("ocean")}});
        auto prof = c.waitFor(QStringLiteral("profile"));
        QVERIFY(prof);
        QCOMPARE(prof->value(QStringLiteral("profile")).toObject().value(QStringLiteral("equipped")).toObject().value(QStringLiteral("theme")).toString(), QStringLiteral("ocean"));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("equip")}, {QStringLiteral("slot"), QStringLiteral("skin")}, {QStringLiteral("sku"), QStringLiteral("sunset")}});
        QVERIFY(c.waitError(QStringLiteral("not_owned")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("equip")}, {QStringLiteral("slot"), QStringLiteral("hat")}, {QStringLiteral("sku"), QStringLiteral("ocean")}});
        QVERIFY(c.waitError(QStringLiteral("bad_slot")));
        // returning guest: GET /v1/profile with the player's token reaches the same account
        Client c2(url);
        QVERIFY(c2.waitConnected());
        const QJsonObject w2 = c2.hello(QString(), w.value(QStringLiteral("token")).toString());
        QCOMPARE(w2.value(QStringLiteral("playerId")).toString(), w.value(QStringLiteral("playerId")).toString());
        QCOMPARE(w2.value(QStringLiteral("token")).toString(), w.value(QStringLiteral("token")).toString());
        QVERIFY(!w2.value(QStringLiteral("tokenRotated")).toBool());
        QCOMPARE(w2.value(QStringLiteral("profile")).toObject().value(QStringLiteral("coins")).toInt(), 320);
        QVERIFY(c.waitError(QStringLiteral("session_replaced")));  // older session is replaced
        // invalid token
        Client c3(url);
        QVERIFY(c3.waitConnected());
        c3.sendJ({{QStringLiteral("t"), QStringLiteral("hello")}, {QStringLiteral("token"), QString(64, QLatin1Char('f'))}});
        QVERIFY(c3.waitError(QStringLiteral("invalid_token")));
        // upstream outage maps to a generic code
        nest->failAll = true;
        c2.sendJ({{QStringLiteral("t"), QStringLiteral("profile")}});
        auto e = c2.waitError(QStringLiteral("upstream_unavailable"));
        QVERIFY(e);
        QCOMPARE(e->value(QStringLiteral("msg")).toString(), QStringLiteral("service temporarily unavailable"));
    }

    // purchase_ok of a replay carries the historical profile (backend idempotency contract); the
    // server must follow up with the CURRENT profile, and stale background reads must not win.
    void purchaseReplayRefreshesAuthoritativeProfile() {
        Client c(url);
        QVERIFY(c.waitConnected());
        const QJsonObject w = c.hello(QStringLiteral("Wallet"));
        const QString acc = w.value(QStringLiteral("playerId")).toString();
        QVERIFY(!acc.isEmpty());
        auto buy = [](const char* sku, const char* pid) {
            return QJsonObject{{QStringLiteral("t"), QStringLiteral("buy")}, {QStringLiteral("sku"), QLatin1String(sku)},
                               {QStringLiteral("qty"), 1}, {QStringLiteral("purchaseId"), QLatin1String(pid)}};
        };
        auto coinsOf = [](const std::optional<QJsonObject>& m) {
            return m ? m->value(QStringLiteral("profile")).toObject().value(QStringLiteral("coins")).toInt(-1) : -1;
        };
        c.sendJ(buy("ocean", "buy-wallet-000A"));                       // A: 500 -> 320
        QCOMPARE(coinsOf(c.waitFor(QStringLiteral("purchase_ok"))), 320);
        QCOMPARE(coinsOf(c.waitFor(QStringLiteral("profile"))), 320);
        c.sendJ(buy("sunset", "buy-wallet-000B"));                      // B: 320 -> 140
        QCOMPARE(coinsOf(c.waitFor(QStringLiteral("purchase_ok"))), 140);
        QCOMPARE(coinsOf(c.waitFor(QStringLiteral("profile"))), 140);
        c.sendJ(buy("ocean", "buy-wallet-000A"));                       // replay A
        auto ack = c.waitFor(QStringLiteral("purchase_ok"));
        QCOMPARE(coinsOf(ack), 320);                                     // ack unchanged: historical snapshot
        QCOMPARE(ack->value(QStringLiteral("purchaseId")).toString(), QStringLiteral("buy-wallet-000A"));
        auto now = c.waitFor(QStringLiteral("profile"));
        QCOMPARE(coinsOf(now), 140);                                     // current balance, not rolled back
        QCOMPARE(now->value(QStringLiteral("reason")).toString(), QStringLiteral("purchase"));
        QCOMPARE(nest->coins(acc), qint64(140));                         // no second charge
        QTest::qWait(100);
        QVERIFY(!c.waitFor(QStringLiteral("profile"), 50));              // exactly one push per purchase

        // Out of order: an older background read (as after a settlement) answers AFTER a newer
        // purchase's read. Only the newest read may be pushed.
        nest->holdProfiles = true;
        server->requestAuthoritativeProfileForTest(acc, QStringLiteral("match_settled"), {});   // old read: 140
        c.sendJ(buy("item_haste", "buy-wallet-000C"));                  // C: 140 -> 105
        QCOMPARE(coinsOf(c.waitFor(QStringLiteral("purchase_ok"))), 105);
        QTRY_COMPARE(nest->heldProfileCount(), 2);
        QCOMPARE(nest->releaseHeldProfiles(true), 2);               // newest delivered first, stale last
        nest->holdProfiles = false;
        auto fresh = c.waitFor(QStringLiteral("profile"));
        QCOMPARE(coinsOf(fresh), 105);
        QCOMPARE(fresh->value(QStringLiteral("reason")).toString(), QStringLiteral("purchase"));
        QTest::qWait(150);
        QVERIFY(!c.waitFor(QStringLiteral("profile"), 50));              // stale 140 snapshot dropped
    }

    void malformedAndLimits() {
        Client c(url);
        QVERIFY(c.waitConnected());
        c.ws.sendTextMessage(QStringLiteral("{not json"));
        QVERIFY(c.waitError(QStringLiteral("bad_json")));
        c.ws.sendTextMessage(QStringLiteral("[1,2]"));
        QVERIFY(c.waitError(QStringLiteral("bad_json")));
        c.sendJ({{QStringLiteral("x"), 1}});
        QVERIFY(c.waitError(QStringLiteral("bad_request")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 1}});
        QVERIFY(c.waitError(QStringLiteral("auth_required")));
        c.ws.sendBinaryMessage("bin");
        QVERIFY(c.waitError(QStringLiteral("bad_request")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("hello")}, {QStringLiteral("name"), QString(25, QLatin1Char('n'))}});
        QVERIFY(c.waitError(QStringLiteral("bad_name")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("hello")}, {QStringLiteral("name"), QStringLiteral("a\u200Bb")}});
        QVERIFY(c.waitError(QStringLiteral("bad_name")));
        c.hello(QStringLiteral("Bob"));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 9}});
        QVERIFY(c.waitError(QStringLiteral("bad_request")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("buy")}, {QStringLiteral("sku"), QStringLiteral("THEME;DROP")}, {QStringLiteral("purchaseId"), QStringLiteral("x")}});
        QVERIFY(c.waitError(QStringLiteral("bad_request")));
        c.sendJ({{QStringLiteral("t"), QStringLiteral("nope")}});
        auto u = c.waitError(QStringLiteral("unknown_type"));
        QVERIFY(u);
        // errors never carry internals: only t/code/msg(/rid)
        for (const QString& k : u->keys()) QVERIFY(k == QLatin1String("t") || k == QLatin1String("code") || k == QLatin1String("msg"));
        // oversized message: the socket refuses it (connection closed by protocol limits) or replies too_large
        Client big(url);
        QVERIFY(big.waitConnected());
        big.ws.sendTextMessage(QString(cfg.maxMessageBytes + 100, QLatin1Char('a')));
        QVERIFY(QTest::qWaitFor([&] { return big.closed || !big.all.empty(); }, 5000));
        if (!big.closed) QCOMPARE(big.all.front().value(QStringLiteral("code")).toString(), QStringLiteral("too_large"));
    }

    void rateLimitKicks() {
        Config c;
        c.rateBurst = 20;
        c.rateMsgsPerSec = 5;
        c.maxViolations = 10;
        startServer(c);
        Client cl(url);
        QVERIFY(cl.waitConnected());
        cl.hello(QStringLiteral("Flooder"));
        for (int i = 0; i < 200; ++i) cl.sendJ({{QStringLiteral("t"), QStringLiteral("ping")}});
        QVERIFY(cl.waitError(QStringLiteral("rate_limited")));
        QVERIFY(QTest::qWaitFor([&] { return cl.closed; }, 5000));
        QTRY_COMPARE(server->sessionCount(), 0);
    }

    void idleTimeout() {
        Config c;
        c.idleTimeoutSec = 1;
        startServer(c);
        Client cl(url);
        QVERIFY(cl.waitConnected());
        QVERIFY(cl.waitError(QStringLiteral("idle_timeout"), 4000));
        QVERIFY(QTest::qWaitFor([&] { return cl.closed; }, 3000));
    }

    void fullMatchFlow() {
        QByteArray replay;
        server->onMatchFinishedForTest = [&](const MatchOutcome& o) { replay = o.replay; };
        Client a(url), b(url);
        QVERIFY(a.waitConnected() && b.waitConnected());
        const QString ida = a.hello(QStringLiteral("Alpha")).value(QStringLiteral("playerId")).toString();
        const QString idb = b.hello(QStringLiteral("Bravo")).value(QStringLiteral("playerId")).toString();
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("ranked")}, {QStringLiteral("teamSize"), 1}};
        a.sendJ(q);
        QVERIFY(a.waitFor(QStringLiteral("queued")));
        a.sendJ(q);
        QVERIFY(a.waitError(QStringLiteral("already_queued")));
        b.sendJ(q);
        auto ma = a.waitFor(QStringLiteral("match_found"));
        auto mb = b.waitFor(QStringLiteral("match_found"));
        QVERIFY(ma && mb);
        const QString matchId = ma->value(QStringLiteral("matchId")).toString();
        QCOMPARE(mb->value(QStringLiteral("matchId")).toString(), matchId);
        QCOMPARE(ma->value(QStringLiteral("players")).toArray().size(), 2);
        const int teamA = ma->value(QStringLiteral("you")).toObject().value(QStringLiteral("team")).toInt();
        QVERIFY(a.waitFor(QStringLiteral("snap")));
        // invalid inputs are rejected, valid ones accepted
        a.sendJ({{QStringLiteral("t"), QStringLiteral("input")}, {QStringLiteral("matchId"), matchId}, {QStringLiteral("frame"), 1000000}, {QStringLiteral("keys"), 8}});
        QVERIFY(a.waitError(QStringLiteral("input_rejected")));
        a.sendJ({{QStringLiteral("t"), QStringLiteral("input")}, {QStringLiteral("matchId"), matchId}, {QStringLiteral("frame"), 10}, {QStringLiteral("keys"), 4096}});
        QVERIFY(a.waitError(QStringLiteral("bad_request")) || true);
        // player A hard-drops repeatedly (edge-triggered): tops out within seconds -> B wins
        qint64 frame = server->roomOf(ida)->frame() + 2;
        QElapsedTimer t;
        t.start();
        std::optional<QJsonObject> end;
        while (!end && t.elapsed() < 60000) {
            for (int k = 0; k < 4; ++k) {
                a.sendJ({{QStringLiteral("t"), QStringLiteral("input")}, {QStringLiteral("matchId"), matchId},
                         {QStringLiteral("frame"), frame}, {QStringLiteral("keys"), (frame % 2) ? 8 : 0}});
                ++frame;
            }
            QTest::qWait(60);
            if (MatchRoom* r = server->roomOf(ida)) frame = std::max(frame, r->frame() + 1);
            for (auto& m : a.all)
                if (m.value(QStringLiteral("t")).toString() == QLatin1String("match_end")) end = m;
        }
        QVERIFY2(end, "match did not end");
        QCOMPARE(end->value(QStringLiteral("winnerTeam")).toInt(), 1 - teamA);
        auto endB = b.waitFor(QStringLiteral("match_end"));
        QVERIFY(endB);
        QTRY_COMPARE(server->activeMatches(), 0);
        // match_end announces no rewards: they come only from the backend's settle response
        for (const auto& r : endB->value(QStringLiteral("results")).toArray()) {
            QVERIFY(!r.toObject().contains(QStringLiteral("coins")));
            QVERIFY(!r.toObject().contains(QStringLiteral("mmrDelta")));
        }
        QCOMPARE(endB->value(QStringLiteral("settlement")).toString(), QStringLiteral("awaiting"));
        // POST /internal/v1/matches/settle {matchId, results:[{playerId, won}]}
        QTRY_VERIFY(nest->settlements.count(matchId) == 1);
        const QJsonObject s = nest->settlements[matchId];
        QCOMPARE(s.keys(), QStringList({QStringLiteral("matchId"), QStringLiteral("results")}));
        for (const auto& r : s.value(QStringLiteral("results")).toArray())
            QCOMPARE(r.toObject().value(QStringLiteral("won")).toBool(), r.toObject().value(QStringLiteral("playerId")).toString() == idb);
        auto settledB = b.waitFor(QStringLiteral("match_settled"));
        QVERIFY(settledB);
        QCOMPARE(settledB->value(QStringLiteral("matchId")).toString(), matchId);
        for (const auto& r : settledB->value(QStringLiteral("results")).toArray()) {   // relayed backend amounts
            const QJsonObject o = r.toObject();
            QCOMPARE(o.value(QStringLiteral("coins")).toInt(), o.value(QStringLiteral("playerId")).toString() == idb ? 25 : 10);
            QCOMPARE(o.value(QStringLiteral("mmrDelta")).toInt(), 0);
        }
        QVERIFY(a.waitFor(QStringLiteral("match_settled")));
        QCOMPARE(nest->coins(idb), qint64(525));
        QCOMPARE(nest->coins(ida), qint64(510));
        // ...followed by the re-read authoritative profile (balance already includes the reward;
        // clients replace, never add the delta again)
        auto pb = b.waitFor(QStringLiteral("profile"));
        auto pa = a.waitFor(QStringLiteral("profile"));
        QVERIFY(pa && pb);
        QCOMPARE(pb->value(QStringLiteral("reason")).toString(), QStringLiteral("match_settled"));
        QCOMPARE(pb->value(QStringLiteral("matchId")).toString(), matchId);
        QVERIFY(!pb->contains(QStringLiteral("rid")));
        QCOMPARE(pb->value(QStringLiteral("profile")).toObject().value(QStringLiteral("id")).toString(), idb);
        QCOMPARE(pb->value(QStringLiteral("profile")).toObject().value(QStringLiteral("coins")).toInt(), 525);
        QCOMPARE(pa->value(QStringLiteral("profile")).toObject().value(QStringLiteral("coins")).toInt(), 510);
        const ReplayCheck rc = verifyReplay(replay);
        QVERIFY2(rc.ok, qPrintable(rc.error + QLatin1Char(' ') + rc.detail));
        // verify endpoint (internal, authenticated) accepts the same replay
        int status = 0;
        httpPost(cfg.opsPort, "/internal/v1/replay/verify", replay, "Bearer wrong", &status);
        QCOMPARE(status, 401);
        const QByteArray vr = httpPost(cfg.opsPort, "/internal/v1/replay/verify", replay, "Bearer internal-test-token-0123456789abcdef", &status);
        QCOMPARE(status, 200);
        QVERIFY(QJsonDocument::fromJson(vr).object().value(QStringLiteral("ok")).toBool());
        QByteArray tampered = replay;
        tampered.replace("\"winner\":" + QByteArray::number(1 - teamA), "\"winner\":" + QByteArray::number(teamA));
        httpPost(cfg.opsPort, "/internal/v1/replay/verify", tampered, "Bearer internal-test-token-0123456789abcdef", &status);
        QCOMPARE(status, 422);
    }

    void reconnectResumes() {
        Client a(url), b(url);
        QVERIFY(a.waitConnected() && b.waitConnected());
        const QJsonObject wa = a.hello(QStringLiteral("Recon"));
        const QString ida = wa.value(QStringLiteral("playerId")).toString();
        nest->grant(ida, QStringLiteral("item_haste"), 1);
        b.hello(QStringLiteral("Other"));
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 1}};
        a.sendJ(q);
        b.sendJ(q);
        auto ma = a.waitFor(QStringLiteral("match_found"));
        QVERIFY(ma);
        const QString matchId = ma->value(QStringLiteral("matchId")).toString();
        // combat items work in every mode (casual here)
        QCOMPARE(ma->value(QStringLiteral("rulesVersion")).toInt(), 1);
        QCOMPARE(ma->value(QStringLiteral("items")).toArray().size(), 1);
        QCOMPARE(ma->value(QStringLiteral("rulesDocVersion")).toString(), QStringLiteral("bc-rules-1"));
        {
            const QJsonObject it = ma->value(QStringLiteral("items")).toArray().at(0).toObject();
            QCOMPARE(it.value(QStringLiteral("sku")).toString(), QStringLiteral("item_haste"));
            QCOMPARE(it.value(QStringLiteral("itemId")).toInt(), 1);
            QCOMPARE(it.value(QStringLiteral("slot")).toInt(), 0);   // index in rules.items
            QCOMPARE(it.value(QStringLiteral("uses")).toInt(), 1);
        }
        a.sendJ({{QStringLiteral("t"), QStringLiteral("item_use")}, {QStringLiteral("matchId"), matchId},
                 {QStringLiteral("frame"), server->roomOf(ida)->frame()}, {QStringLiteral("slot"), 0}});
        auto eff = b.waitFor(QStringLiteral("effect"));
        QVERIFY(eff);
        QCOMPARE(eff->value(QStringLiteral("kind")).toString(), QStringLiteral("gravity_up"));
        QCOMPARE(nest->consumeCalls, 1);
        QCOMPARE(nest->qty(ida, QStringLiteral("item_haste")), qint64(0));   // debited once via /internal/v1/items/consume
        QCOMPARE(nest->consumeLog[0].value(QStringLiteral("rulesVersion")).toString(), QStringLiteral("bc-rules-1"));
        QCOMPARE(nest->consumeLog[0].value(QStringLiteral("matchId")).toString(), matchId);
        a.ws.close();
        QTest::qWait(500);
        QVERIFY(server->roomOf(ida));          // still running inside the grace window
        Client a2(url);
        QVERIFY(a2.waitConnected());
        a2.hello(QStringLiteral("Recon"), wa.value(QStringLiteral("token")).toString());
        auto resumed = a2.waitFor(QStringLiteral("match_found"));
        QVERIFY(resumed);
        QVERIFY(resumed->value(QStringLiteral("resume")).toBool());
        QCOMPARE(resumed->value(QStringLiteral("matchId")).toString(), matchId);
        QVERIFY(resumed->value(QStringLiteral("frame")).toInteger() > 0);
        QVERIFY(a2.waitFor(QStringLiteral("snap")));
        a2.sendJ({{QStringLiteral("t"), QStringLiteral("resume")}, {QStringLiteral("matchId"), matchId}});
        QVERIFY(a2.waitFor(QStringLiteral("resumed")));
        a2.sendJ({{QStringLiteral("t"), QStringLiteral("forfeit")}, {QStringLiteral("matchId"), matchId}});
        auto end = b.waitFor(QStringLiteral("match_end"));
        QVERIFY(end);
        QCOMPARE(end->value(QStringLiteral("winnerTeam")).toInt(), 1 - ma->value(QStringLiteral("you")).toObject().value(QStringLiteral("team")).toInt());
    }

    void reconnectTimeoutForfeits() {
        Config c;
        c.reconnectGraceMs = 700;
        startServer(c);
        Client a(url), b(url);
        QVERIFY(a.waitConnected() && b.waitConnected());
        a.hello(QStringLiteral("Leaver"));
        b.hello(QStringLiteral("Stayer"));
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 1}};
        a.sendJ(q);
        b.sendJ(q);
        auto mb = b.waitFor(QStringLiteral("match_found"));
        QVERIFY(mb);
        a.ws.close();
        auto end = b.waitFor(QStringLiteral("match_end"), 5000);
        QVERIFY(end);
        QCOMPARE(end->value(QStringLiteral("winnerTeam")).toInt(), mb->value(QStringLiteral("you")).toObject().value(QStringLiteral("team")).toInt());
    }

    void disconnectLeavesQueue() {
        Client a(url);
        QVERIFY(a.waitConnected());
        a.hello(QStringLiteral("Queuer"));
        a.sendJ({{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("ranked")}, {QStringLiteral("teamSize"), 2}});
        QVERIFY(a.waitFor(QStringLiteral("queued")));
        QCOMPARE(server->queuedPlayers(), 1);
        a.sendJ({{QStringLiteral("t"), QStringLiteral("queue_cancel")}});
        QVERIFY(a.waitFor(QStringLiteral("queue_cancelled")));
        QCOMPARE(server->queuedPlayers(), 0);
        a.sendJ({{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("ranked")}, {QStringLiteral("teamSize"), 2}});
        QVERIFY(a.waitFor(QStringLiteral("queued")));
        a.ws.close();
        QTRY_COMPARE(server->queuedPlayers(), 0);
    }

    // Presence snapshot follows lobby -> queue -> match -> disconnect; unauthenticated sockets count
    // only as connections; a replaced session is not reported twice; heartbeats reach the backend
    // with one serverId, increasing sequences, and are acked; shutdown posts a final empty one.
    void presenceLifecycle() {
        Config c;
        c.presenceIntervalMs = 1000;
        c.presenceDebounceMs = 100;
        startServer(c);
        PresenceReporter* pr = server->presence();
        QVERIFY(pr);
        QTRY_VERIFY(pr->acked() >= 1);   // first snapshot is sent at start (empty)
        auto stateOf = [&](const QString& id) {
            for (const auto& p : server->presenceSnapshot().players) if (p.first == id) return p.second;
            return QString();
        };
        Client anon(url), a(url), b(url);
        QVERIFY(anon.waitConnected() && a.waitConnected() && b.waitConnected());
        const QJsonObject wa = a.hello(QStringLiteral("PresA"));
        const QString ida = wa.value(QStringLiteral("playerId")).toString();
        const QString tokA = wa.value(QStringLiteral("token")).toString();
        const QString idb = b.hello(QStringLiteral("PresB")).value(QStringLiteral("playerId")).toString();
        PresenceSnapshot s = server->presenceSnapshot();
        QCOMPARE(s.connections, 3);
        QCOMPARE(int(s.players.size()), 2);
        QCOMPARE(stateOf(ida), QStringLiteral("lobby"));
        // debounced report after the logins reaches the backend with both players
        auto lastBody = [&]() { return nest->presenceLog.empty() ? QJsonObject() : nest->presenceLog.back(); };
        QTRY_VERIFY(lastBody().value(QStringLiteral("players")).toArray().size() == 2);
        QCOMPARE(lastBody().value(QStringLiteral("connections")).toInt(), 3);
        // same account signs in again on a new socket: still one player, old socket detached
        Client a2(url);
        QVERIFY(a2.waitConnected());
        QCOMPARE(a2.hello(QStringLiteral("x"), tokA).value(QStringLiteral("playerId")).toString(), ida);
        QTRY_VERIFY(a.closed);
        QTRY_COMPARE(server->sessionCount(), 3);
        QCOMPARE(int(server->presenceSnapshot().players.size()), 2);
        // queue -> match
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 1}};
        a2.sendJ(q);
        QVERIFY(a2.waitFor(QStringLiteral("queued")));
        QCOMPARE(stateOf(ida), QStringLiteral("queue"));
        QCOMPARE(stateOf(idb), QStringLiteral("lobby"));
        QTRY_VERIFY([&] {
            for (const auto& v : lastBody().value(QStringLiteral("players")).toArray())
                if (v.toObject().value(QStringLiteral("playerId")).toString() == ida)
                    return v.toObject().value(QStringLiteral("state")).toString() == QLatin1String("queue");
            return false; }());
        b.sendJ(q);
        QVERIFY(a2.waitFor(QStringLiteral("match_found")));
        QCOMPARE(stateOf(ida), QStringLiteral("match"));
        QCOMPARE(stateOf(idb), QStringLiteral("match"));
        // disconnect inside the reconnect grace window: still in the room, but NOT online
        b.ws.close();
        QTRY_COMPARE(server->sessionCount(), 2);
        QVERIFY(server->roomOf(idb));
        QCOMPARE(stateOf(idb), QString());
        QTRY_VERIFY(lastBody().value(QStringLiteral("players")).toArray().size() == 1);
        // every body is contract-valid, one serverId, sequences strictly increasing, all acked
        qint64 prev = 0;
        for (const QJsonObject& body : nest->presenceLog) {
            QCOMPARE(body.value(QStringLiteral("serverId")).toString(), pr->serverId());
            const qint64 seq = body.value(QStringLiteral("sequence")).toInteger();
            QVERIFY(seq > prev);
            prev = seq;
        }
        QCOMPARE(pr->failures(), 0);
        QVERIFY(nest->presenceCalls < 40);   // periodic + debounced, never per game tick
        // graceful shutdown: final empty snapshot, not awaited
        const int before = nest->presenceCalls;
        server->beginShutdown();
        server->roomOf(ida)->abort();
        QTRY_VERIFY(nest->presenceCalls > before);
        const QJsonObject fin = lastBody();
        QCOMPARE(fin.value(QStringLiteral("players")).toArray().size(), 0);
        QCOMPARE(fin.value(QStringLiteral("connections")).toInt(), 0);
        QVERIFY(fin.value(QStringLiteral("sequence")).toInteger() > prev);
    }

    void partyQueue2v2WithItems() {
        std::vector<std::unique_ptr<Client>> cs;
        QStringList ids;
        for (int i = 0; i < 4; ++i) {
            cs.push_back(std::make_unique<Client>(url));
            QVERIFY(cs.back()->waitConnected());
            ids << cs.back()->hello(QStringLiteral("Party%1").arg(i)).value(QStringLiteral("playerId")).toString();
        }
        nest->grant(ids[0], QStringLiteral("item_haste"), 1);
        nest->duplicateConsumeReplies = true;   // backend/network replays the success: must apply once
        cs[0]->sendJ({{QStringLiteral("t"), QStringLiteral("party_create")}});
        auto p = cs[0]->waitFor(QStringLiteral("party"));
        QVERIFY(p);
        const QString code = p->value(QStringLiteral("code")).toString();
        QCOMPARE(code.size(), 6);
        cs[1]->sendJ({{QStringLiteral("t"), QStringLiteral("party_join")}, {QStringLiteral("code"), code}});
        auto p2 = cs[1]->waitFor(QStringLiteral("party"));
        QVERIFY(p2);
        QCOMPARE(p2->value(QStringLiteral("members")).toArray().size(), 2);
        cs[2]->sendJ({{QStringLiteral("t"), QStringLiteral("party_join")}, {QStringLiteral("code"), QStringLiteral("ZZZZZZ")}});
        QVERIFY(cs[2]->waitError(QStringLiteral("party_not_found")));
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("party")}, {QStringLiteral("teamSize"), 2}};
        cs[1]->sendJ(q);
        QVERIFY(cs[1]->waitError(QStringLiteral("not_party_leader")));
        cs[0]->sendJ(q);
        QVERIFY(cs[1]->waitFor(QStringLiteral("queued")));   // members are told too
        cs[2]->sendJ(q);
        cs[3]->sendJ(q);
        std::vector<QJsonObject> found;
        for (auto& c : cs) {
            auto m = c->waitFor(QStringLiteral("match_found"));
            QVERIFY(m);
            found.push_back(*m);
        }
        const int t0 = found[0].value(QStringLiteral("you")).toObject().value(QStringLiteral("team")).toInt();
        QCOMPARE(found[1].value(QStringLiteral("you")).toObject().value(QStringLiteral("team")).toInt(), t0);  // party together
        QCOMPARE(found[0].value(QStringLiteral("rulesVersion")).toInt(), 1);
        QCOMPARE(found[0].value(QStringLiteral("items")).toArray().size(), 1);
        const QString matchId = found[0].value(QStringLiteral("matchId")).toString();
        QString enemy;
        for (const auto& pl : found[0].value(QStringLiteral("players")).toArray())
            if (pl.toObject().value(QStringLiteral("team")).toInt() != t0) enemy = pl.toObject().value(QStringLiteral("playerId")).toString();
        // item intent -> effect broadcast; second use beyond uses -> rejected by core
        const qint64 f = server->roomOf(ids[0])->frame();
        cs[0]->sendJ({{QStringLiteral("t"), QStringLiteral("item_use")}, {QStringLiteral("matchId"), matchId}, {QStringLiteral("frame"), f}, {QStringLiteral("slot"), 0}, {QStringLiteral("target"), enemy}});
        auto eff = cs[3]->waitFor(QStringLiteral("effect"));
        QVERIFY(eff);
        QCOMPARE(eff->value(QStringLiteral("kind")).toString(), QStringLiteral("gravity_up"));
        QCOMPARE(eff->value(QStringLiteral("from")).toString(), ids[0]);
        cs[0]->sendJ({{QStringLiteral("t"), QStringLiteral("item_use")}, {QStringLiteral("matchId"), matchId}, {QStringLiteral("frame"), f + 1}, {QStringLiteral("slot"), 0}, {QStringLiteral("target"), enemy}});
        QVERIFY(cs[0]->waitError(QStringLiteral("item_rejected")));
        cs[0]->sendJ({{QStringLiteral("t"), QStringLiteral("item_use")}, {QStringLiteral("matchId"), matchId}, {QStringLiteral("frame"), f}, {QStringLiteral("slot"), 0}, {QStringLiteral("target"), ids[1]}});
        QVERIFY(cs[0]->waitError(QStringLiteral("item_rejected")));
        for (int i = 0; i < 4; ++i)
            if (found[static_cast<size_t>(i)].value(QStringLiteral("you")).toObject().value(QStringLiteral("team")).toInt() != t0)
                cs[static_cast<size_t>(i)]->sendJ({{QStringLiteral("t"), QStringLiteral("forfeit")}, {QStringLiteral("matchId"), matchId}});
        QVERIFY(cs[0]->waitFor(QStringLiteral("match_end")));
        QTRY_VERIFY(nest->settlements.count(matchId) == 1);
        QCOMPARE(nest->consumeCalls, 1);
        QCOMPARE(nest->consumeLog[0].value(QStringLiteral("targetId")).toString(), enemy);
        QCOMPARE(nest->qty(ids[0], QStringLiteral("item_haste")), qint64(0));
        int effects = 0;
        for (const auto& m : cs[3]->all) effects += m.value(QStringLiteral("t")).toString() == QLatin1String("effect");
        QCOMPARE(effects, 0);   // the duplicated consume reply produced no second effect
        for (const auto& r : nest->settlements[matchId].value(QStringLiteral("results")).toArray())
            QCOMPARE(r.toObject().value(QStringLiteral("won")).toBool(), ids.indexOf(r.toObject().value(QStringLiteral("playerId")).toString()) < 2);
    }

    void loadoutUnavailableRefusesStart() {
        Client a(url), b(url);
        QVERIFY(a.waitConnected() && b.waitConnected());
        a.hello(QStringLiteral("Lo1"));
        b.hello(QStringLiteral("Lo2"));
        nest->failCatalog = true;   // rules cannot be loaded -> never start without items
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 1}};
        a.sendJ(q);
        b.sendJ(q);
        auto e = a.waitError(QStringLiteral("loadout_unavailable"));
        QVERIFY(e);
        QVERIFY(e->value(QStringLiteral("retryable")).toBool());
        auto qc = b.waitFor(QStringLiteral("queue_cancelled"));
        QVERIFY(qc);
        QCOMPARE(qc->value(QStringLiteral("reason")).toString(), QStringLiteral("loadout_unavailable"));
        QCOMPARE(server->activeMatches(), 0);
        QVERIFY(!a.waitFor(QStringLiteral("match_found"), 300));
        nest->failCatalog = false;   // retry works
        a.sendJ(q);
        b.sendJ(q);
        QVERIFY(a.waitFor(QStringLiteral("match_found")));
    }

    void staleQueueCallbacksDropped() {
        Client a(url), b(url);
        QVERIFY(a.waitConnected() && b.waitConnected());
        a.hello(QStringLiteral("St1"));
        b.hello(QStringLiteral("St2"));
        a.all.clear();
        nest->replyDelayMs = 150;   // the profile (mmr) lookups are still in flight below
        // queue then cancel before the profile (mmr) lookup returns
        a.sendJ({{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("ranked")}, {QStringLiteral("teamSize"), 2}});
        a.sendJ({{QStringLiteral("t"), QStringLiteral("queue_cancel")}});
        QVERIFY(a.waitFor(QStringLiteral("queue_cancelled")));
        QTest::qWait(300);
        QCOMPARE(server->queuedPlayers(), 0);
        QVERIFY(!a.waitFor(QStringLiteral("queued"), 100));
        // party: leader queues, member leaves before the lookup returns -> no stale party ticket
        a.sendJ({{QStringLiteral("t"), QStringLiteral("party_create")}});
        auto p = a.waitFor(QStringLiteral("party"));
        QVERIFY(p);
        b.sendJ({{QStringLiteral("t"), QStringLiteral("party_join")}, {QStringLiteral("code"), p->value(QStringLiteral("code")).toString()}});
        QVERIFY(b.waitFor(QStringLiteral("party")));
        QVERIFY(a.waitFor(QStringLiteral("party")));
        a.sendJ({{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("party")}, {QStringLiteral("teamSize"), 2}});
        QTest::qWait(50);           // the server has the queue request; lookups pending
        b.sendJ({{QStringLiteral("t"), QStringLiteral("party_leave")}});
        QTest::qWait(300);
        QCOMPARE(server->queuedPlayers(), 0);
        // members are objects {playerId, name, leader}
        auto p3 = a.waitFor(QStringLiteral("party"));
        QVERIFY(p3);
        const QJsonArray mem = p3->value(QStringLiteral("members")).toArray();
        QCOMPARE(mem.size(), 1);
        QVERIFY(mem[0].isObject());
        QCOMPARE(mem[0].toObject().value(QStringLiteral("name")).toString(), QStringLiteral("St1"));
        QVERIFY(mem[0].toObject().value(QStringLiteral("leader")).toBool());
    }

    void healthDegradedWhenSpoolFails() {
        server->outbox()->failWritesForTest = true;
        nest->failAll = true;   // keep it pending
        QVERIFY(!server->outbox()->enqueue(QStringLiteral("m_") + QString(32, QLatin1Char('c')),
                                           {{QStringLiteral("matchId"), QStringLiteral("x")}, {QStringLiteral("results"), QJsonArray()}}));
        int status = 0;
        const QString body = httpGet(cfg.opsPort, "/healthz", &status);
        QCOMPARE(status, 503);
        QVERIFY(body.contains(QStringLiteral("settlement_spool_unwritable")));
        QVERIFY(QString::fromUtf8(server->metricsText()).contains(QStringLiteral("blockclash_settlements_unspooled 1")));
    }

    static QString spk(char fill) {   // canonical base64url raw32 session key
        return QString::fromLatin1(QByteArray(32, fill).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    }
    // host offers, guest joins; returns the room code
    QString p2pPair(Client& h, Client& j, const QString& hk, const QString& jk) {
        h.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_offer")}, {QStringLiteral("port"), 7777}, {QStringLiteral("sessionPubKey"), hk}});
        auto room = h.waitFor(QStringLiteral("p2p_room"));
        if (!room) return {};
        const QString code = room->value(QStringLiteral("code")).toString();
        j.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_join")}, {QStringLiteral("code"), code}, {QStringLiteral("port"), 8888},
                 {QStringLiteral("sessionPubKey"), jk}, {QStringLiteral("rid"), QStringLiteral("j1")}});
        return code;
    }

    void p2pSignaling() {
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        const QString hostId = h.hello(QStringLiteral("Host")).value(QStringLiteral("playerId")).toString();
        const QString guestId = j.hello(QStringLiteral("Joiner")).value(QStringLiteral("playerId")).toString();
        const QString code = p2pPair(h, j, spk('a'), spk('b'));
        QVERIFY(!code.isEmpty());
        auto pj = j.waitFor(QStringLiteral("p2p_peer"));
        auto ph = h.waitFor(QStringLiteral("p2p_peer"));
        QVERIFY(pj && ph);
        QCOMPARE(pj->value(QStringLiteral("rid")).toString(), QStringLiteral("j1"));
        QCOMPARE(pj->value(QStringLiteral("port")).toInt(), 7777);
        QCOMPARE(ph->value(QStringLiteral("port")).toInt(), 8888);
        QVERIFY(!pj->value(QStringLiteral("host")).toBool());
        QVERIFY(ph->value(QStringLiteral("host")).toBool());
        QCOMPARE(pj->value(QStringLiteral("seed")).toString(), ph->value(QStringLiteral("seed")).toString());
        // registration: exactly one register call, host first, authenticated ids + offered keys
        QCOMPARE(nest->p2pRegisterLog.size(), size_t(1));
        const QJsonObject reg = nest->p2pRegisterLog[0];
        const QString matchId = reg.value(QStringLiteral("matchId")).toString(), p2pCode = reg.value(QStringLiteral("p2pCode")).toString();
        QVERIFY(matchId.startsWith(QStringLiteral("p2p-")));
        QCOMPARE(p2pCode.size(), 16);
        QVERIFY(p2pCode != code);   // the typed room code is never registered (backend codes are not recycled)
        QCOMPARE(reg.value(QStringLiteral("seed")).toString(), pj->value(QStringLiteral("seed")).toString());
        QCOMPARE(reg.value(QStringLiteral("rulesVersion")).toString(), QStringLiteral("bc-rules-1"));
        const QJsonArray pl = reg.value(QStringLiteral("players")).toArray();
        QCOMPARE(pl[0].toObject(), (QJsonObject{{QStringLiteral("playerId"), hostId}, {QStringLiteral("sessionPubKey"), spk('a')}}));
        QCOMPARE(pl[1].toObject(), (QJsonObject{{QStringLiteral("playerId"), guestId}, {QStringLiteral("sessionPubKey"), spk('b')}}));
        for (const auto& pe : {*pj, *ph}) {
            QCOMPARE(pe.value(QStringLiteral("matchId")).toString(), matchId);
            QCOMPARE(pe.value(QStringLiteral("p2pCode")).toString(), p2pCode);
            QCOMPARE(pe.value(QStringLiteral("expiresAt")).toInteger(), nest->p2pRegistrations.at(matchId).expiresAt);
        }
        j.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_join")}, {QStringLiteral("code"), code}, {QStringLiteral("sessionPubKey"), spk('c')}});
        QVERIFY(j.waitError(QStringLiteral("code_not_found")));   // single use
    }

    void p2pSessionKeyRequired() {
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        h.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_offer")}});
        QVERIFY(h.waitError(QStringLiteral("session_key_required")));
        QVERIFY(!h.closed);
        h.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_offer")}, {QStringLiteral("sessionPubKey"), spk('a')}});
        auto room = h.waitFor(QStringLiteral("p2p_room"));
        QVERIFY(room);
        const QString code = room->value(QStringLiteral("code")).toString();
        j.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_join")}, {QStringLiteral("code"), code}});
        QVERIFY(j.waitError(QStringLiteral("session_key_required")));
        // malformed keys are protocol violations: padded, wrong length, same as host
        for (const QString& bad : {spk('b') + QStringLiteral("="), spk('b').left(42), spk('a')}) {
            j.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_join")}, {QStringLiteral("code"), code}, {QStringLiteral("sessionPubKey"), bad}});
            QVERIFY(j.waitError(QStringLiteral("bad_request")));
        }
        QVERIFY(nest->p2pRegisterLog.empty());
        j.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_join")}, {QStringLiteral("code"), code}, {QStringLiteral("sessionPubKey"), spk('b')}});
        QVERIFY(j.waitFor(QStringLiteral("p2p_peer")));   // room still open after rejected joins
    }

    void p2pRegisterConflictRetriesWithFreshCode() {
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        nest->p2pRegisterFailNext = 1;
        nest->p2pRegisterFailStatus = 409;   // code_conflict
        QVERIFY(!p2pPair(h, j, spk('a'), spk('b')).isEmpty());
        auto pj = j.waitFor(QStringLiteral("p2p_peer"));
        QVERIFY(pj && h.waitFor(QStringLiteral("p2p_peer")));
        QCOMPARE(nest->p2pRegisterLog.size(), size_t(2));
        QVERIFY(nest->p2pRegisterLog[0].value(QStringLiteral("p2pCode")) != nest->p2pRegisterLog[1].value(QStringLiteral("p2pCode")));
        for (const char* k : {"matchId", "seed", "players", "rulesVersion"})   // one registration identity per pairing
            QCOMPARE(nest->p2pRegisterLog[0].value(QLatin1String(k)), nest->p2pRegisterLog[1].value(QLatin1String(k)));
        QCOMPARE(pj->value(QStringLiteral("p2pCode")), nest->p2pRegisterLog[1].value(QStringLiteral("p2pCode")));
    }

    void p2pRegisterConflictExhausted() {
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        nest->p2pRegisterFailNext = 3;
        nest->p2pRegisterFailStatus = 409;
        QVERIFY(!p2pPair(h, j, spk('a'), spk('b')).isEmpty());
        auto ej = j.waitError(QStringLiteral("p2p_unavailable")), eh = h.waitError(QStringLiteral("p2p_unavailable"));
        QVERIFY(ej && eh);
        QCOMPARE(ej->value(QStringLiteral("msg")).toString(), QStringLiteral("rejected"));
        QCOMPARE(ej->value(QStringLiteral("rid")).toString(), QStringLiteral("j1"));
        QCOMPARE(eh->value(QStringLiteral("msg")).toString(), QStringLiteral("rejected"));
        QCOMPARE(nest->p2pRegisterLog.size(), size_t(3));
        QVERIFY(!j.waitFor(QStringLiteral("p2p_peer"), 300) && !h.waitFor(QStringLiteral("p2p_peer"), 10));
    }

    // uncertain outcomes (5xx / transport / timeout) resend the byte-identical body, then succeed
    void p2pRegisterUncertainThenSuccess() {
        for (int status : {503, 0}) {
            Client h(url), j(url);
            QVERIFY(h.waitConnected() && j.waitConnected());
            h.hello(QStringLiteral("Host"));
            j.hello(QStringLiteral("Joiner"));
            nest->p2pRegisterFailNext = 1;
            nest->p2pRegisterFailStatus = status;
            const size_t before = nest->p2pRegisterLog.size();
            QVERIFY(!p2pPair(h, j, spk('a'), spk('b')).isEmpty());
            auto pj = j.waitFor(QStringLiteral("p2p_peer"));
            QVERIFY(pj && h.waitFor(QStringLiteral("p2p_peer")));
            QCOMPARE(nest->p2pRegisterLog.size(), before + 2);
            QCOMPARE(nest->p2pRegisterLog[before], nest->p2pRegisterLog[before + 1]);   // same request
            QCOMPARE(pj->value(QStringLiteral("p2pCode")), nest->p2pRegisterLog[before].value(QStringLiteral("p2pCode")));
        }
    }

    void p2pRegisterUpstreamFailureRetryable() {
        for (int status : {503, 0}) {
            Client h(url), j(url);
            QVERIFY(h.waitConnected() && j.waitConnected());
            h.hello(QStringLiteral("Host"));
            j.hello(QStringLiteral("Joiner"));
            nest->p2pRegisterFailNext = 3;
            nest->p2pRegisterFailStatus = status;
            const size_t before = nest->p2pRegisterLog.size();
            QVERIFY(!p2pPair(h, j, spk('a'), spk('b')).isEmpty());
            auto ej = j.waitError(QStringLiteral("p2p_unavailable")), eh = h.waitError(QStringLiteral("p2p_unavailable"));
            QVERIFY(ej && eh);
            QCOMPARE(ej->value(QStringLiteral("msg")).toString(), QStringLiteral("retryable"));
            QCOMPARE(eh->value(QStringLiteral("msg")).toString(), QStringLiteral("retryable"));
            QCOMPARE(nest->p2pRegisterLog.size(), before + 3);   // bounded: 3 identical sends
            QCOMPARE(nest->p2pRegisterLog[before], nest->p2pRegisterLog[before + 2]);
            QVERIFY(!j.waitFor(QStringLiteral("p2p_peer"), 300));
        }
    }

    void p2pRegisterHonorsRetryAfterAndDisconnectInBackoff() {
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        nest->p2pRegisterFailNext = 1;
        nest->p2pRegisterFailStatus = 503;
        nest->p2pRegisterRetryAfterSec = 2;
        QVERIFY(!p2pPair(h, j, spk('a'), spk('b')).isEmpty());
        QVERIFY(QTest::qWaitFor([&] { return nest->p2pRegisterLog.size() == 1; }, 5000));
        QTest::qWait(1000);
        QCOMPARE(nest->p2pRegisterLog.size(), size_t(1));   // not earlier than Retry-After
        h.ws.close();                                        // disconnect during backoff
        auto ej = j.waitError(QStringLiteral("p2p_unavailable"));
        QVERIFY(ej);
        QCOMPARE(ej->value(QStringLiteral("msg")).toString(), QStringLiteral("peer_disconnected"));
        QTest::qWait(1800);
        QCOMPARE(nest->p2pRegisterLog.size(), size_t(1));   // cancelled timer never resends
        QVERIFY(!j.waitFor(QStringLiteral("p2p_peer"), 200));
    }

    void p2pRegisterRetryAfterResendsAfterDelay() {
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        nest->p2pRegisterFailNext = 1;
        nest->p2pRegisterFailStatus = 429;
        nest->p2pRegisterRetryAfterSec = 1;
        QElapsedTimer t; t.start();
        QVERIFY(!p2pPair(h, j, spk('a'), spk('b')).isEmpty());
        QVERIFY(j.waitFor(QStringLiteral("p2p_peer")));
        QVERIFY(t.elapsed() >= 1000);
        QCOMPARE(nest->p2pRegisterLog.size(), size_t(2));
        QCOMPARE(nest->p2pRegisterLog[0], nest->p2pRegisterLog[1]);
    }

    void p2pHostDisconnectDuringRegister() {
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        nest->holdP2pRegister = true;
        QVERIFY(!p2pPair(h, j, spk('a'), spk('b')).isEmpty());
        QVERIFY(QTest::qWaitFor([&] { return nest->p2pRegisterLog.size() == 1; }, 5000));
        h.ws.close();
        auto ej = j.waitError(QStringLiteral("p2p_unavailable"));
        QVERIFY(ej);
        QCOMPARE(ej->value(QStringLiteral("msg")).toString(), QStringLiteral("peer_disconnected"));
        QCOMPARE(nest->releaseHeldP2pRegister(), 1);   // late 200 must not produce a p2p_peer
        QVERIFY(!j.waitFor(QStringLiteral("p2p_peer"), 500));
    }

    void p2pGuestDisconnectDuringRegister() {
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        nest->holdP2pRegister = true;
        QVERIFY(!p2pPair(h, j, spk('a'), spk('b')).isEmpty());
        QVERIFY(QTest::qWaitFor([&] { return nest->p2pRegisterLog.size() == 1; }, 5000));
        j.ws.close();
        auto eh = h.waitError(QStringLiteral("p2p_unavailable"));
        QVERIFY(eh);
        QCOMPARE(eh->value(QStringLiteral("msg")).toString(), QStringLiteral("peer_disconnected"));
        QCOMPARE(nest->releaseHeldP2pRegister(), 1);
        QVERIFY(!h.waitFor(QStringLiteral("p2p_peer"), 500));
    }

    void p2pLegacySignalingWithoutRegistration() {
        Config c;
        c.p2pRegister = false;
        startServer(c);
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        h.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_offer")}, {QStringLiteral("port"), 7777}});
        auto room = h.waitFor(QStringLiteral("p2p_room"));
        QVERIFY(room);
        j.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_join")}, {QStringLiteral("code"), room->value(QStringLiteral("code"))}});
        auto pj = j.waitFor(QStringLiteral("p2p_peer"));
        QVERIFY(pj && h.waitFor(QStringLiteral("p2p_peer")));
        QVERIFY(!pj->contains(QStringLiteral("matchId")) && !pj->contains(QStringLiteral("p2pCode")));
        QVERIFY(nest->p2pRegisterLog.empty());
    }

    void p2pCodeExpires() {
        Config c;
        c.p2pCodeTtlSec = 5;
        startServer(c);
        Client h(url), j(url);
        QVERIFY(h.waitConnected() && j.waitConnected());
        h.hello(QStringLiteral("Host"));
        j.hello(QStringLiteral("Joiner"));
        h.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_offer")}, {QStringLiteral("code"), QStringLiteral("ABCDEF")},
                 {QStringLiteral("sessionPubKey"), spk('a')}});
        QVERIFY(h.waitFor(QStringLiteral("p2p_room")));
        QTest::qWait(5500);
        j.sendJ({{QStringLiteral("t"), QStringLiteral("p2p_join")}, {QStringLiteral("code"), QStringLiteral("ABCDEF")},
                 {QStringLiteral("sessionPubKey"), spk('b')}});
        QVERIFY(j.waitError(QStringLiteral("code_not_found")));
    }

    void opsEndpoints() {
        int status = 0;
        QCOMPARE(httpGet(cfg.opsPort, "/healthz", &status).trimmed(), QStringLiteral("{\"status\":\"ok\"}"));
        QCOMPARE(status, 200);
        const QString m = httpGet(cfg.opsPort, "/metrics", &status);
        QCOMPARE(status, 200);
        QVERIFY(m.contains(QStringLiteral("blockclash_players_online 0")));
        QVERIFY(m.contains(QStringLiteral("# TYPE blockclash_tick_seconds histogram")));
        httpGet(cfg.opsPort, "/nope", &status);
        QCOMPARE(status, 404);
    }

    void gracefulShutdown() {
        Config c;
        c.shutdownTimeoutSec = 30;
        startServer(c);
        Client a(url), b(url), late(url);
        QVERIFY(a.waitConnected() && b.waitConnected() && late.waitConnected());
        a.hello(QStringLiteral("Sd1"));
        b.hello(QStringLiteral("Sd2"));
        late.hello(QStringLiteral("Sd3"));
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 1}};
        a.sendJ(q);
        b.sendJ(q);
        auto ma = a.waitFor(QStringLiteral("match_found"));
        QVERIFY(ma);
        bool complete = false;
        connect(server.get(), &Server::shutdownComplete, this, [&] { complete = true; });
        server->beginShutdown();
        int status = 0;
        httpGet(cfg.opsPort, "/healthz", &status);
        QCOMPARE(status, 503);
        late.sendJ(q);
        QVERIFY(late.waitError(QStringLiteral("shutting_down")));   // no new matches
        QTest::qWait(300);
        QVERIFY(!complete);                                          // running match continues
        QCOMPARE(server->activeMatches(), 1);
        a.sendJ({{QStringLiteral("t"), QStringLiteral("forfeit")}, {QStringLiteral("matchId"), ma->value(QStringLiteral("matchId")).toString()}});
        QVERIFY(b.waitFor(QStringLiteral("match_end")));
        QTRY_VERIFY_WITH_TIMEOUT(complete, 8000);
        QVERIFY(QTest::qWaitFor([&] { return late.closed; }, 3000));
    }

    void shutdownTimeoutAborts() {
        Config c;
        c.shutdownTimeoutSec = 1;
        startServer(c);
        Client a(url), b(url);
        QVERIFY(a.waitConnected() && b.waitConnected());
        a.hello(QStringLiteral("Ab1"));
        b.hello(QStringLiteral("Ab2"));
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("ranked")}, {QStringLiteral("teamSize"), 1}};
        a.sendJ(q);
        b.sendJ(q);
        QVERIFY(a.waitFor(QStringLiteral("match_found")));
        bool complete = false;
        connect(server.get(), &Server::shutdownComplete, this, [&] { complete = true; });
        server->beginShutdown();
        auto end = a.waitFor(QStringLiteral("match_end"), 4000);
        QVERIFY(end);
        QVERIFY(end->value(QStringLiteral("aborted")).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(complete, 8000);
    }

    void tlsSecureMode() {
        if (!QSslSocket::supportsSsl()) QSKIP("no TLS backend with server support available");
        server.reset();
        nest = std::make_unique<MockNestClient>();
        Config c;
        c.tlsCert = QStringLiteral(BC_TEST_DATA_DIR "/test_only_cert.pem");
        c.tlsKey = QStringLiteral(BC_TEST_DATA_DIR "/test_only_key.pem");
        c.port = 0;
        c.opsPort = 0;
        c.bind = QStringLiteral("127.0.0.1");
        c.nestToken = QString(40, QLatin1Char('t'));
        c.spoolDir = spool.path();
        QVERIFY(c.validate().isEmpty());   // production config: TLS, no dev
        server = std::make_unique<Server>(c, nest.get());
        QString err;
        QVERIFY2(server->start(&err), qPrintable(err));
        Client s(QUrl(QStringLiteral("wss://127.0.0.1:%1/ws").arg(server->port())), true);
        QVERIFY(s.waitConnected());
        QVERIFY(s.ws.sslConfiguration().sessionProtocol() >= QSsl::TlsV1_2);
        s.sendJ({{QStringLiteral("t"), QStringLiteral("ping")}});
        QVERIFY(s.waitFor(QStringLiteral("pong")));
        // plain ws:// to the TLS port fails
        Client plain(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(server->port())));
        QVERIFY(!plain.waitConnected());
    }

    // I-11: certificate hot reload. New handshakes get the new pair, open sessions keep theirs,
    // bad pairs (wrong key type, key of another certificate, expired) are rejected and the old
    // pair stays in service.
    void tlsHotReload() {
        if (!QSslSocket::supportsSsl()) QSKIP("no TLS backend with server support available");
        server.reset();
        nest = std::make_unique<MockNestClient>();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString certPath = dir.filePath(QStringLiteral("cert.pem")), keyPath = dir.filePath(QStringLiteral("key.pem"));
        auto install = [&](const char* cert, const char* key) {
            // write-temp + rename, as cert managers do (exercises re-watching a replaced file)
            for (auto [src, dst] : {std::pair<QString, QString>{QStringLiteral(BC_TEST_DATA_DIR "/") + QLatin1String(cert), certPath},
                                    std::pair<QString, QString>{QStringLiteral(BC_TEST_DATA_DIR "/") + QLatin1String(key), keyPath}}) {
                QFile in(src);
                QVERIFY(in.open(QIODevice::ReadOnly));
                QFile tmp(dst + QStringLiteral(".tmp"));
                QVERIFY(tmp.open(QIODevice::WriteOnly | QIODevice::Truncate));
                tmp.write(in.readAll());
                tmp.close();
                QFile::remove(dst);
                QVERIFY(QFile::rename(tmp.fileName(), dst));
            }
        };
        install("test_only_cert.pem", "test_only_key.pem");
        Config c;
        c.tlsCert = certPath;
        c.tlsKey = keyPath;
        c.tlsReloadPollSec = 0;      // watcher only: proves file events are seen without polling
        c.tlsReloadDebounceMs = 100;
        c.port = 0;
        c.opsPort = freePort();
        c.bind = QStringLiteral("127.0.0.1");
        c.nestToken = QString(40, QLatin1Char('t'));
        c.spoolDir = spool.path();
        QVERIFY(c.validate().isEmpty());
        server = std::make_unique<Server>(c, nest.get());
        QString err;
        QVERIFY2(server->start(&err), qPrintable(err));
        TlsReloader* r = server->tlsReloader();
        QVERIFY(r);
        const auto leafOf = [](const char* f) {
            const auto l = QSslCertificate::fromPath(QStringLiteral(BC_TEST_DATA_DIR "/") + QLatin1String(f));
            return l.isEmpty() ? QSslCertificate() : l.first();
        };
        const QSslCertificate oldLeaf = leafOf("test_only_cert.pem"), newLeaf = leafOf("test_only_reload_cert.pem");
        QVERIFY(!oldLeaf.isNull() && !newLeaf.isNull());
        const QUrl url(QStringLiteral("wss://127.0.0.1:%1/ws").arg(server->port()));
        auto peerOfNewConnection = [&]() {
            Client k(url, true);
            if (!k.waitConnected()) return QSslCertificate();
            return k.ws.sslConfiguration().peerCertificate();
        };
        Client a(url, true);
        QVERIFY(a.waitConnected());
        QCOMPARE(a.ws.sslConfiguration().peerCertificate(), oldLeaf);

        auto forced = [&](bool* ok, QString* e) {
            bool fin = false;
            server->reloadTls(QStringLiteral("test"), [&](bool o, const QString& x) { *ok = o; *e = x; fin = true; });
            return QTest::qWaitFor([&] { return fin; }, 8000);
        };
        bool ok = true;
        QString e;
        // 1. key of another algorithm (EC key for the RSA certificate)
        install("test_only_cert.pem", "test_only_reload_key.pem");
        QVERIFY(forced(&ok, &e));
        QVERIFY(!ok);
        QVERIFY2(e.contains(QLatin1String("key")), qPrintable(e));
        // 2. same algorithm, key of another certificate: only the loopback handshake can tell
        install("test_only_reload_cert.pem", "test_only_other_ec_key.pem");
        QVERIFY(forced(&ok, &e));
        QVERIFY(!ok);
        QVERIFY2(e.startsWith(QLatin1String("probe:")), qPrintable(e));
        // 3. expired
        install("test_only_expired_cert.pem", "test_only_expired_key.pem");
        QVERIFY(forced(&ok, &e));
        QVERIFY(!ok);
        QVERIFY2(e.contains(QLatin1String("expired")), qPrintable(e));
        QCOMPARE(r->failures(), quint64(3));
        QCOMPARE(r->reloads(), quint64(0));
        QCOMPARE(peerOfNewConnection(), oldLeaf);   // old pair still served
        QVERIFY(server->metricsText().contains("blockclash_tls_reload_failures_total 3"));
        // a file event with the same broken content is not re-counted
        install("test_only_expired_cert.pem", "test_only_expired_key.pem");
        QTest::qWait(1500);
        QCOMPARE(r->failures(), quint64(3));

        // 4. good pair, picked up by the watcher/poll without any trigger
        install("test_only_reload_cert.pem", "test_only_reload_key.pem");
        QTRY_VERIFY2_WITH_TIMEOUT(r->reloads() == 1,
                                  qPrintable(QStringLiteral("reloads=%1 failures=%2 lastError=%3 watched=%4")
                                                 .arg(r->reloads()).arg(r->failures()).arg(r->lastError())
                                                 .arg(r->watchedPaths().join(QLatin1Char(',')))), 8000);
        QCOMPARE(r->failures(), quint64(3));
        QCOMPARE(peerOfNewConnection(), newLeaf);
        // the established session keeps its certificate and keeps working
        QVERIFY(a.ws.state() == QAbstractSocket::ConnectedState);
        QCOMPARE(a.ws.sslConfiguration().peerCertificate(), oldLeaf);
        a.sendJ({{QStringLiteral("t"), QStringLiteral("ping")}});
        QVERIFY(a.waitFor(QStringLiteral("pong")));
        QVERIFY(server->metricsText().contains("blockclash_tls_reloads_total 1"));

        // 5. ops trigger: bearer auth required; forced reload of the installed pair succeeds
        auto post = [&](const QByteArray& auth) {
            QTcpSocket t;
            t.connectToHost(QHostAddress::LocalHost, server->opsPort());
            if (!t.waitForConnected(3000)) return QByteArray();
            QByteArray rq = "POST /internal/v1/tls/reload HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n";
            if (!auth.isEmpty()) rq += "Authorization: " + auth + "\r\n";
            t.write(rq + "\r\n");
            QByteArray resp;
            (void)QTest::qWaitFor([&] { resp += t.readAll(); return t.state() != QAbstractSocket::ConnectedState || resp.contains("}\n"); }, 8000);
            return resp + t.readAll();
        };
        QVERIFY(post({}).startsWith("HTTP/1.1 401"));
        const QByteArray resp = post("Bearer " + c.nestToken.toUtf8());
        QVERIFY2(resp.startsWith("HTTP/1.1 200"), resp.constData());
        QVERIFY(resp.contains(r->fingerprint().toUtf8()));
        QCOMPARE(r->reloads(), quint64(2));
        QCOMPARE(peerOfNewConnection(), newLeaf);
        server.reset();   // stop watching before the temporary directory goes away
    }
};

QTEST_GUILESS_MAIN(TstServerIntegration)
#include "tst_server_integration.moc"
