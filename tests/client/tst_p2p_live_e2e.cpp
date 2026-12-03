// Opt-in live end-to-end test of a REAL P2P match against a running backend (positive path).
// Skipped unless BC_P2P_E2E_URL is set; never started by ctest on its own.
//
// Environment:
//   BC_P2P_E2E_URL            backend base URL, e.g. http://127.0.0.1:3000 (client NestClient::urlAllowed:
//                             https://, or http:// only for localhost / 127.0.0.1)
//   BC_P2P_E2E_INTERNAL_KEY   backend INTERNAL_API_KEY (match registration + verifier lease routes)
//   BC_P2P_E2E_HOST_BEARER    player bearer token of the host account   (public test player)
//   BC_P2P_E2E_GUEST_BEARER   player bearer token of the guest account  (public test player)
//   BC_TICKET_KEYRING         trusted issuer keys, same format as the build-time CMake BC_TICKET_KEYRING:
//                             "kid=base64url(raw32 Ed25519 public key)[,kid=...]"; must contain "test-rfc8032-1".
// Each account must own at least 2 x item_slow and 1 x item_haste (reserved by the tickets below).
//
// Flow (only production client/server code on the wire; registration uses the edge's HttpNestClient::p2pRegister):
//  1. GET /v1/profile for both bearers -> account ids, coins, inventory before.
//  2. Two in-process P2PSession peers (fresh ephemeral session keys). bcs::HttpNestClient::p2pRegister
//     (POST /internal/v1/p2p/matches/register, body as Server::p2pRegisterAttempt builds it; host = players[0]).
//  3. Each peer's client NestClient::requestTicket(p2pCode, loadout) -> POST /v1/p2p/tickets with its bearer;
//     the ticket is verified by P2PSession::setOwnTicket against BC_TICKET_KEYRING.
//  4. P2PSession::startFromSignal (seed from registration) over real loopback TCP; GameSession runs the
//     lockstep. Local inputs come from a fixed per-frame script (deterministic regardless of timing) that
//     includes one item use per side (host item_slow on self, guest item_haste on enemy).
//  5. Both GameSession settlements (summary + inputLog + sessionSig) go through NestClient::settle
//     -> POST /v1/p2p/settle.
//  6. Server bcs::P2pVerifier in lease mode with bcs::HttpNestClient (internal key) claims, replays natively
//     and posts /verified. Then: state settled, rewards, item consumption + refund in profiles, and an exact
//     settle retry is idempotent (same terminal response, no second credit).
#include "GameSession.h"
#include "NestClient.h"
#include "P2PSession.h"
#include "P2pVerifier.h"
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QUuid>
#include <tuple>
#include <QtTest>

using namespace blockclash;

namespace {
QString env(const char* n) { return qEnvironmentVariable(n).trimmed(); }

struct Http { int status = 0; QJsonObject body; QByteArray raw; };
Http call(QNetworkAccessManager& nam, const QString& method, const QString& url, const QString& bearer,
          const QByteArray& body = {}) {
    QNetworkRequest req{QUrl(url)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (!bearer.isEmpty()) req.setRawHeader("Authorization", "Bearer " + bearer.toUtf8());
    req.setTransferTimeout(15000);
    QNetworkReply* r = method == QLatin1String("GET") ? nam.get(req) : nam.post(req, body);
    QEventLoop loop; QObject::connect(r, &QNetworkReply::finished, &loop, &QEventLoop::quit); loop.exec();
    Http h; h.status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); h.raw = r->readAll();
    h.body = QJsonDocument::fromJson(h.raw).object();
    r->deleteLater();
    return h;
}
int qty(const QJsonObject& profile, const QString& sku) {
    for (const auto& v : profile.value("inventory").toArray())
        if (v.toObject().value("sku").toString() == sku) return v.toObject().value("qty").toInt();
    return 0;
}
QString randomCode() {   // [A-Z0-9]{16} like the edge registration code; never recycled by the backend
    static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    QString s; for (int i = 0; i < 16; ++i) s += QLatin1Char(a[QRandomGenerator::global()->bounded(36)]);
    return s;
}
// Pure function of the frame: hard drops + some shifts/rotations; one item use. Tops out within seconds.
P2PSession::InputRec hostScript(qint64 f) {
    P2PSession::InputRec r;
    if (f % 15 == 0) r.keys = InHardDrop;
    else if (f % 30 == 5) r.keys = InLeft;
    else if (f % 30 == 20) r.keys = InRight;
    if (f == 60) r.item = proto::P2pItem{0, QStringLiteral("self")};    // item_slow (Self)
    return r;
}
P2PSession::InputRec guestScript(qint64 f) {
    P2PSession::InputRec r;
    if (f % 25 == 0) r.keys = InHardDrop;
    else if (f % 50 == 10) r.keys = InRotateCW;
    if (f == 90) r.item = proto::P2pItem{1, QStringLiteral("enemy")};   // item_haste (Opponent)
    return r;
}
}  // namespace

class TestP2pLiveE2e : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("BlockClashLiveE2eTest"));   // isolate QSettings
        QCoreApplication::setApplicationName(QStringLiteral("bc_p2p_live_e2e_tests"));
    }
    void realMatchSettlesThroughBackend() {
        const QString url = env("BC_P2P_E2E_URL");
        if (url.isEmpty())
            QSKIP("opt-in live backend test: set BC_P2P_E2E_URL, BC_P2P_E2E_INTERNAL_KEY, BC_P2P_E2E_HOST_BEARER, "
                  "BC_P2P_E2E_GUEST_BEARER and BC_TICKET_KEYRING (see tests/client/tst_p2p_live_e2e.cpp)");
        const QString internalKey = env("BC_P2P_E2E_INTERNAL_KEY"), hb = env("BC_P2P_E2E_HOST_BEARER"),
                      gb = env("BC_P2P_E2E_GUEST_BEARER"), ring = env("BC_TICKET_KEYRING");
        QVERIFY2(!internalKey.isEmpty() && !hb.isEmpty() && !gb.isEmpty() && !ring.isEmpty(),
                 "BC_P2P_E2E_URL is set but BC_P2P_E2E_INTERNAL_KEY / *_HOST_BEARER / *_GUEST_BEARER / BC_TICKET_KEYRING is missing");
        QVERIFY2(NestClient::urlAllowed(url, false), "BC_P2P_E2E_URL must be https:// or http://localhost|127.0.0.1");
        const bcp2p::Keyring keyring = bcp2p::TicketVerifier::parseKeyring(ring);
        QVERIFY2(keyring.contains(QStringLiteral("test-rfc8032-1")), "BC_TICKET_KEYRING must contain test-rfc8032-1=<base64url raw32>");
        const QString base = url.endsWith('/') ? url.chopped(1) : url;
        QNetworkAccessManager nam;

        // 1) accounts
        const Http hp0 = call(nam, "GET", base + "/v1/profile", hb), gp0 = call(nam, "GET", base + "/v1/profile", gb);
        QVERIFY2(hp0.status == 200 && gp0.status == 200, (hp0.raw + " | " + gp0.raw).constData());
        const QJsonObject hProf0 = hp0.body.value("profile").toObject(), gProf0 = gp0.body.value("profile").toObject();
        const QString hostId = hProf0.value("id").toString().toLower(), guestId = gProf0.value("id").toString().toLower();
        QVERIFY(!hostId.isEmpty() && !guestId.isEmpty() && hostId != guestId);
        for (const QJsonObject* p : {&hProf0, &gProf0})
            QVERIFY2(qty(*p, "item_slow") >= 2 && qty(*p, "item_haste") >= 1, "each test account needs >=2 item_slow and >=1 item_haste");

        // 2) peers + registration
        P2PSession host, join;
        host.newSession(); join.newSession();
        const QString matchId = "p2p-e2e-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString code = randomCode();
        const quint64 seed = QRandomGenerator::global()->generate64();
        const QJsonObject reg{{"matchId", matchId}, {"p2pCode", code}, {"seed", QString::number(seed)}, {"rulesVersion", "bc-rules-1"},
                              {"players", QJsonArray{QJsonObject{{"playerId", hostId}, {"sessionPubKey", host.sessionPublicKeyB64()}},
                                                     QJsonObject{{"playerId", guestId}, {"sessionPubKey", join.sessionPublicKeyB64()}}}}};
        // Registered through the edge's production client route (bcs::HttpNestClient::p2pRegister, the call
        // bcs::Server makes on p2p_join). The body mirrors Server::p2pRegisterAttempt; the full WebSocket
        // signaling path (offer/join -> register -> p2p_peer) is covered against MockNestClient in
        // tst_server_integration (p2pSignaling etc.), not here, to keep this test free of a running edge.
        bcs::HttpNestClient regNest(base, internalKey, 15000);
        auto registerOnce = [&]() {
            bcs::NestResult out; bool done = false;
            regNest.p2pRegister(reg, [&](const bcs::NestResult& r) { out = r; done = true; });
            (void)QTest::qWaitFor([&] { return done; }, 20000);   // !done -> httpStatus 0 fails the checks below
            return out;
        };
        const bcs::NestResult rr = registerOnce();
        QVERIFY2(rr.ok && rr.httpStatus == 200, qPrintable(rr.upstreamCode));
        QCOMPARE(rr.body.value("matchId").toString(), matchId);
        QVERIFY(rr.body.value("expiresAt").toInteger() > 0);
        QCOMPARE(registerOnce().httpStatus, 200);   // idempotent

        // 3) tickets through the client NestClient
        const bcp2p::TicketVerifier verifier(keyring);
        host.setTicketVerifier(verifier); join.setTicketVerifier(verifier);
        host.setExpectedPeerId(guestId); join.setExpectedPeerId(hostId);
        NestClient hn, jn;
        for (auto [n, s, b, id] : {std::tuple{&hn, &host, hb, hostId}, std::tuple{&jn, &join, gb, guestId}}) {
            n->setBaseUrl(base); n->setAuthForTest(b, id); n->setProperty("p2p", QVariant::fromValue(s));
        }
        const QVariantList loadout{QVariantMap{{"slot", 0}, {"sku", "item_slow"}, {"uses", 2}},
                                   QVariantMap{{"slot", 1}, {"sku", "item_haste"}, {"uses", 1}}};
        QSignalSpy th(&hn, &NestClient::ticketReceived), tj(&jn, &NestClient::ticketReceived);
        hn.requestTicket(code, loadout); jn.requestTicket(code, loadout);
        QTRY_VERIFY2_WITH_TIMEOUT(th.count() == 1, qPrintable(hn.ticketState() + " / " + host.ticketStatus()), 15000);
        QTRY_VERIFY2_WITH_TIMEOUT(tj.count() == 1, qPrintable(jn.ticketState() + " / " + join.ticketStatus()), 15000);
        QCOMPARE(host.ownTicket().matchId, matchId); QCOMPARE(host.ownTicket().seed, seed);
        QCOMPARE(join.ownTicket().playerId, guestId);

        // 4) live lockstep match over loopback TCP
        GameSession hg, jg;
        hg.setCountdownEnabled(false); jg.setCountdownEnabled(false);
        hg.setP2p(&host); jg.setP2p(&join);
        hg.setP2pInputScriptForTest(hostScript); jg.setP2pInputScriptForTest(guestScript);
        QSignalSpy desyncH(&host, &P2PSession::desync), desyncJ(&join, &P2PSession::desync);
        host.startFromSignal(QString(), 0, seed, true);
        QVERIFY2(host.listenPort() > 0, qPrintable(host.statusText()));
        join.startFromSignal(QStringLiteral("127.0.0.1"), host.listenPort(), seed, false);
        QTRY_VERIFY2_WITH_TIMEOUT(hg.mode() == int(GameSession::P2P) && jg.mode() == int(GameSession::P2P),
                                  qPrintable(host.statusText() + " / " + join.statusText()), 10000);
        QVERIFY(host.itemsEnabled() && join.itemsEnabled());
        QVERIFY(hg.itemsActive() && jg.itemsActive());
        QTRY_VERIFY_WITH_TIMEOUT(!hg.settlement().isEmpty() && !jg.settlement().isEmpty(), 120000);
        QCOMPARE(desyncH.count(), 0); QCOMPARE(desyncJ.count(), 0);
        const QJsonObject hs = hg.settlement(), js = jg.settlement();
        const QJsonObject sum = hs.value("summary").toObject();
        QCOMPARE(js.value("summary").toObject(), sum);
        QCOMPARE(sum.value("matchId").toString(), matchId);
        int uses = 0;
        for (const auto& row : hs.value("inputLog").toArray()) if (row.toArray().size() == 4) uses += row.toArray().at(3).toArray().size();
        QCOMPARE(uses, 2);   // one accepted item use per side
        const QString winnerId = sum.value("winnerId").toString();
        qInfo("live match %s finalFrame=%d winner=%s", qPrintable(matchId), sum.value("finalFrame").toInt(), qPrintable(winnerId));

        // 5) both peers submit through the client settle path
        hn.settle(hs);
        QTRY_VERIFY_WITH_TIMEOUT(!hn.busy(), 15000);
        QVERIFY2(!hn.settleState().contains(QStringLiteral("失敗")), qPrintable(hn.settleState()));
        jn.settle(js);
        QTRY_VERIFY_WITH_TIMEOUT(!jn.busy(), 15000);
        QVERIFY2(!jn.settleState().contains(QStringLiteral("失敗")), qPrintable(jn.settleState()));
        const QString statePath = base + "/v1/p2p/matches/" + matchId;
        QCOMPARE(call(nam, "GET", statePath, hb).body.value("state").toString(), QStringLiteral("pending_verification"));

        // 6) server verifier, lease mode
        std::map<QString, QByteArray> issuer;
        for (auto it = keyring.cbegin(); it != keyring.cend(); ++it) issuer[it.key()] = it.value();
        bcs::HttpNestClient nest(base, internalKey, 15000);
        bcs::Metrics metrics;
        bcs::P2pLeaseOptions lease;
        lease.enabled = true; lease.workerId = QUuid::createUuid().toString(QUuid::WithoutBraces); lease.backoffUnitMs = 200;
        bcs::P2pVerifier worker(&nest, issuer, 500, &metrics, nullptr, lease);
        worker.start(); worker.pollNow();
        QJsonObject st;
        QTRY_VERIFY2_WITH_TIMEOUT((st = call(nam, "GET", statePath, hb).body).value("state").toString() == QLatin1String("settled"),
                                  qPrintable(QStringLiteral("state=%1 posted=%2 claimFailures=%3").arg(st.value("state").toString())
                                                 .arg(worker.verdictsPosted()).arg(worker.claimFailures())), 90000);
        worker.stop();
        QVERIFY(worker.verdictsPosted() >= 1);

        // rewards: winner 25, other 10 (draw: 10 each); mmrDelta 0
        const QJsonArray results = st.value("result").toObject().value("results").toArray();
        QCOMPARE(results.size(), 2);
        QHash<QString, int> coins;
        for (const auto& v : results) { coins[v.toObject().value("playerId").toString()] = v.toObject().value("coins").toInt();
                                         QCOMPARE(v.toObject().value("mmrDelta").toInt(), 0); }
        QCOMPARE(coins.value(hostId), winnerId == hostId ? 25 : 10);
        QCOMPARE(coins.value(guestId), winnerId == guestId ? 25 : 10);
        QTRY_VERIFY_WITH_TIMEOUT(hn.settled() && jn.settled(), 30000);   // client poll sees the backend state
        QCOMPARE(hn.creditedCoins(), coins.value(hostId)); QCOMPARE(jn.creditedCoins(), coins.value(guestId));

        // consumption + refund: host used 1 slow (1 slow + 1 haste refunded), guest used 1 haste (2 slow refunded)
        const QJsonObject hProf1 = call(nam, "GET", base + "/v1/profile", hb).body.value("profile").toObject();
        const QJsonObject gProf1 = call(nam, "GET", base + "/v1/profile", gb).body.value("profile").toObject();
        QCOMPARE(qty(hProf1, "item_slow"), qty(hProf0, "item_slow") - 1);
        QCOMPARE(qty(hProf1, "item_haste"), qty(hProf0, "item_haste"));
        QCOMPARE(qty(gProf1, "item_slow"), qty(gProf0, "item_slow"));
        QCOMPARE(qty(gProf1, "item_haste"), qty(gProf0, "item_haste") - 1);
        QCOMPARE(hProf1.value("coins").toInt(), hProf0.value("coins").toInt() + coins.value(hostId));
        QCOMPARE(gProf1.value("coins").toInt(), gProf0.value("coins").toInt() + coins.value(guestId));

        // exact retry is idempotent: same terminal response, no second credit or consumption
        const QByteArray again = QJsonDocument(hs).toJson(QJsonDocument::Compact);
        const Http retry = call(nam, "POST", base + "/v1/p2p/settle", hb, again);
        QVERIFY2(retry.status == 200, retry.raw.constData());
        QCOMPARE(retry.body.value("state").toString(), QStringLiteral("settled"));
        QCOMPARE(retry.body.value("results").toArray(), results);
        const Http retry2 = call(nam, "POST", base + "/v1/p2p/settle", hb, again);
        QCOMPARE(retry2.body, retry.body);
        const QJsonObject hProf2 = call(nam, "GET", base + "/v1/profile", hb).body.value("profile").toObject();
        QCOMPARE(hProf2.value("coins").toInt(), hProf1.value("coins").toInt());
        QCOMPARE(qty(hProf2, "item_slow"), qty(hProf1, "item_slow"));
        hg.quit(); jg.quit();
    }
};

QTEST_GUILESS_MAIN(TestP2pLiveE2e)
#include "tst_p2p_live_e2e.moc"
