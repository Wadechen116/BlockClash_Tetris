// OPT-IN loopback integration: our real HttpNestClient (+ ReservationManager) against a running
// NestJS instance of backend/ (contracts A = ONLINE_RESERVATIONS_V1, B = P2P_VERIFIER_LEASE_V1).
// Skipped unless BC_AB_NEST_URL is set. Intended target: Codex's tests/codex/ab-smoke/start.cmd
// (real controllers/services/guards/parsers, in-memory SQL model, 127.0.0.1:17832). This is HTTP
// wire evidence only: NOT PostgreSQL semantics and NOT a positive P2P replay end-to-end.
//
//   BC_AB_NEST_URL   e.g. http://127.0.0.1:17832            (required, else QSKIP)
//   BC_AB_NEST_KEY   internal bearer key of that instance     (required with the URL)
//   BC_AB_PLAYERS    "uuidA,uuidB" accounts that exist there  (optional; default: POST /v1/auth/guest)
//   BC_AB_ITEM_SKU   SKU player A holds >= 2 of (optional; empty -> reservation without items/uses)
//   BC_AB_P2P        "1" to also run the B negative pipeline (needs P2P_VERIFIER_LEASES_ENABLED=true)
#include "Log.h"
#include "NestClient.h"
#include "Reservations.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <optional>

using namespace bcs;

namespace {
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString env(const char* k) { return qEnvironmentVariable(k).trimmed(); }
}  // namespace

class TstNestLiveAb : public QObject {
    Q_OBJECT
    std::unique_ptr<HttpNestClient> nest;
    QString a, b, sku;

    NestResult call(const std::function<void(NestCallback)>& f) {
        NestResult out;
        bool done = false;
        f([&](const NestResult& r) { out = r; done = true; });
        (void)QTest::qWaitFor([&] { return done; }, 15000);
        return out;
    }
    static QString dump(const NestResult& r) {
        return QStringLiteral("status=%1 code=%2").arg(r.httpStatus).arg(r.upstreamCode);
    }

private slots:
    void initTestCase() {
        Log::setSink([](const QByteArray&) {});
        if (env("BC_AB_NEST_URL").isEmpty()) QSKIP("BC_AB_NEST_URL not set: live A/B loopback test is opt-in");
        QVERIFY2(!env("BC_AB_NEST_KEY").isEmpty(), "BC_AB_NEST_KEY is required with BC_AB_NEST_URL");
        nest = std::make_unique<HttpNestClient>(env("BC_AB_NEST_URL"), env("BC_AB_NEST_KEY"), 10000);
        const QStringList ps = env("BC_AB_PLAYERS").split(QLatin1Char(','), Qt::SkipEmptyParts);
        if (ps.size() == 2) {
            a = ps[0].trimmed().toLower();
            b = ps[1].trimmed().toLower();
        } else {
            for (QString* p : {&a, &b}) {
                const NestResult g = call([&](NestCallback cb) { nest->createGuest(QStringLiteral("ab%1").arg(p == &a ? 1 : 2), QStringLiteral("127.0.0.1"), cb); });
                QVERIFY2(g.ok, qPrintable(QStringLiteral("guest: ") + dump(g)));
                *p = g.body.value(QStringLiteral("playerId")).toString();
            }
        }
        sku = env("BC_AB_ITEM_SKU");
    }

    // A: reserve -> durable use events -> commit (+ exact replay), release, GET reconcile
    void reservationFullFlow() {
        QTemporaryDir dir;
        ReservationManager mgr(nest.get(), dir.path() + QStringLiteral("/r"), uuid(), 900);
        QString err;
        QVERIFY2(mgr.init(&err), qPrintable(err));
        QJsonObject settled;
        mgr.onSettled = [&](const QString&, const QJsonObject& r) { settled = r; };
        QString rejected;
        mgr.onRejected = [&](const QString&, const QString& c) { rejected = c; };
        const QJsonArray itemsA = sku.isEmpty() ? QJsonArray{}
                                                : QJsonArray{QJsonObject{{QStringLiteral("slot"), 0}, {QStringLiteral("sku"), sku}, {QStringLiteral("uses"), 2}}};
        auto body = [&](const QString& m) {
            return QJsonObject{{QStringLiteral("matchId"), m}, {QStringLiteral("workerId"), mgr.workerId()},
                               {QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")},
                               {QStringLiteral("players"), QJsonArray{
                                    QJsonObject{{QStringLiteral("playerId"), a}, {QStringLiteral("team"), 0}, {QStringLiteral("items"), itemsA}},
                                    QJsonObject{{QStringLiteral("playerId"), b}, {QStringLiteral("team"), 1}, {QStringLiteral("items"), QJsonArray{}}}}}};
        };
        auto reserve = [&](const QString& m) {
            std::optional<std::pair<bool, QString>> out;
            mgr.reserve(body(m), [&](bool ok, const QString& why) { out = {ok, why}; });
            (void)QTest::qWaitFor([&] { return out.has_value(); }, 20000);
            return out.value_or(std::pair<bool, QString>{false, QStringLiteral("timeout")});
        };
        // 1. reserve + use events + commit
        const QString m1 = uuid();
        auto rs = reserve(m1);
        QVERIFY2(rs.first, qPrintable(QStringLiteral("reserve refused: ") + rs.second));
        QJsonArray uses;
        if (!sku.isEmpty()) {
            const QJsonObject rules = call([&](NestCallback cb) { nest->getReservation(m1, cb); }).body;
            QCOMPARE(rules.value(QStringLiteral("state")).toString(), QStringLiteral("reserved"));
            // target per rule: probe self first; the backend decides legality on commit
            QString target = a;
            for (const auto& v : MockNestClient::rulesDocument().value(QStringLiteral("items")).toArray())
                if (v.toObject().value(QStringLiteral("sku")).toString() == sku && v.toObject().value(QStringLiteral("target")).toString() != QLatin1String("self")) target = b;
            const QJsonObject u{{QStringLiteral("useId"), uuid()}, {QStringLiteral("playerId"), a}, {QStringLiteral("slot"), 0},
                                {QStringLiteral("frame"), 120}, {QStringLiteral("targetId"), target}};
            QVERIFY(mgr.appendUse(m1, u));
            uses.append(u);
        }
        const QJsonArray results{QJsonObject{{QStringLiteral("playerId"), a}, {QStringLiteral("won"), true}},
                                 QJsonObject{{QStringLiteral("playerId"), b}, {QStringLiteral("won"), false}}};
        QVERIFY(mgr.commit(m1, results, uses));
        QTRY_VERIFY_WITH_TIMEOUT(!mgr.has(m1), 20000);
        QVERIFY2(rejected.isEmpty(), qPrintable(QStringLiteral("commit rejected: ") + rejected));
        QCOMPARE(settled.value(QStringLiteral("state")).toString(), QStringLiteral("settled"));
        QCOMPARE(settled.value(QStringLiteral("results")).toArray().size(), 2);
        // exact replay of the same bytes -> stored response; changed commit -> 409 idempotency_conflict
        const QByteArray bytes = QJsonDocument(QJsonObject{{QStringLiteral("matchId"), m1}, {QStringLiteral("results"), results},
                                                           {QStringLiteral("uses"), uses}}).toJson(QJsonDocument::Compact);
        NestResult r = call([&](NestCallback cb) { nest->commitMatch(bytes, cb); });
        QVERIFY2(r.ok, qPrintable(dump(r)));
        QCOMPARE(r.body, settled);
        const QJsonArray draw{QJsonObject{{QStringLiteral("playerId"), a}, {QStringLiteral("won"), false}},
                              QJsonObject{{QStringLiteral("playerId"), b}, {QStringLiteral("won"), false}}};
        r = call([&](NestCallback cb) { nest->commitMatch(QJsonDocument(QJsonObject{{QStringLiteral("matchId"), m1}, {QStringLiteral("results"), draw},
                                                                                     {QStringLiteral("uses"), QJsonArray{}}}).toJson(QJsonDocument::Compact), cb); });
        QCOMPARE(r.httpStatus, 409);
        QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));
        // reserve replay after termination returns the stored response (never a new game)
        r = call([&](NestCallback cb) { nest->reserveMatch(body(m1), cb); });
        QVERIFY2(r.ok, qPrintable(dump(r)));
        QCOMPARE(r.body.value(QStringLiteral("state")).toString(), QStringLiteral("reserved"));
        // GET reconcile of a settled match
        r = call([&](NestCallback cb) { nest->getReservation(m1, cb); });
        QCOMPARE(r.body.value(QStringLiteral("state")).toString(), QStringLiteral("settled"));
        QCOMPARE(r.body.value(QStringLiteral("terminal")).toObject(), settled);
        // 2. release path + replay + changed reason + commit after release
        const QString m2 = uuid();
        rs = reserve(m2);
        QVERIFY2(rs.first, qPrintable(rs.second));
        mgr.release(m2, QStringLiteral("aborted"));
        QTRY_VERIFY_WITH_TIMEOUT(!mgr.has(m2), 20000);
        r = call([&](NestCallback cb) { nest->getReservation(m2, cb); });
        QCOMPARE(r.body.value(QStringLiteral("state")).toString(), QStringLiteral("released"));
        auto rel = [&](const char* why) {
            return call([&](NestCallback cb) { nest->releaseMatch({{QStringLiteral("matchId"), m2}, {QStringLiteral("reason"), QLatin1String(why)}}, cb); });
        };
        QVERIFY(rel("aborted").ok);
        QCOMPARE(rel("shutdown").upstreamCode, QStringLiteral("idempotency_conflict"));
        r = call([&](NestCallback cb) { nest->commitMatch(QJsonDocument(QJsonObject{{QStringLiteral("matchId"), m2}, {QStringLiteral("results"), results},
                                                                                     {QStringLiteral("uses"), QJsonArray{}}}).toJson(QJsonDocument::Compact), cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("reservation_closed"));
        // 3. negative codes from the real HTTP layer
        r = call([&](NestCallback cb) { nest->getReservation(uuid(), cb); });
        QCOMPARE(r.httpStatus, 404);
        QCOMPARE(r.upstreamCode, QStringLiteral("reservation_not_found"));
        QJsonObject unknown = body(uuid());
        QJsonArray ps = unknown.value(QStringLiteral("players")).toArray();
        QJsonObject p1 = ps.at(1).toObject();
        p1[QStringLiteral("playerId")] = uuid();
        ps[1] = p1;
        unknown[QStringLiteral("players")] = ps;
        r = call([&](NestCallback cb) { nest->reserveMatch(unknown, cb); });
        QCOMPARE(r.httpStatus, 404);
        QCOMPARE(r.upstreamCode, QStringLiteral("player_not_found"));
        QByteArray huge = bytes;
        huge.chop(1);
        huge += ",\"pad\":\"" + QByteArray(int(kCommitMaxBodyBytes), 'x') + "\"}";
        r = call([&](NestCallback cb) { nest->commitMatch(huge, cb); });
        QCOMPARE(r.httpStatus, 413);
        QCOMPARE(r.upstreamCode, QStringLiteral("request_too_large"));
    }

    // B: negative/fencing pipeline only (synthetic transcript; no positive replay claim)
    void verifierLeaseNegativePipeline() {
        if (env("BC_AB_P2P") != QLatin1String("1")) QSKIP("BC_AB_P2P!=1");
        const QString w = uuid(), rq = uuid();
        NestResult r = call([&](NestCallback cb) { nest->p2pClaim({{QStringLiteral("workerId"), w}, {QStringLiteral("requestId"), rq}}, cb); });
        QVERIFY2(r.ok, qPrintable(QStringLiteral("claim: ") + dump(r)));
        // same requestId replays the identical response
        NestResult again = call([&](NestCallback cb) { nest->p2pClaim({{QStringLiteral("workerId"), w}, {QStringLiteral("requestId"), rq}}, cb); });
        QCOMPARE(again.body, r.body);
        // requestId reused by another worker -> 409 idempotency_conflict
        NestResult other = call([&](NestCallback cb) { nest->p2pClaim({{QStringLiteral("workerId"), uuid()}, {QStringLiteral("requestId"), rq}}, cb); });
        QCOMPARE(other.upstreamCode, QStringLiteral("idempotency_conflict"));
        const QJsonArray ms = r.body.value(QStringLiteral("matches")).toArray();
        const QString fakeToken = QString(43, QLatin1Char('A'));
        if (ms.isEmpty()) {
            // nothing queued: unknown match -> 404 for renew
            r = call([&](NestCallback cb) { nest->p2pRenew({{QStringLiteral("matchId"), QStringLiteral("p2p-missing-0001")}, {QStringLiteral("workerId"), w},
                                                            {QStringLiteral("claimToken"), fakeToken}}, cb); });
            QCOMPARE(r.upstreamCode, QStringLiteral("match_not_found"));
            QSKIP("claim returned no work: seed a pending synthetic transcript to exercise fencing");
        }
        const QJsonObject e = ms.at(0).toObject();
        const QString matchId = e.value(QStringLiteral("registration")).toObject().value(QStringLiteral("matchId")).toString();
        const QString token = e.value(QStringLiteral("claimToken")).toString();
        QCOMPARE(token.size(), 43);
        QVERIFY(e.value(QStringLiteral("attempt")).toInteger() >= 1);
        QVERIFY(e.value(QStringLiteral("leaseUntil")).toInteger() <= e.value(QStringLiteral("expiresAt")).toInteger());
        // worker already holds a claim -> worker_busy
        r = call([&](NestCallback cb) { nest->p2pClaim({{QStringLiteral("workerId"), w}, {QStringLiteral("requestId"), uuid()}}, cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("worker_busy"));
        // renew ok; stale token -> claim_expired
        r = call([&](NestCallback cb) { nest->p2pRenew({{QStringLiteral("matchId"), matchId}, {QStringLiteral("workerId"), w}, {QStringLiteral("claimToken"), token}}, cb); });
        QVERIFY2(r.ok, qPrintable(dump(r)));
        r = call([&](NestCallback cb) { nest->p2pRenew({{QStringLiteral("matchId"), matchId}, {QStringLiteral("workerId"), w}, {QStringLiteral("claimToken"), fakeToken}}, cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_expired"));
        // tokenless reject on a nonterminal match in lease mode -> claim_required
        r = call([&](NestCallback cb) { nest->p2pReject(matchId, QStringLiteral("invalid_log"), cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_required"));
        // token-bound reject, then exact replay, then tokenless replay of a leased terminal match
        const QJsonObject rej{{QStringLiteral("matchId"), matchId}, {QStringLiteral("reason"), QStringLiteral("invalid_log")},
                              {QStringLiteral("workerId"), w}, {QStringLiteral("claimToken"), token}};
        r = call([&](NestCallback cb) { nest->p2pRejectClaimed(rej, cb); });
        QVERIFY2(r.ok, qPrintable(QStringLiteral("reject: ") + dump(r)));
        QCOMPARE(r.body.value(QStringLiteral("state")).toString(), QStringLiteral("rejected"));
        NestResult replay = call([&](NestCallback cb) { nest->p2pRejectClaimed(rej, cb); });
        QCOMPARE(replay.body, r.body);
        r = call([&](NestCallback cb) { nest->p2pReject(matchId, QStringLiteral("invalid_log"), cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_required"));
        QJsonObject wrong = rej;
        wrong[QStringLiteral("claimToken")] = fakeToken;
        r = call([&](NestCallback cb) { nest->p2pRejectClaimed(wrong, cb); });
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_expired"));
        r = call([&](NestCallback cb) { nest->p2pVerificationStats(cb); });
        QVERIFY2(r.ok && r.body.value(QStringLiteral("quarantined")).isDouble(), qPrintable(dump(r)));
        QVERIFY(!QJsonDocument(r.body).toJson().contains(token.toUtf8()));
    }
};

QTEST_GUILESS_MAIN(TstNestLiveAb)
#include "tst_nest_live_ab.moc"
