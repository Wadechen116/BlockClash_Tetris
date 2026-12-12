// HttpNestClient against an in-process HTTP server that plays the backend: every request's
// method, path, headers and exact JSON body are asserted against backend/README.md and
// backend/src/controllers.ts, and the canned responses are the backend's exact bodies (success
// shapes and nested {error:{code,message}} errors). This tests the HTTP wire contract; it is not a
// test of the NestJS service itself (which needs PostgreSQL, deferred by the user).
#include "Log.h"
#include "NestClient.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTcpServer>
#include <QUuid>
#include <QTcpSocket>
#include <QtTest>
#include <deque>
#include <map>

using namespace bcs;

namespace {
const QString kKey = QStringLiteral("internal-api-key-0123456789abcdef0123");
const QString kToken = QStringLiteral("aa11bb22cc33dd44ee55ff6600112233445566778899aabbccddeeff00112233");
const QString kPid = QStringLiteral("11111111-1111-4111-8111-111111111111");

struct Req { QByteArray method, path; std::map<QByteArray, QByteArray> headers; QByteArray body; };
struct Resp { int status; QByteArray body; QByteArray extraHeaders; };

class FakeBackend : public QObject {
public:
    FakeBackend() {
        srv.listen(QHostAddress::LocalHost, 0);
        connect(&srv, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* s = srv.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                connect(s, &QTcpSocket::readyRead, this, [this, s, buf]() {
                    *buf += s->readAll();
                    const qsizetype he = buf->indexOf("\r\n\r\n");
                    if (he < 0) return;
                    Req r;
                    const QList<QByteArray> lines = buf->left(he).split('\n');
                    const QList<QByteArray> first = lines[0].trimmed().split(' ');
                    r.method = first.value(0);
                    r.path = first.value(1);
                    for (int i = 1; i < lines.size(); ++i) {
                        const qsizetype c = lines[i].indexOf(':');
                        if (c > 0) r.headers[lines[i].left(c).trimmed().toLower()] = lines[i].mid(c + 1).trimmed();
                    }
                    const int len = r.headers.count("content-length") ? r.headers["content-length"].toInt() : 0;
                    if (buf->size() < he + 4 + len) return;
                    r.body = buf->mid(he + 4, len);
                    buf->clear();
                    reqs.push_back(r);
                    Resp out = responses.empty() ? Resp{500, "{}", {}} : responses.front();
                    if (!responses.empty()) responses.pop_front();
                    s->write("HTTP/1.1 " + QByteArray::number(out.status) + " X\r\nContent-Type: application/json\r\n" + out.extraHeaders +
                             "Content-Length: " + QByteArray::number(out.body.size()) + "\r\nConnection: close\r\n\r\n" + out.body);
                    s->disconnectFromHost();
                });
            }
        });
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(srv.serverPort()); }
    QTcpServer srv;
    std::vector<Req> reqs;
    std::deque<Resp> responses;
};

struct PresenceSnapshotLike {
    int connections;
    std::vector<std::pair<QString, QString>> players;
    QJsonObject body(const QString& sid, int seq) const {
        QJsonArray a;
        for (const auto& p : players) a.append(QJsonObject{{QStringLiteral("playerId"), p.first}, {QStringLiteral("state"), p.second}});
        return QJsonObject{{QStringLiteral("serverId"), sid}, {QStringLiteral("sequence"), seq},
                           {QStringLiteral("connections"), connections}, {QStringLiteral("players"), a}};
    }
};
QJsonObject json(const QByteArray& b) { return QJsonDocument::fromJson(b).object(); }
QByteArray err(const char* code, const char* msg) {
    return QJsonDocument(QJsonObject{{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), QLatin1String(code)},
                                                                          {QStringLiteral("message"), QLatin1String(msg)}}}}).toJson(QJsonDocument::Compact);
}
QByteArray profileBody() {
    return R"({"id":"11111111-1111-4111-8111-111111111111","name":"玩家","coins":500,"gems":0,"mmr":1000,"equipped":{"theme":"neon","skin":"default"},"inventory":[{"sku":"neon","qty":1}]})";
}
}  // namespace

class TstNestHttp : public QObject {
    Q_OBJECT
    NestResult call(FakeBackend& fb, const std::function<void(HttpNestClient&, NestCallback)>& f) {
        HttpNestClient c(fb.base() + QStringLiteral("/v1"), kKey, 3000);   // "/v1" in config must not double
        NestResult out;
        bool done = false;
        f(c, [&](const NestResult& r) { out = r; done = true; });
        if (!QTest::qWaitFor([&] { return done; }, 5000)) qWarning("no reply");
        return out;
    }
    static void expectPublic(const Req& r, bool withPlayer) {
        QCOMPARE(r.headers.at("x-tetris-gateway-key"), kKey.toUtf8());
        QCOMPARE(r.headers.at("x-tetris-client-address"), QByteArray("203.0.113.7"));
        if (withPlayer) QCOMPARE(r.headers.at("authorization"), "Bearer " + kToken.toUtf8());
        else QVERIFY(!r.headers.count("authorization"));
        QVERIFY(!r.headers.count("x-forwarded-for"));
    }

private slots:
    void initTestCase() { Log::setSink([](const QByteArray&) {}); }

    void guestAuth() {
        FakeBackend fb;
        fb.responses.push_back({201, "{\"playerId\":\"" + kPid.toUtf8() + "\",\"token\":\"" + kToken.toUtf8() + "\",\"profile\":" + profileBody() + "}", {}});
        const NestResult r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.createGuest(QStringLiteral("玩家"), QStringLiteral("::ffff:203.0.113.7"), cb); });
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("playerId")).toString(), kPid);
        QCOMPARE(r.body.value(QStringLiteral("token")).toString(), kToken);
        QCOMPARE(fb.reqs.size(), size_t(1));
        QCOMPARE(fb.reqs[0].method, QByteArray("POST"));
        QCOMPARE(fb.reqs[0].path, QByteArray("/v1/auth/guest"));
        QCOMPARE(fb.reqs[0].body, QString::fromUtf8(R"({"name":"玩家"})").toUtf8());
        QCOMPARE(fb.reqs[0].headers.at("content-type"), QByteArray("application/json"));
        expectPublic(fb.reqs[0], false);
        // nested error shape -> protocol code; message never forwarded
        fb.responses.push_back({400, err("invalid_name", "Player name must contain 1-24 visible characters."), {}});
        const NestResult e = call(fb, [](HttpNestClient& c, NestCallback cb) { c.createGuest(QStringLiteral("x"), QStringLiteral("203.0.113.7"), cb); });
        QVERIFY(!e.ok);
        QCOMPARE(e.error, QStringLiteral("bad_name"));
        QCOMPARE(e.upstreamCode, QStringLiteral("invalid_name"));
    }

    void profileWithPlayerToken() {
        FakeBackend fb;
        fb.responses.push_back({200, "{\"profile\":" + profileBody() + "}", {}});
        const NestResult r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.profile(kToken, QStringLiteral("203.0.113.7"), cb); });
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("profile")).toObject().value(QStringLiteral("mmr")).toInt(), 1000);
        QCOMPARE(fb.reqs[0].method, QByteArray("GET"));
        QCOMPARE(fb.reqs[0].path, QByteArray("/v1/profile"));
        QVERIFY(fb.reqs[0].body.isEmpty());
        expectPublic(fb.reqs[0], true);
        fb.responses.push_back({401, err("invalid_token", "Session is invalid or expired."), {}});
        const NestResult e = call(fb, [](HttpNestClient& c, NestCallback cb) { c.profile(kToken, QStringLiteral("203.0.113.7"), cb); });
        QCOMPARE(e.error, QStringLiteral("invalid_token"));
        QCOMPARE(e.httpStatus, 401);
    }

    void catalogPurchaseEquip() {
        FakeBackend fb;
        const QByteArray catalog = QJsonDocument(MockNestClient::catalogBody()).toJson(QJsonDocument::Compact);
        fb.responses.push_back({200, catalog, {}});
        NestResult r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.catalog(QStringLiteral("203.0.113.7"), cb); });
        QVERIFY(r.ok);
        QCOMPARE(fb.reqs[0].path, QByteArray("/v1/catalog"));
        expectPublic(fb.reqs[0], false);
        QCOMPARE(r.body.value(QStringLiteral("rules")).toObject().value(QStringLiteral("rulesVersion")).toString(), QStringLiteral("bc-rules-1"));
        QCOMPARE(r.body.value(QStringLiteral("items")).toArray().at(0).toObject().value(QStringLiteral("presentation")).toObject()
                     .value(QStringLiteral("iconId")).toString(), QStringLiteral("item_haste"));

        fb.responses.push_back({200, "{\"purchaseId\":\"buy-0000-0001\",\"profile\":" + profileBody() + "}", {}});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.purchase(kToken, QStringLiteral("ocean"), 1, QStringLiteral("buy-0000-0001"), QStringLiteral("203.0.113.7"), cb); });
        QVERIFY(r.ok);
        QCOMPARE(fb.reqs[1].method, QByteArray("POST"));
        QCOMPARE(fb.reqs[1].path, QByteArray("/v1/purchases"));
        QCOMPARE(json(fb.reqs[1].body), (QJsonObject{{QStringLiteral("sku"), QStringLiteral("ocean")}, {QStringLiteral("qty"), 1},
                                                     {QStringLiteral("purchaseId"), QStringLiteral("buy-0000-0001")}}));
        QCOMPARE(json(fb.reqs[1].body).size(), 3);   // backend rejects unknown fields
        expectPublic(fb.reqs[1], true);
        fb.responses.push_back({409, err("idempotency_conflict", "Purchase ID is already bound to another request."), {}});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.purchase(kToken, QStringLiteral("sunset"), 1, QStringLiteral("buy-0000-0001"), QStringLiteral("203.0.113.7"), cb); });
        QCOMPARE(r.error, QStringLiteral("purchase_id_conflict"));
        fb.responses.push_back({409, err("insufficient_funds", "Insufficient balance."), {}});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.purchase(kToken, QStringLiteral("sunset"), 1, QStringLiteral("buy-0000-0002"), QStringLiteral("203.0.113.7"), cb); });
        QCOMPARE(r.error, QStringLiteral("insufficient_funds"));
        fb.responses.push_back({404, err("item_not_found", "Item is unavailable."), {}});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.purchase(kToken, QStringLiteral("zz"), 1, QStringLiteral("buy-0000-0003"), QStringLiteral("203.0.113.7"), cb); });
        QCOMPARE(r.error, QStringLiteral("unknown_sku"));

        fb.responses.push_back({200, "{\"profile\":" + profileBody() + "}", {}});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.equip(kToken, QStringLiteral("theme"), QStringLiteral("neon"), QStringLiteral("203.0.113.7"), cb); });
        QVERIFY(r.ok);
        QCOMPARE(fb.reqs.back().path, QByteArray("/v1/equip"));
        QCOMPARE(json(fb.reqs.back().body), (QJsonObject{{QStringLiteral("slot"), QStringLiteral("theme")}, {QStringLiteral("sku"), QStringLiteral("neon")}}));
        expectPublic(fb.reqs.back(), true);
        fb.responses.push_back({400, err("invalid_slot", "Unsupported equipment slot."), {}});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.equip(kToken, QStringLiteral("hat"), QStringLiteral("neon"), QStringLiteral("203.0.113.7"), cb); });
        QCOMPARE(r.error, QStringLiteral("bad_slot"));
    }

    void internalRoutes() {
        FakeBackend fb;
        fb.responses.push_back({200, "{\"useId\":\"m_x.p0.s0.n1\",\"sku\":\"item_haste\",\"profile\":" + profileBody() + "}", {}});
        ItemConsumeRequest rq{kPid, QStringLiteral("item_haste"), QStringLiteral("m_x.p0.s0.n1"), QStringLiteral("m_0123456789"),
                              QStringLiteral("22222222-2222-4222-8222-222222222222"), QStringLiteral("bc-rules-1")};
        NestResult r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.consumeItem(rq, cb); });
        QVERIFY(r.ok);
        const Req& q = fb.reqs[0];
        QCOMPARE(q.path, QByteArray("/internal/v1/items/consume"));
        QCOMPARE(q.headers.at("authorization"), "Bearer " + kKey.toUtf8());
        QVERIFY(!q.headers.count("x-tetris-client-address"));
        QCOMPARE(json(q.body), (QJsonObject{{QStringLiteral("playerId"), kPid}, {QStringLiteral("sku"), QStringLiteral("item_haste")},
                                            {QStringLiteral("useId"), QStringLiteral("m_x.p0.s0.n1")}, {QStringLiteral("matchId"), QStringLiteral("m_0123456789")},
                                            {QStringLiteral("targetId"), QStringLiteral("22222222-2222-4222-8222-222222222222")},
                                            {QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")}}));
        fb.responses.push_back({409, err("idempotency_conflict", "Use ID is already bound to another item or match context."), {}});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.consumeItem(rq, cb); });
        QCOMPARE(r.httpStatus, 409);
        QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));
        QCOMPARE(r.error, QStringLiteral("upstream_unavailable"));   // not a purchase: never shown as purchase_id_conflict

        const QJsonObject settle{{QStringLiteral("matchId"), QStringLiteral("m_0123456789")},
                                 {QStringLiteral("results"), QJsonArray{QJsonObject{{QStringLiteral("playerId"), kPid}, {QStringLiteral("won"), true}}}}};
        fb.responses.push_back({200, R"({"matchId":"m_0123456789","results":[{"playerId":"11111111-1111-4111-8111-111111111111","coins":25,"mmrDelta":0}]})", {}});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.settleMatch(settle, cb); });
        QVERIFY(r.ok);
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/matches/settle"));
        QCOMPARE(json(fb.reqs.back().body), settle);
        QCOMPARE(r.body.value(QStringLiteral("results")).toArray().at(0).toObject().value(QStringLiteral("coins")).toInt(), 25);

        fb.responses.push_back({200, R"({"matches":[]})", {}});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.p2pVerifications(cb); });
        QVERIFY(r.ok);
        QCOMPARE(fb.reqs.back().method, QByteArray("GET"));
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/p2p/verifications"));
        fb.responses.push_back({200, R"({"matchId":"p2p-match-0001","state":"rejected","reason":"invalid_replay","results":[]})", {}});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.p2pReject(QStringLiteral("p2p-match-0001"), QStringLiteral("invalid_replay"), cb); });
        QVERIFY(r.ok);
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/p2p/reject"));
        QCOMPARE(json(fb.reqs.back().body), (QJsonObject{{QStringLiteral("matchId"), QStringLiteral("p2p-match-0001")}, {QStringLiteral("reason"), QStringLiteral("invalid_replay")}}));
        fb.responses.push_back({200, R"({"matchId":"p2p-match-0001","state":"settled","summaryHash":"x","results":[]})", {}});
        const QJsonObject verdict{{QStringLiteral("matchId"), QStringLiteral("p2p-match-0001")}};
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.p2pVerified(verdict, cb); });
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/p2p/verified"));
    }

    void failuresAndRedirects() {
        FakeBackend fb;
        // 5xx, malformed body and redirects never become success and never follow
        fb.responses.push_back({503, err("not_ready", "Database is unavailable."), {}});
        NestResult r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.catalog({}, cb); });
        QCOMPARE(r.error, QStringLiteral("upstream_unavailable"));
        fb.responses.push_back({302, "{}", "Location: http://127.0.0.1:1/steal\r\n"});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.profile(kToken, {}, cb); });
        QVERIFY(!r.ok);
        QCOMPARE(fb.reqs.size(), size_t(2));
        fb.responses.push_back({200, "not json", {}});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.profile(kToken, {}, cb); });
        QVERIFY(!r.ok);
        QCOMPARE(r.error, QStringLiteral("upstream_unavailable"));
        fb.responses.push_back({429, err("rate_limited", "Too many requests. Retry later."), {}});
        r = call(fb, [](HttpNestClient& c, NestCallback cb) { c.catalog({}, cb); });
        QCOMPARE(r.error, QStringLiteral("rate_limited"));
        // no client address -> header omitted (never an empty/forged value)
        QVERIFY(!fb.reqs.back().headers.count("x-tetris-client-address"));
        QCOMPARE(HttpNestClient::clientAddressHeader(QStringLiteral("::ffff:198.51.100.9")), QStringLiteral("198.51.100.9"));
        QCOMPARE(HttpNestClient::clientAddressHeader(QStringLiteral("2001:db8::1")), QStringLiteral("2001:db8::1"));
        QCOMPARE(HttpNestClient::clientAddressHeader(QStringLiteral("evil, 1.2.3.4")), QString());
        // transport failure
        HttpNestClient dead(QStringLiteral("http://127.0.0.1:1"), kKey, 1000);
        NestResult d;
        bool done = false;
        dead.catalog({}, [&](const NestResult& x) { d = x; done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
        QCOMPARE(d.error, QStringLiteral("upstream_unavailable"));
        QCOMPARE(d.httpStatus, 0);
    }

    // POST /internal/v1/presence/heartbeat: internal bearer, no gateway/client headers, exact body,
    // ack relayed; 409 sequence errors keep their upstream code (reporter decides on retry).
    void presenceHeartbeatWire() {
        FakeBackend fb;
        const QJsonObject body{{QStringLiteral("serverId"), QStringLiteral("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa")},
                               {QStringLiteral("sequence"), 3}, {QStringLiteral("connections"), 2},
                               {QStringLiteral("players"), QJsonArray{QJsonObject{{QStringLiteral("playerId"), kPid}, {QStringLiteral("state"), QStringLiteral("match")}}}}};
        fb.responses.push_back({201, R"({"serverId":"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","sequence":3,"acceptedAt":"2026-12-02T00:00:00.000Z","expiresAt":"2026-12-02T00:00:30.000Z","idempotent":false})", {}});
        NestResult r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.presenceHeartbeat(body, cb); });
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("sequence")).toInt(), 3);
        const Req& q = fb.reqs[0];
        QCOMPARE(q.method, QByteArray("POST"));
        QCOMPARE(q.path, QByteArray("/internal/v1/presence/heartbeat"));
        QCOMPARE(q.headers.at("authorization"), "Bearer " + kKey.toUtf8());
        QVERIFY(q.headers.at("content-type").startsWith("application/json"));
        QVERIFY(!q.headers.count("x-tetris-gateway-key"));
        QVERIFY(!q.headers.count("x-tetris-client-address"));
        QCOMPARE(json(q.body), body);
        fb.responses.push_back({409, err("presence_sequence_conflict", "Presence sequence is already bound to another snapshot."), {}});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.presenceHeartbeat(body, cb); });
        QVERIFY(!r.ok);
        QCOMPARE(r.httpStatus, 409);
        QCOMPARE(r.upstreamCode, QStringLiteral("presence_sequence_conflict"));
    }

    // Optional: against a REAL running NestJS backend (presence needs no database).
    // BC_LIVE_NEST_URL=http://127.0.0.1:3000 BC_LIVE_NEST_KEY=<INTERNAL_API_KEY>
    // [BC_LIVE_ADMIN_KEY=<ADMIN_API_KEY> also checks GET /admin/v1/overview].
    void presenceLiveBackend() {
        const QByteArray base = qgetenv("BC_LIVE_NEST_URL"), key = qgetenv("BC_LIVE_NEST_KEY");
        if (base.isEmpty() || key.isEmpty()) QSKIP("BC_LIVE_NEST_URL/BC_LIVE_NEST_KEY not set");
        HttpNestClient c(QString::fromUtf8(base), QString::fromUtf8(key), 5000);
        auto post = [&](const QJsonObject& b) {
            NestResult out; bool done = false;
            c.presenceHeartbeat(b, [&](const NestResult& r) { out = r; done = true; });
            [&] { QTRY_VERIFY_WITH_TIMEOUT(done, 8000); }();
            return out;
        };
        const QString sid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString p1 = QUuid::createUuid().toString(QUuid::WithoutBraces), p2 = QUuid::createUuid().toString(QUuid::WithoutBraces);
        PresenceSnapshotLike s{3, {{p1, QStringLiteral("lobby")}, {p2, QStringLiteral("match")}}};
        NestResult r = post(s.body(sid, 1));
        QVERIFY2(r.ok, qPrintable(QStringLiteral("%1 %2").arg(r.httpStatus).arg(r.upstreamCode)));
        QCOMPARE(r.body.value(QStringLiteral("serverId")).toString(), sid);
        QCOMPARE(r.body.value(QStringLiteral("idempotent")).toBool(true), false);
        r = post(s.body(sid, 1));
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("idempotent")).toBool(), true);
        s.players[0].second = QStringLiteral("queue");
        r = post(s.body(sid, 1));
        QCOMPARE(r.httpStatus, 409);
        QCOMPARE(r.upstreamCode, QStringLiteral("presence_sequence_conflict"));
        QVERIFY(post(s.body(sid, 2)).ok);
        r = post(s.body(sid, 1));
        QCOMPARE(r.upstreamCode, QStringLiteral("presence_sequence_outdated"));
        // wrong key is refused
        HttpNestClient badKey(QString::fromUtf8(base), QStringLiteral("wrong-key-wrong-key-wrong-key-wrong-key"), 5000);
        NestResult rb; bool db = false;
        badKey.presenceHeartbeat(s.body(sid, 9), [&](const NestResult& x) { rb = x; db = true; });
        QTRY_VERIFY_WITH_TIMEOUT(db, 8000);
        QVERIFY(rb.httpStatus == 401 || rb.httpStatus == 403);
        const QByteArray admin = qgetenv("BC_LIVE_ADMIN_KEY");
        if (admin.isEmpty()) return;
        QNetworkAccessManager nam;
        QNetworkRequest req(QUrl(QString::fromUtf8(base) + QStringLiteral("/admin/v1/overview")));
        req.setRawHeader("Authorization", "Bearer " + admin);
        QNetworkReply* rep = nam.get(req);
        QTRY_VERIFY_WITH_TIMEOUT(rep->isFinished(), 8000);
        const QJsonObject o = json(rep->readAll());
        rep->deleteLater();
        QCOMPARE(o.value(QStringLiteral("fresh")).toBool(), true);
        QVERIFY(o.value(QStringLiteral("onlinePlayers")).toInt() >= 2);
        QVERIFY(o.value(QStringLiteral("playingPlayers")).toInt() >= 1);
        QVERIFY(o.value(QStringLiteral("queuedPlayers")).toInt() >= 1);
    }

    // backend/ONLINE_RESERVATIONS_V1.md + P2P_VERIFIER_LEASE_V1.md wire shapes (routes not
    // implemented by the backend yet: this checks only what the worker sends/accepts).
    void reservationAndLeaseRoutes() {
        FakeBackend fb;
        const QByteArray commit = R"({"matchId":"m","results":[],"uses":[]})";
        fb.responses.push_back({200, R"({"matchId":"m","state":"settled","results":[]})", {}});
        NestResult r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.commitMatch(commit, cb); });
        QVERIFY(r.ok);
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/matches/commit"));
        QCOMPARE(fb.reqs.back().body, commit);   // exact bytes (byte-identical retries)
        QCOMPARE(fb.reqs.back().headers.at("authorization"), "Bearer " + kKey.toUtf8());
        fb.responses.push_back({503, err("transaction_busy", "Busy."), "Retry-After: 1\r\n"});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.reserveMatch(QJsonObject{{QStringLiteral("matchId"), QStringLiteral("m")}}, cb); });
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/matches/reserve"));
        QCOMPARE(r.httpStatus, 503);
        QCOMPARE(r.upstreamCode, QStringLiteral("transaction_busy"));
        QCOMPARE(r.retryAfterSec, 1);
        fb.responses.push_back({404, err("reservation_not_found", "x"), {}});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.getReservation(QStringLiteral("0b5f4a1e-2c3d-4e5f-8a9b-0c1d2e3f4a5b"), cb); });
        QCOMPARE(fb.reqs.back().method, QByteArray("GET"));
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/matches/0b5f4a1e-2c3d-4e5f-8a9b-0c1d2e3f4a5b/reservation"));
        QCOMPARE(r.upstreamCode, QStringLiteral("reservation_not_found"));
        fb.responses.push_back({200, R"({"matchId":"m","state":"released","reason":"aborted"})", {}});
        call(fb, [&](HttpNestClient& c, NestCallback cb) { c.releaseMatch(QJsonObject{{QStringLiteral("matchId"), QStringLiteral("m")}, {QStringLiteral("reason"), QStringLiteral("aborted")}}, cb); });
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/matches/release"));
        for (const auto& pr : std::vector<std::pair<QByteArray, std::function<void(HttpNestClient&, NestCallback)>>>{
                 {"/internal/v1/p2p/verifications/renew", [](HttpNestClient& c, NestCallback cb) { c.p2pRenew({}, cb); }},
                 {"/internal/v1/p2p/verifications/relinquish", [](HttpNestClient& c, NestCallback cb) { c.p2pRelinquish({}, cb); }},
                 {"/internal/v1/p2p/reject", [](HttpNestClient& c, NestCallback cb) { c.p2pRejectClaimed({}, cb); }},
                 {"/internal/v1/p2p/verifications/stats", [](HttpNestClient& c, NestCallback cb) { c.p2pVerificationStats(cb); }}}) {
            fb.responses.push_back({200, "{}", {}});
            call(fb, pr.second);
            QCOMPARE(fb.reqs.back().path, pr.first);
        }
    }

    void claimResponseCap3MiB() {
        FakeBackend fb;
        const QJsonObject body{{QStringLiteral("workerId"), QStringLiteral("w")}, {QStringLiteral("requestId"), QStringLiteral("r")}};
        // just under 3 MiB: accepted (larger than the 1 MiB shop cap)
        QByteArray ok = QByteArray("{\"matches\":[],\"pad\":\"") + QByteArray(int(kP2pClaimMaxResponseBytes) - 40, 'a') + "\"}";
        QVERIFY(ok.size() <= kP2pClaimMaxResponseBytes);
        fb.responses.push_back({200, ok, {}});
        NestResult r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.p2pClaim(body, cb); });
        QVERIFY(r.ok);
        QCOMPARE(fb.reqs.back().path, QByteArray("/internal/v1/p2p/verifications/claim"));
        QCOMPARE(json(fb.reqs.back().body), body);
        // over 3 MiB: explicit rejection, never a truncated parse
        QByteArray big = QByteArray("{\"matches\":[],\"pad\":\"") + QByteArray(int(kP2pClaimMaxResponseBytes) + 10, 'a') + "\"}";
        fb.responses.push_back({200, big, {}});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.p2pClaim(body, cb); });
        QVERIFY(!r.ok);
        QCOMPARE(r.upstreamCode, QStringLiteral("response_too_large"));
        // other routes keep their existing bound (3 MiB + is still fine for e.g. the GET queue)
        fb.responses.push_back({200, big, {}});
        r = call(fb, [&](HttpNestClient& c, NestCallback cb) { c.p2pVerifications(cb); });
        QVERIFY(r.ok);
    }
};

QTEST_GUILESS_MAIN(TstNestHttp)
#include "tst_nest_http.moc"
