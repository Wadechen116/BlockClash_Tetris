// backend/ONLINE_RESERVATIONS_V1.md (final, sha256 c264ddeb...), worker side + contract mock whose
// codes/order are aligned with backend/src/online/** (Codex msg 079). These tests prove the worker
// against an in-memory state machine, not against NestJS/PostgreSQL (see tst_nest_live_ab).
#include "Common.h"
#include "Config.h"
#include "Log.h"
#include "NestClient.h"
#include "Reservations.h"
#include "Server.h"
#include "Validation.h"
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QUuid>
#include <QWebSocket>
#include <QtTest>
#include <deque>
#include <memory>
#include <optional>

using namespace bcs;

namespace {
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
const QString S = QStringLiteral("item_slow"), H = QStringLiteral("item_haste");

NestResult call(const std::function<void(NestCallback)>& f) {
    NestResult out;
    bool done = false;
    f([&](const NestResult& r) { out = r; done = true; });
    (void)QTest::qWaitFor([&] { return done; }, 5000);
    return out;
}
QString guest(MockNestClient& n, const QString& name) {
    return call([&](NestCallback cb) { n.createGuest(name, {}, cb); }).body.value(QStringLiteral("playerId")).toString();
}
QJsonObject item(int slot, const QString& sku, int uses) {
    return {{QStringLiteral("slot"), slot}, {QStringLiteral("sku"), sku}, {QStringLiteral("uses"), uses}};
}
QJsonObject player(const QString& id, int team, const QJsonArray& items) {
    return {{QStringLiteral("playerId"), id}, {QStringLiteral("team"), team}, {QStringLiteral("items"), items}};
}
QJsonObject reserveBody(const QString& m, const QString& w, const QJsonArray& players) {
    return {{QStringLiteral("matchId"), m}, {QStringLiteral("workerId"), w}, {QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")},
            {QStringLiteral("players"), players}};
}
QByteArray commitBytes(const QString& m, const QJsonArray& results, const QJsonArray& uses) {
    return QJsonDocument(QJsonObject{{QStringLiteral("matchId"), m}, {QStringLiteral("results"), results}, {QStringLiteral("uses"), uses}})
        .toJson(QJsonDocument::Compact);
}
QJsonObject res(const QString& p, bool won) { return {{QStringLiteral("playerId"), p}, {QStringLiteral("won"), won}}; }
QJsonObject use(const QString& p, int slot, int frame, const QString& t, const QString& id = uuid()) {
    return {{QStringLiteral("useId"), id}, {QStringLiteral("playerId"), p}, {QStringLiteral("slot"), slot},
            {QStringLiteral("frame"), frame}, {QStringLiteral("targetId"), t}};
}

quint16 freePort() {
    QTcpServer s;
    s.listen(QHostAddress::LocalHost, 0);
    return s.serverPort();
}

class Client : public QObject {
public:
    explicit Client(const QUrl& url) {
        connect(&ws, &QWebSocket::textMessageReceived, this, [this](const QString& s) { all.push_back(QJsonDocument::fromJson(s.toUtf8()).object()); });
        ws.open(url);
    }
    bool waitConnected() { return QTest::qWaitFor([&] { return ws.state() == QAbstractSocket::ConnectedState; }, 5000); }
    void sendJ(const QJsonObject& o) { ws.sendTextMessage(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))); }
    std::optional<QJsonObject> waitFor(const QString& t, const QString& code = {}, int ms = 5000) {
        std::optional<QJsonObject> r;
        (void)QTest::qWaitFor([&] {
            for (size_t i = 0; i < all.size(); ++i)
                if (all[i].value(QStringLiteral("t")).toString() == t && (code.isEmpty() || all[i].value(QStringLiteral("code")).toString() == code ||
                                                                          all[i].value(QStringLiteral("msg")).toString() == code)) {
                    r = all[i];
                    all.erase(all.begin() + static_cast<long>(i));
                    return true;
                }
            return false;
        }, ms);
        return r;
    }
    QString hello(const QString& name) {
        sendJ({{QStringLiteral("t"), QStringLiteral("hello")}, {QStringLiteral("name"), name}});
        auto w = waitFor(QStringLiteral("welcome"));
        return w ? w->value(QStringLiteral("playerId")).toString() : QString();
    }
    QWebSocket ws;
    std::deque<QJsonObject> all;
};
}  // namespace

class TstReservations : public QObject {
    Q_OBJECT
    std::unique_ptr<MockNestClient> nest;
    std::unique_ptr<Server> server;
    QTemporaryDir spool;
    QUrl url;

    bool startServer(Config c, QString* err = nullptr) {
        server.reset();
        c.dev = true;
        c.nestMock = true;
        c.port = 0;
        c.bind = QStringLiteral("127.0.0.1");
        c.opsPort = freePort();
        c.p2pVerifyPollMs = 0;
        c.presenceIntervalMs = 0;
        c.spoolDir = spool.path();
        server = std::make_unique<Server>(c, nest.get());
        QString e;
        const bool ok = server->start(&e);
        if (err) *err = e;
        url = QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(server->port()));
        return ok;
    }
    Config resCfg() { Config c; c.itemReservations = true; return c; }

private slots:
    void initTestCase() { Log::setSink([](const QByteArray&) {}); }
    void init() { nest = std::make_unique<MockNestClient>(); }
    void cleanup() {
        server.reset();
        nest.reset();
        QDir(spool.path()).removeRecursively();
        QDir().mkpath(spool.path());
    }

    // ---------- contract mock: reserve ----------
    void reserveValidationReplayConflict() {
        const QString a = guest(*nest, QStringLiteral("A")), b = guest(*nest, QStringLiteral("B")), w = uuid(), m = uuid();
        nest->grant(a, S, 3);
        nest->grant(a, H, 1);
        const QJsonArray ps{player(a, 0, {item(2, S, 2), item(0, H, 1)}), player(b, 1, {})};
        NestResult r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(m, w, ps), cb); });
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("state")).toString(), QStringLiteral("reserved"));
        QVERIFY(r.body.value(QStringLiteral("expiresAt")).toInteger() >= QDateTime::currentSecsSinceEpoch() + 1799);
        // canonical echo: slots sorted, player order preserved
        QCOMPARE(r.body.value(QStringLiteral("players")).toArray().at(0).toObject().value(QStringLiteral("items")).toArray().at(0).toObject().value(QStringLiteral("slot")).toInt(), 0);
        QCOMPARE(nest->qty(a, S), qint64(1));   // held
        QCOMPARE(nest->qty(a, H), qint64(0));
        const QJsonObject first = r.body;
        // exact replay (also a differently ordered but equal normalized payload) -> stored response
        const QJsonArray ps2{player(a, 0, {item(0, H, 1), item(2, S, 2)}), player(b, 1, {})};
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(m, w, ps2), cb); });
        QVERIFY(r.ok);
        QCOMPARE(r.body, first);
        QCOMPARE(nest->qty(a, S), qint64(1));   // not held twice
        // different normalized payload -> 409 idempotency_conflict
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(m, w, {player(a, 0, {item(2, S, 1)}), player(b, 1, {})}), cb); });
        QCOMPARE(r.httpStatus, 409);
        QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));
        // limits / shape (400 invalid_request)
        auto bad = [&](const QJsonObject& body) {
            const NestResult x = call([&](NestCallback cb) { nest->reserveMatch(body, cb); });
            return x.httpStatus == 400 && x.upstreamCode == QLatin1String("invalid_request");
        };
        QVERIFY(bad(reserveBody(uuid(), w, {player(a, 0, {item(8, S, 1)}), player(b, 1, {})})));          // slot 0..7
        QVERIFY(bad(reserveBody(uuid(), w, {player(a, 0, {item(0, S, 0)}), player(b, 1, {})})));          // uses 1..99
        QVERIFY(bad(reserveBody(uuid(), w, {player(a, 0, {item(0, S, 100)}), player(b, 1, {})})));
        QVERIFY(bad(reserveBody(uuid(), w, {player(a, 0, {item(0, S, 1), item(1, S, 1)}), player(b, 1, {})})));   // unique SKU per player
        QVERIFY(bad(reserveBody(uuid(), w, {player(a, 0, {item(0, S, 1), item(0, H, 1)}), player(b, 1, {})})));   // unique slot
        QVERIFY(bad(reserveBody(uuid(), w, {player(a, 0, {}), player(b, 0, {})})));                       // teams 0/1 equal
        QVERIFY(bad(reserveBody(uuid(), w, {player(a, 0, {}), player(b, 1, {}), player(uuid(), 1, {})})));
        QVERIFY(bad(reserveBody(uuid(), w, {player(a, 0, {}), player(a, 1, {})})));                       // distinct players
        QVERIFY(bad(reserveBody(QStringLiteral("m_0123456789abcdef"), w, {player(a, 0, {}), player(b, 1, {})})));
        QJsonObject extra = reserveBody(uuid(), w, {player(a, 0, {}), player(b, 1, {})});
        extra.insert(QStringLiteral("rewards"), 5);                                                         // unknown field
        QVERIFY(bad(extra));
        QJsonObject noTeam = player(a, 0, {});
        noTeam.remove(QStringLiteral("team"));
        QVERIFY(bad(reserveBody(uuid(), w, {noTeam, player(b, 1, {})})));                                   // team required
        QJsonArray eleven;
        for (int i = 0; i < 12; ++i) eleven.append(player(uuid(), i % 2, {}));
        QVERIFY(bad(reserveBody(uuid(), w, eleven)));                                                       // 2..10 players
        // backend codes (online.service.ts / contracts.ts / http.ts), Codex msg 079
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(uuid(), w, {player(a, 0, {}), player(uuid(), 1, {})}), cb); });
        QCOMPARE(r.httpStatus, 404);                                                                        // unknown participant
        QCOMPARE(r.upstreamCode, QStringLiteral("player_not_found"));
        QJsonObject rv2 = reserveBody(uuid(), w, {player(a, 0, {}), player(b, 1, {})});
        rv2.insert(QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-2"));
        r = call([&](NestCallback cb) { nest->reserveMatch(rv2, cb); });
        QCOMPARE(r.httpStatus, 409);                                                                        // unsupported rules
        QCOMPARE(r.upstreamCode, QStringLiteral("item_unavailable"));
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(uuid(), w, {player(a, 0, {item(0, QStringLiteral("no_such"), 1)}), player(b, 1, {})}), cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("item_unavailable"));
        QJsonArray big;
        for (int i = 0; i < 2; ++i) big.append(player(i ? b : a, i, {}));
        QJsonObject huge = reserveBody(uuid(), w, big);
        huge.insert(QStringLiteral("pad"), QString(17000, QLatin1Char('x')));
        r = call([&](NestCallback cb) { nest->reserveMatch(huge, cb); });
        QCOMPARE(r.httpStatus, 413);
        QCOMPARE(r.upstreamCode, QStringLiteral("request_too_large"));
        // uppercase UUIDs are accepted and canonicalized (validation.ts uuid() + toLowerCase)
        const QString mu = uuid();
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(mu.toUpper(), w.toUpper(), {player(a, 0, {}), player(b, 1, {})}), cb); });
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("matchId")).toString(), mu);
        QCOMPARE(call([&](NestCallback cb) { nest->getReservation(mu.toUpper(), cb); }).body.value(QStringLiteral("matchId")).toString(), mu);
        // inventory: atomic, nothing held
        const qint64 before = nest->qty(a, S);
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(uuid(), w, {player(a, 0, {item(0, S, 1)}), player(b, 1, {item(0, S, 1)})}), cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("inventory_insufficient"));
        QCOMPARE(nest->qty(a, S), before);
        nest->grant(a, QStringLiteral("ocean"), 1);
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(uuid(), w, {player(a, 0, {item(0, QStringLiteral("ocean"), 1)}), player(b, 1, {})}), cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("item_unavailable"));
        // legacy guards both ways
        ItemConsumeRequest cr{a, S, QStringLiteral("legacy.use.1"), m, a, QStringLiteral("bc-rules-1")};
        r = call([&](NestCallback cb) { nest->consumeItem(cr, cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("reservation_required"));
        r = call([&](NestCallback cb) { nest->settleMatch(QJsonObject{{QStringLiteral("matchId"), m}, {QStringLiteral("results"), QJsonArray{res(a, true), res(b, false)}}}, cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("reservation_required"));
        const QString legacyId = uuid();
        cr.matchId = legacyId;
        QVERIFY(call([&](NestCallback cb) { nest->consumeItem(cr, cb); }).ok);
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(legacyId, w, {player(a, 0, {}), player(b, 1, {})}), cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));   // mixing modes refused
        // backend flag off: only NEW admission is refused; GET/commit/release keep working
        nest->reservationsEnabled = false;
        r = call([&](NestCallback cb) { nest->reserveMatch(reserveBody(uuid(), w, {player(a, 0, {}), player(b, 1, {})}), cb); });
        QCOMPARE(r.httpStatus, 503);
        QCOMPARE(r.upstreamCode, QStringLiteral("reservations_disabled"));
        QVERIFY(call([&](NestCallback cb) { nest->getReservation(m, cb); }).ok);
        r = call([&](NestCallback cb) { nest->getReservation(uuid(), cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("reservation_not_found"));
    }

    // ---------- contract mock: commit / release / expiry ----------
    void commitReleaseExpiry() {
        const QString a = guest(*nest, QStringLiteral("A")), b = guest(*nest, QStringLiteral("B")), w = uuid(), m = uuid();
        nest->grant(a, S, 2);
        nest->grant(a, H, 2);
        const QJsonArray ps{player(a, 0, {item(0, H, 2), item(1, S, 2)}), player(b, 1, {})};
        QVERIFY(call([&](NestCallback cb) { nest->reserveMatch(reserveBody(m, w, ps), cb); }).ok);
        const QJsonArray results{res(a, true), res(b, false)};
        auto commit = [&](const QByteArray& body) { return call([&](NestCallback cb) { nest->commitMatch(body, cb); }); };
        auto code = [&](const QByteArray& body) { return commit(body).upstreamCode; };
        const QString u1 = uuid();
        QCOMPARE(code(commitBytes(m, results, {use(a, 0, 10, b, u1), use(a, 0, 20, b, u1)})), QStringLiteral("invalid_request"));   // duplicate event
        QCOMPARE(code(commitBytes(m, results, {use(a, 0, 10, b), use(a, 0, 20, b), use(a, 0, 30, b)})), QStringLiteral("invalid_request"));   // > allowance
        QCOMPARE(code(commitBytes(m, results, {use(a, 1, 10, b)})), QStringLiteral("invalid_request"));    // self rule needs target == player
        QCOMPARE(code(commitBytes(m, results, {use(a, 0, 10, a)})), QStringLiteral("invalid_request"));    // opponent rule needs other team
        QCOMPARE(code(commitBytes(m, results, {use(a, 0, 20, b), use(a, 1, 10, a)})), QStringLiteral("invalid_request"));   // frame order
        QCOMPARE(code(commitBytes(m, results, {use(a, 0, 54001, b)})), QStringLiteral("invalid_request"));
        QCOMPARE(code(commitBytes(m, results, {use(a, 5, 1, b)})), QStringLiteral("invalid_request"));     // slot not in allowance
        QCOMPARE(code(commitBytes(m, {res(b, false), res(a, true)}, {})), QStringLiteral("invalid_request"));   // registration order
        QCOMPARE(code(commitBytes(m, {res(a, true), res(b, true)}, {})), QStringLiteral("invalid_request"));    // both teams win
        QByteArray huge = commitBytes(m, results, {});
        huge.append(QByteArray(int(kCommitMaxBodyBytes), ' '));
        QCOMPARE(commit(huge).httpStatus, 413);
        QCOMPARE(commit(huge).upstreamCode, QStringLiteral("request_too_large"));
        QCOMPARE(nest->qty(a, H), qint64(0));   // still held after all rejects
        const QByteArray good = commitBytes(m, results, {use(a, 0, 10, b), use(a, 1, 10, a)});
        NestResult r = commit(good);
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("state")).toString(), QStringLiteral("settled"));
        QCOMPARE(r.body.value(QStringLiteral("results")).toArray().at(0).toObject().value(QStringLiteral("coins")).toInt(), 25);
        QCOMPARE(nest->qty(a, H), qint64(1));   // 1 used, 1 refunded
        QCOMPARE(nest->qty(a, S), qint64(1));
        QCOMPARE(nest->coins(a), qint64(525));
        QCOMPARE(commit(good).body, r.body);    // exact replay, no new effects
        QCOMPARE(nest->coins(a), qint64(525));
        QCOMPARE(code(commitBytes(m, {res(a, false), res(b, false)}, {})), QStringLiteral("idempotency_conflict"));
        // terminal check precedes semantic validation (backend commit(): lock -> state -> consumption())
        QCOMPARE(code(commitBytes(m, {res(b, false), res(a, true)}, {})), QStringLiteral("idempotency_conflict"));
        // replay equality is on the normalized request: uppercase ids replay the same outcome
        QByteArray upper = good;
        upper.replace(m.toUtf8(), m.toUpper().toUtf8());
        QCOMPARE(commit(upper).body, r.body);
        r = call([&](NestCallback cb) { nest->releaseMatch({{QStringLiteral("matchId"), m}, {QStringLiteral("reason"), QStringLiteral("aborted")}}, cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("reservation_closed"));
        nest->clockOffsetSec = 4000;   // settled stays replayable after its deadline
        QVERIFY(commit(good).ok);
        nest->clockOffsetSec = 0;
        // release: refund once, replay, reason conflict, commit after release
        const QString m2 = uuid();
        QVERIFY(call([&](NestCallback cb) { nest->reserveMatch(reserveBody(m2, w, {player(a, 0, {item(0, H, 1)}), player(b, 1, {})}), cb); }).ok);
        QCOMPARE(nest->qty(a, H), qint64(0));
        auto rel = [&](const QString& id, const char* why) {
            return call([&](NestCallback cb) { nest->releaseMatch({{QStringLiteral("matchId"), id}, {QStringLiteral("reason"), QLatin1String(why)}}, cb); });
        };
        QCOMPARE(rel(m2, "aborted").body.value(QStringLiteral("state")).toString(), QStringLiteral("released"));
        QCOMPARE(nest->qty(a, H), qint64(1));
        QVERIFY(rel(m2, "aborted").ok);
        QCOMPARE(nest->qty(a, H), qint64(1));
        QCOMPARE(rel(m2, "shutdown").upstreamCode, QStringLiteral("idempotency_conflict"));
        QCOMPARE(rel(m2, "bogus").upstreamCode, QStringLiteral("invalid_request"));
        QCOMPARE(code(commitBytes(m2, results, {})), QStringLiteral("reservation_closed"));
        QCOMPARE(code(commitBytes(m2, {res(a, true), res(b, true)}, {})), QStringLiteral("reservation_closed"));   // state before semantics
        QCOMPARE(rel(uuid(), "aborted").httpStatus, 404);
        // expiry: first commit at/after expiresAt loses -> refund + 409, no rewards; GET finalizes
        const QString m3 = uuid();
        QVERIFY(call([&](NestCallback cb) { nest->reserveMatch(reserveBody(m3, w, {player(a, 0, {item(0, H, 1)}), player(b, 1, {})}), cb); }).ok);
        const qint64 coins = nest->coins(a);
        nest->clockOffsetSec = 1800;
        QCOMPARE(code(commitBytes(m3, results, {use(a, 0, 1, b)})), QStringLiteral("reservation_expired"));
        QCOMPARE(nest->qty(a, H), qint64(1));
        QCOMPARE(nest->coins(a), coins);
        r = call([&](NestCallback cb) { nest->getReservation(m3, cb); });
        QCOMPARE(r.body.value(QStringLiteral("state")).toString(), QStringLiteral("expired"));
        QCOMPARE(r.body.value(QStringLiteral("terminal")).toObject().value(QStringLiteral("reason")).toString(), QStringLiteral("deadline"));
        QCOMPARE(rel(m3, "aborted").body.value(QStringLiteral("state")).toString(), QStringLiteral("expired"));
        QCOMPARE(nest->qty(a, H), qint64(1));   // no second refund
    }

    // ---------- startup gate + rules guard ----------
    void startupGate() {
        QVERIFY(reservationGateError(900, QStringLiteral("spool")).isEmpty());
        QVERIFY(!reservationGateError(901, QStringLiteral("spool")).isEmpty());
        QVERIFY(!reservationGateError(600, QString()).isEmpty());
        Config c;
        c.dev = true;
        c.nestMock = true;
        c.itemReservations = true;
        c.matchMaxSeconds = 1000;
        QVERIFY(c.validate().contains(QStringLiteral("match-max-seconds")));
        c.matchMaxSeconds = 900;
        QVERIFY(c.validate().isEmpty());
        Config off;
        QVERIFY(!off.itemReservations && !off.p2pVerifyLease);   // both default off
        Config bad = resCfg();
        bad.matchMaxSeconds = 1200;
        QString err;
        QVERIFY(!startServer(bad, &err));
        QVERIFY(err.contains(QStringLiteral("900")));
        Config parsed;
        QVERIFY(Config::load({QStringLiteral("x"), QStringLiteral("--item-reservations"), QStringLiteral("--p2p-verify-lease")}, {}, &parsed, &err));
        QVERIFY(parsed.itemReservations && parsed.p2pVerifyLease);
        ItemRulesBinding rb;
        rb.items.resize(8);
        QVERIFY(reservationRulesError(rb).isEmpty());
        rb.items.resize(9);
        QVERIFY(!reservationRulesError(rb).isEmpty());
    }

    // ---------- manager: unknown outcome, stale reply, priority, crash recovery ----------
    void managerReserveOutcomes() {
        const QString a = guest(*nest, QStringLiteral("A")), b = guest(*nest, QStringLiteral("B"));
        nest->grant(a, H, 1);
        ReservationManager mgr(nest.get(), spool.path() + QStringLiteral("/r"), uuid(), 900);
        QString err;
        QVERIFY(mgr.init(&err));
        mgr.reserveRetryDelayMs = 10;
        auto reserve = [&](const QString& m, const QJsonArray& ps) {
            std::optional<std::pair<bool, QString>> out;
            mgr.reserve(reserveBody(m, mgr.workerId(), ps), [&](bool ok, const QString& why) { out = {ok, why}; });
            (void)QTest::qWaitFor([&] { return out.has_value(); }, 5000);
            return out.value_or(std::pair<bool, QString>{false, QStringLiteral("timeout")});
        };
        // lost reply -> same request retried -> replayed response accepted, held once
        nest->dropNextReplies = 1;
        const QString m1 = uuid();
        QVERIFY(reserve(m1, {player(a, 0, {item(0, H, 1)}), player(b, 1, {})}).first);
        QCOMPARE(nest->reserveCalls, 2);
        QCOMPARE(nest->qty(a, H), qint64(0));
        // outbox priority: a queued commit is never raced by a release
        nest->busyNext = 1000;
        QVERIFY(mgr.commit(m1, {res(a, true), res(b, false)}, {}));
        mgr.release(m1, QStringLiteral("aborted"));
        QTest::qWait(100);
        ReservationManager::Phase ph;
        QVERIFY(mgr.phaseOf(m1, &ph) && ph == ReservationManager::Phase::Commit);
        for (const auto& l : nest->reservationLog) QVERIFY(!l.startsWith(QStringLiteral("release:")));
        nest->busyNext = 0;
        mgr.flushNow();
        QTRY_VERIFY(!mgr.has(m1));
        QCOMPARE(nest->reservations[m1].state, QStringLiteral("settled"));
        // stale reply (old expiresAt) never authorizes a start: refused + start_failed release
        nest->grant(a, H, 1);
        nest->clockOffsetSec = -1000;
        const QString m2 = uuid();
        const auto st = reserve(m2, {player(a, 0, {item(0, H, 1)}), player(b, 1, {})});
        nest->clockOffsetSec = 0;
        QVERIFY(!st.first);
        QCOMPARE(st.second, QStringLiteral("reservation_stale"));
        QTRY_COMPARE(nest->reservations[m2].state, QStringLiteral("released"));
        QCOMPARE(nest->reservations[m2].terminal.value(QStringLiteral("reason")).toString(), QStringLiteral("start_failed"));
        QCOMPARE(nest->qty(a, H), qint64(2));   // m1 refunded its unused 1 + granted 1; m2 hold released
        // definitive refusal: nothing held, nothing released
        const QString m3 = uuid();
        const int releases = nest->releaseCalls;
        const auto in = reserve(m3, {player(a, 0, {item(0, H, 5)}), player(b, 1, {})});
        QVERIFY(!in.first);
        QCOMPARE(in.second, QStringLiteral("inventory_insufficient"));
        QCOMPARE(nest->releaseCalls, releases);
        // backend admission off (503 reservations_disabled) -> definitive: one call, no release,
        // no legacy fallback
        nest->reservationsEnabled = false;
        const int calls = nest->reserveCalls, rels = nest->releaseCalls;
        const auto off = reserve(uuid(), {player(a, 0, {}), player(b, 1, {})});
        QVERIFY(!off.first);
        QCOMPARE(off.second, QStringLiteral("reservations_disabled"));
        QCOMPARE(nest->reserveCalls, calls + 1);
        QCOMPARE(nest->releaseCalls, rels);
        nest->reservationsEnabled = true;
        // unknown participant: 404 player_not_found is definitive, nothing held/released
        const auto unk = reserve(uuid(), {player(a, 0, {}), player(uuid(), 1, {})});
        QCOMPARE(unk.second, QStringLiteral("player_not_found"));
        QCOMPARE(nest->releaseCalls, rels);
        // Retry-After is never shortened (Codex msg 079): a hint longer than the pre-start
        // budget fails the start instead of resending early
        nest->busyNext = 1;
        nest->busyRetryAfterSec = 30;
        const int c2 = nest->reserveCalls;
        const auto ra = reserve(uuid(), {player(a, 0, {}), player(b, 1, {})});
        QVERIFY(!ra.first);
        QCOMPARE(ra.second, QStringLiteral("reservation_unavailable"));
        QCOMPARE(nest->reserveCalls, c2 + 1);
        nest->busyRetryAfterSec = 1;
        // commit: a long Retry-After keeps the record durably pending, never resent early
        mgr.baseBackoffMs = 10;
        const QString m5 = uuid();
        QVERIFY(reserve(m5, {player(a, 0, {}), player(b, 1, {})}).first);
        nest->busyNext = 1;
        nest->busyRetryAfterSec = 3600;
        const int cc = nest->commitCalls;
        QVERIFY(mgr.commit(m5, {res(a, true), res(b, false)}, {}));
        QTRY_COMPARE(nest->commitCalls, cc + 1);
        QTest::qWait(400);
        QCOMPARE(nest->commitCalls, cc + 1);
        QVERIFY(mgr.has(m5));
        nest->busyRetryAfterSec = 1;
        mgr.flushNow();   // operator flush
        QTRY_VERIFY(!mgr.has(m5));
        QCOMPARE(nest->consumeCalls, 0);
        QCOMPARE(nest->settleCalls, 0);
    }

    void managerCrashRecovery() {
        const QString a = guest(*nest, QStringLiteral("A")), b = guest(*nest, QStringLiteral("B"));
        nest->grant(a, H, 3);
        const QString dir = spool.path() + QStringLiteral("/r");
        auto reserveSync = [&](ReservationManager& mgr, const QString& m) {
            bool ok = false, done = false;
            mgr.reserve(reserveBody(m, mgr.workerId(), {player(a, 0, {item(0, H, 1)}), player(b, 1, {})}),
                        [&](bool o, const QString&) { ok = o; done = true; });
            (void)QTest::qWaitFor([&] { return done; }, 5000);
            return ok;
        };
        const QString mDropped = uuid(), mUnsent = uuid(), mRunning = uuid();
        QByteArray unsentBytes;
        {
            ReservationManager m1(nest.get(), dir, uuid(), 900);
            QString err;
            QVERIFY(m1.init(&err));
            QVERIFY(reserveSync(m1, mDropped) && reserveSync(m1, mUnsent) && reserveSync(m1, mRunning));
            QVERIFY(m1.appendUse(mRunning, use(a, 0, 5, b)));
            QVERIFY(QFile::exists(dir + QLatin1Char('/') + mRunning + QStringLiteral(".uses.jsonl")));
            // commit applied by the backend but the reply is lost; then "crash"
            nest->dropNextReplies = 1;
            QVERIFY(m1.commit(mDropped, {res(a, true), res(b, false)}, {use(a, 0, 7, b)}));
            QTRY_COMPARE(nest->reservations[mDropped].state, QStringLiteral("settled"));
            // commit durably queued but never delivered (backend busy); then "crash"
            nest->busyNext = 1;
            QVERIFY(m1.commit(mUnsent, {res(a, false), res(b, true)}, {}));
            QTRY_COMPARE(nest->commitCalls, 2);
            unsentBytes = nest->commitBodies.back();
            QTest::qWait(50);
        }   // destroyed without finishing: same data dir is reused below
        const int commitsBefore = nest->commitCalls;
        nest->reservationLog.clear();
        ReservationManager m2(nest.get(), dir, uuid(), 900);
        std::map<QString, QJsonObject> settled;
        m2.onSettled = [&](const QString& id, const QJsonObject& r) { settled[id] = r; };
        QString err;
        QVERIFY(m2.init(&err));
        QTRY_VERIFY_WITH_TIMEOUT(m2.pending() == 0, 8000);
        // GET first for every recovered record (never guessed)
        for (const QString& id : {mDropped, mUnsent, mRunning}) {
            const auto& log = nest->reservationLog;
            auto first = std::find_if(log.begin(), log.end(), [&](const QString& l) { return l.contains(id); });
            QVERIFY(first != log.end());
            QCOMPARE(*first, QStringLiteral("get:") + id);
        }
        // dropped: reconciled as settled, no second commit
        QVERIFY(settled.count(mDropped));
        QCOMPARE(settled[mDropped].value(QStringLiteral("state")).toString(), QStringLiteral("settled"));
        // unsent: still reserved -> the SAME bytes retried
        QCOMPARE(nest->commitCalls, commitsBefore + 1);
        QCOMPARE(nest->commitBodies.back(), unsentBytes);
        QVERIFY(settled.count(mUnsent));
        // running match without a final outcome: released (worker_restart), no rewards, refunded
        QCOMPARE(nest->reservations[mRunning].state, QStringLiteral("released"));
        QCOMPARE(nest->reservations[mRunning].terminal.value(QStringLiteral("reason")).toString(), QStringLiteral("worker_restart"));
        QCOMPARE(nest->qty(a, H), qint64(2));   // 3 granted: 1 used (dropped), 1 refunded (unsent, no uses), 1 refunded (released)
        QVERIFY(QDir(dir).entryList({QStringLiteral("*.json"), QStringLiteral("*.jsonl")}, QDir::Files).isEmpty());
    }

    // ---------- server integration ----------
    void serverReservedMatchLifecycle() {
        QVERIFY(startServer(resCfg()));
        QVERIFY(server->newMatchReservations());
        Client c1(url), c2(url);
        QVERIFY(c1.waitConnected() && c2.waitConnected());
        const QString a = c1.hello(QStringLiteral("Ra")), b = c2.hello(QStringLiteral("Rb"));
        nest->grant(a, H, 3);
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 1}};
        c1.sendJ(q);
        c2.sendJ(q);
        auto mf = c1.waitFor(QStringLiteral("match_found"));
        QVERIFY(mf);
        const QString matchId = mf->value(QStringLiteral("matchId")).toString();
        QVERIFY(isValidUuid(matchId) && matchId == matchId.toLower());
        QCOMPARE(nest->reserveCalls, 1);
        const auto& rv = nest->reservations[matchId];
        QCOMPARE(rv.state, QStringLiteral("reserved"));
        QCOMPARE(rv.players.at(0).toObject().value(QStringLiteral("team")).toInt() + rv.players.at(1).toObject().value(QStringLiteral("team")).toInt(), 1);
        QCOMPARE(nest->qty(a, H), qint64(0));   // all 3 held for the match
        MatchRoom* room = server->roomOf(a);
        QVERIFY(room);
        auto useItem = [&]() {
            c1.sendJ({{QStringLiteral("t"), QStringLiteral("item_use")}, {QStringLiteral("matchId"), matchId},
                      {QStringLiteral("frame"), server->roomOf(a)->frame()}, {QStringLiteral("slot"), 0}});
        };
        // journal write fails -> use rejected (item_unavailable), never applied
        server->reservations()->failJournalWritesForTest = true;
        useItem();
        auto rej = c1.waitFor(QStringLiteral("error"), QStringLiteral("item_unavailable"));
        QVERIFY(rej);
        QCOMPARE(rej->value(QStringLiteral("code")).toString(), QStringLiteral("item_rejected"));
        QCOMPARE(room->appliedUses(), 0);
        server->reservations()->failJournalWritesForTest = false;
        useItem();
        QVERIFY(c2.waitFor(QStringLiteral("effect")));
        QCOMPARE(room->appliedUses(), 1);
        QCOMPARE(nest->consumeCalls, 0);   // never the legacy route in reservation mode
        QFile j(spool.path() + QStringLiteral("/reservations/") + matchId + QStringLiteral(".uses.jsonl"));
        QVERIFY(j.open(QIODevice::ReadOnly));
        const QList<QByteArray> lines = j.readAll().trimmed().split('\n');
        j.close();
        QCOMPARE(lines.size(), 1);
        const QJsonObject ev = QJsonDocument::fromJson(lines[0]).object();
        QCOMPARE(ev.keys().size(), 5);
        QCOMPARE(ev.value(QStringLiteral("targetId")).toString(), b);
        c2.sendJ({{QStringLiteral("t"), QStringLiteral("forfeit")}, {QStringLiteral("matchId"), matchId}});
        auto end = c1.waitFor(QStringLiteral("match_end"));
        QVERIFY(end);
        QCOMPARE(end->value(QStringLiteral("settlement")).toString(), QStringLiteral("awaiting"));
        auto settledMsg = c1.waitFor(QStringLiteral("match_settled"));
        QVERIFY(settledMsg);
        QCOMPARE(nest->reservations[matchId].state, QStringLiteral("settled"));
        QCOMPARE(nest->settleCalls, 0);
        const QJsonObject cb = QJsonDocument::fromJson(nest->commitBodies.back()).object();
        QCOMPARE(cb.value(QStringLiteral("uses")).toArray().size(), 1);   // exactly once per useId
        QCOMPARE(cb.value(QStringLiteral("uses")).toArray().at(0).toObject(), ev);
        QCOMPARE(cb.value(QStringLiteral("results")).toArray().at(0).toObject().value(QStringLiteral("playerId")).toString(),
                 rv.players.at(0).toObject().value(QStringLiteral("playerId")).toString());   // registration order
        QCOMPARE(nest->qty(a, H), qint64(2));   // 1 used, 2 refunded
        QCOMPARE(nest->coins(a), qint64(525));
    }

    void serverReserveFailureRefusesStart() {
        QVERIFY(startServer(resCfg()));
        server->reservations()->reserveRetryDelayMs = 10;
        nest->reservationsEnabled = false;
        Client c1(url), c2(url);
        QVERIFY(c1.waitConnected() && c2.waitConnected());
        c1.hello(QStringLiteral("Fa"));
        c2.hello(QStringLiteral("Fb"));
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("casual")}, {QStringLiteral("teamSize"), 1}};
        c1.sendJ(q);
        c2.sendJ(q);
        QVERIFY(c1.waitFor(QStringLiteral("error"), QStringLiteral("loadout_unavailable")));
        auto qc = c1.waitFor(QStringLiteral("queue_cancelled"));
        QVERIFY(qc);
        QCOMPARE(server->activeMatches(), 0);
        QCOMPARE(nest->consumeCalls, 0);   // no silent legacy downgrade
        QVERIFY(c1.waitFor(QStringLiteral("match_found"), {}, 300) == std::nullopt);
    }

    void serverShutdownAbortReleases() {
        Config c = resCfg();
        c.shutdownTimeoutSec = 1;
        QVERIFY(startServer(c));
        Client c1(url), c2(url);
        QVERIFY(c1.waitConnected() && c2.waitConnected());
        const QString a = c1.hello(QStringLiteral("Sa"));
        c2.hello(QStringLiteral("Sb"));
        nest->grant(a, S, 2);
        const QJsonObject q{{QStringLiteral("t"), QStringLiteral("queue")}, {QStringLiteral("mode"), QStringLiteral("ranked")}, {QStringLiteral("teamSize"), 1}};
        c1.sendJ(q);
        c2.sendJ(q);
        auto mf = c1.waitFor(QStringLiteral("match_found"));
        QVERIFY(mf);
        const QString matchId = mf->value(QStringLiteral("matchId")).toString();
        QCOMPARE(nest->qty(a, S), qint64(0));
        bool complete = false;
        connect(server.get(), &Server::shutdownComplete, this, [&] { complete = true; });
        server->beginShutdown();
        auto end = c1.waitFor(QStringLiteral("match_end"), {}, 4000);
        QVERIFY(end && end->value(QStringLiteral("aborted")).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(complete, 8000);
        QCOMPARE(nest->reservations[matchId].state, QStringLiteral("released"));
        QCOMPARE(nest->reservations[matchId].terminal.value(QStringLiteral("reason")).toString(), QStringLiteral("shutdown"));
        QCOMPARE(nest->qty(a, S), qint64(2));
        QCOMPARE(nest->coins(a), qint64(500));   // no rewards
    }

    void serverRecoversWithFlagOff() {
        // a match reserved by an earlier process; the flag is now off: recovery still runs
        const QString a = guest(*nest, QStringLiteral("A")), b = guest(*nest, QStringLiteral("B")), m = uuid();
        nest->grant(a, H, 1);
        {
            ReservationManager old(nest.get(), spool.path() + QStringLiteral("/reservations"), uuid(), 900);
            QString err;
            QVERIFY(old.init(&err));
            bool done = false;
            old.reserve(reserveBody(m, old.workerId(), {player(a, 0, {item(0, H, 1)}), player(b, 1, {})}), [&](bool, const QString&) { done = true; });
            QTRY_VERIFY(done);
        }
        QVERIFY(startServer(Config{}));
        QVERIFY(server->reservations());
        QVERIFY(!server->newMatchReservations());
        QTRY_COMPARE(nest->reservations[m].state, QStringLiteral("released"));
        QCOMPARE(nest->qty(a, H), qint64(1));
    }
};

QTEST_GUILESS_MAIN(TstReservations)
#include "tst_reservations.moc"
