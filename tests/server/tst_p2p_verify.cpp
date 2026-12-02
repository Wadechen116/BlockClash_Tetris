// P2P verifier tests.
//  1. Interop with the REAL backend implementation: data/p2p_interop_vectors.json is produced by
//     data/gen_p2p_interop.js from backend/dist (transcript.ts / crypto.ts / item-rules.ts), plus the
//     backend's public bc-ticket-v1 vector. Canonical log/summary bytes, hashes, Ed25519 result and
//     ticket signatures and the rules document must match byte for byte.
//  2. Full verification of a queue entry shaped exactly like P2pService.pendingVerifications()
//     ({registration, rules, summary, summaryHash, inputLogHash, inputLog, tickets,
//     signatures:[{player_id, session_sig}], expiresAt}) built from a real simulated game, plus
//     every rejection / unverifiable path.
//  3. The poller posts /verified or /reject through INestClient, and nothing for unverifiable.
#include "CanonicalJson.h"
#include "ItemRulesDoc.h"
#include "Log.h"
#include "MatchSim.h"
#include "NestClient.h"
#include "P2pVerifier.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>
#include <QDateTime>
#include <atomic>
#include <QThread>
#include <QThreadPool>
#include <QUuid>
#include <sodium.h>

using namespace bcs;

namespace {
QJsonObject loadJson(const char* name) {
    QFile f(QStringLiteral(BC_TEST_DATA_DIR "/") + QLatin1String(name));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}
QByteArray b64u(const QByteArray& raw) { return raw.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals); }
QByteArray unb64u(const QString& s) {
    return QByteArray::fromBase64(s.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}
QString sha(const QByteArray& b) { return QString::fromLatin1(QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex()); }

struct Key {
    unsigned char pk[32], sk[64];
    explicit Key(const QString& seedHex) {
        const QByteArray seed = QByteArray::fromHex(seedHex.toLatin1());
        crypto_sign_seed_keypair(pk, sk, reinterpret_cast<const unsigned char*>(seed.constData()));
    }
    QByteArray pub() const { return QByteArray(reinterpret_cast<const char*>(pk), 32); }
    QByteArray sign(const QByteArray& m) const {
        unsigned char sig[64];
        crypto_sign_detached(sig, nullptr, reinterpret_cast<const unsigned char*>(m.constData()), static_cast<unsigned long long>(m.size()), sk);
        return QByteArray(reinterpret_cast<const char*>(sig), 64);
    }
};

const QString kHost = QStringLiteral("11111111-1111-4111-8111-111111111111");
const QString kGuest = QStringLiteral("22222222-2222-4222-8222-222222222222");
const QString kMatch = QStringLiteral("p2p-match-0001");
const quint64 kSeed = 18446744073709551557ull;

struct Game {
    QJsonArray log;
    int finalFrame = 0;
    int winner = -1;
    QString stateHash;
};

// Host keeps hard-dropping (tops out); guest idles. Item uses: host slot 0 (item_haste -> guest)
// at frame 10, guest slot 3 (item_slow -> self) at frame 20.
Game playGame(const ItemRulesBinding& rules) {
    std::vector<Loadout> lo{{{0, rules.bySku(QStringLiteral("item_haste"))->itemId, 2}},
                            {{3, rules.bySku(QStringLiteral("item_slow"))->itemId, 1}}};
    MatchSim sim(kSeed, {0, 1}, GarbageStrategy::Rotate, lo, 1);
    Game g;
    for (int f = 0; !sim.finished() && f < 54000; ++f) {
        QJsonArray uses;
        if (f == 10) { sim.useItem(0, 0, 1, nullptr); uses.append(QJsonObject{{QStringLiteral("slot"), 0}, {QStringLiteral("player"), 0}, {QStringLiteral("target"), 1}}); }
        if (f == 20) { sim.useItem(1, 3, 1, nullptr); uses.append(QJsonObject{{QStringLiteral("slot"), 3}, {QStringLiteral("player"), 1}, {QStringLiteral("target"), 1}}); }
        const int hk = (f % 6 == 1) ? 8 : 0;   // edge-triggered hard drop every 6 frames
        QJsonArray row{f, hk, 0};
        if (!uses.isEmpty()) row.append(uses);
        g.log.append(row);
        sim.step({static_cast<uint16_t>(hk), 0}, nullptr);
    }
    g.finalFrame = static_cast<int>(sim.frame());
    g.winner = sim.winnerTeam();
    g.stateHash = p2pFinalStateHash(sim.game(0).stateBytes(), sim.game(1).stateBytes());
    return g;
}

struct EntryBuilder {
    QJsonObject vectors;
    Key issuer{QStringLiteral("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60")};
    Key host, guest;
    EntryBuilder(const QJsonObject& v)
        : vectors(v), host(v.value(QStringLiteral("hostSeedHex")).toString()), guest(v.value(QStringLiteral("guestSeedHex")).toString()) {}

    QJsonObject ticket(bool isHost, const QString& kid = QStringLiteral("test-rfc8032-1")) const {
        QJsonObject t{{QStringLiteral("v"), 1}, {QStringLiteral("kid"), kid},
                      {QStringLiteral("ticketId"), isHost ? QStringLiteral("ticket-host") : QStringLiteral("ticket-guest")},
                      {QStringLiteral("matchId"), kMatch}, {QStringLiteral("seed"), QString::number(kSeed)},
                      {QStringLiteral("playerId"), isHost ? kHost : kGuest}, {QStringLiteral("peerPlayerId"), isHost ? kGuest : kHost},
                      {QStringLiteral("items"), isHost ? QJsonArray{QJsonObject{{QStringLiteral("slot"), 0}, {QStringLiteral("sku"), QStringLiteral("item_haste")}, {QStringLiteral("uses"), 2}}}
                                                       : QJsonArray{QJsonObject{{QStringLiteral("slot"), 3}, {QStringLiteral("sku"), QStringLiteral("item_slow")}, {QStringLiteral("uses"), 1}}}},
                      {QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")},
                      {QStringLiteral("sessionPubKey"), QString::fromLatin1(b64u(isHost ? host.pub() : guest.pub()))},
                      {QStringLiteral("issuedAt"), 1735689600}, {QStringLiteral("expiresAt"), 1735690500}};
        t.insert(QStringLiteral("sig"), QString::fromLatin1(b64u(issuer.sign(QByteArray("Tetris/P2P/ticket/v1", 20) + '\0' + *canonicalJson(t)))));
        return t;
    }
    // Builds a consistent, correctly signed entry for `log`; summary fields can be overridden.
    QJsonObject entry(const QJsonArray& log, int finalFrame, const QJsonValue& winnerId, const QString& stateHash,
                      const QString& kid = QStringLiteral("test-rfc8032-1")) const {
        QString err;
        const QByteArray canon = canonicalInputLog(log, finalFrame, &err);
        const QJsonObject summary{{QStringLiteral("v"), 1}, {QStringLiteral("matchId"), kMatch},
                                  {QStringLiteral("ticketIds"), QJsonArray{QStringLiteral("ticket-host"), QStringLiteral("ticket-guest")}},
                                  {QStringLiteral("finalFrame"), finalFrame}, {QStringLiteral("inputLogHash"), sha(canon)},
                                  {QStringLiteral("finalStateHash"), stateHash}, {QStringLiteral("winnerId"), winnerId},
                                  {QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")}};
        const QByteArray sb = *canonicalJson(summary);
        const QByteArray msg = QByteArray("Tetris/P2P/result/v1", 20) + '\0' + sb;
        return QJsonObject{
            {QStringLiteral("registration"), QJsonObject{{QStringLiteral("matchId"), kMatch}, {QStringLiteral("p2pCode"), QStringLiteral("ABC123")},
                {QStringLiteral("seed"), QString::number(kSeed)}, {QStringLiteral("rulesVersion"), QStringLiteral("bc-rules-1")},
                {QStringLiteral("players"), QJsonArray{
                    QJsonObject{{QStringLiteral("playerId"), kHost}, {QStringLiteral("sessionPubKey"), QString::fromLatin1(b64u(host.pub()))}},
                    QJsonObject{{QStringLiteral("playerId"), kGuest}, {QStringLiteral("sessionPubKey"), QString::fromLatin1(b64u(guest.pub()))}}}}}},
            {QStringLiteral("rules"), vectors.value(QStringLiteral("rules"))},
            {QStringLiteral("summary"), summary}, {QStringLiteral("summaryHash"), sha(sb)}, {QStringLiteral("inputLogHash"), sha(canon)},
            {QStringLiteral("inputLog"), log},
            {QStringLiteral("tickets"), QJsonArray{ticket(false, kid), ticket(true, kid)}},   // order not guaranteed by the queue
            {QStringLiteral("signatures"), QJsonArray{
                QJsonObject{{QStringLiteral("player_id"), kHost}, {QStringLiteral("session_sig"), QString::fromLatin1(b64u(host.sign(msg)))}},
                QJsonObject{{QStringLiteral("player_id"), kGuest}, {QStringLiteral("session_sig"), QString::fromLatin1(b64u(guest.sign(msg)))}}}},
            {QStringLiteral("expiresAt"), 1735691400}};
    }
};
}  // namespace

class TstP2pVerify : public QObject {
    Q_OBJECT
    QJsonObject v;
    std::map<QString, QByteArray> keys;
    std::optional<ItemRulesBinding> rules;

private slots:
    void initTestCase() {
        Log::setSink([](const QByteArray&) {});
        QVERIFY(sodium_init() >= 0);
        v = loadJson("p2p_interop_vectors.json");
        QVERIFY(!v.isEmpty());
        keys[QStringLiteral("test-rfc8032-1")] = unb64u(v.value(QStringLiteral("issuerPubKey")).toString());
        QString err;
        rules = parseItemRules(v.value(QStringLiteral("rules")).toObject(), &err);
        QVERIFY2(rules, qPrintable(err));
    }

    void backendInterop() {
        // rules document: backend itemRules() == mock catalog rules, hash verified
        QCOMPARE(v.value(QStringLiteral("rules")).toObject(), MockNestClient::rulesDocument());
        QCOMPARE(rules->contentHash, QStringLiteral("e5093a631914e8ed24c222776a29a0f9b379aab33e8416122608a440572badfa"));
        QCOMPARE(rules->bySku(QStringLiteral("item_haste"))->itemId, uint16_t(1));
        QCOMPARE(rules->bySku(QStringLiteral("item_slow"))->itemId, uint16_t(2));
        QCOMPARE(rules->bySku(QStringLiteral("item_obscure"))->itemId, uint16_t(3));
        QJsonObject tampered = v.value(QStringLiteral("rules")).toObject();
        QJsonArray items = tampered.value(QStringLiteral("items")).toArray();
        QJsonObject i0 = items[0].toObject();
        i0[QStringLiteral("cooldownFrames")] = 1;
        items[0] = i0;
        tampered[QStringLiteral("items")] = items;
        QString err;
        QVERIFY(!parseItemRules(tampered, &err));            // content hash
        QCOMPARE(err, QStringLiteral("content_hash_mismatch"));
        // input log canonical bytes and hash (jsonb key order slot,player,target is re-canonicalized)
        const QByteArray canon = canonicalInputLog(v.value(QStringLiteral("inputLog")), v.value(QStringLiteral("finalFrame")).toInt(), &err);
        QCOMPARE(QString::fromUtf8(canon), v.value(QStringLiteral("inputLogCanonical")).toString());
        QCOMPARE(sha(canon), v.value(QStringLiteral("inputLogHash")).toString());
        // summary canonical bytes, hash and Node-produced Ed25519 result signature
        const auto sb = canonicalJson(v.value(QStringLiteral("summary")));
        QVERIFY(sb);
        QCOMPARE(QString::fromUtf8(*sb), v.value(QStringLiteral("summaryCanonical")).toString());
        QCOMPARE(sha(*sb), v.value(QStringLiteral("summaryHash")).toString());
        const QByteArray msg = QByteArray("Tetris/P2P/result/v1", 20) + '\0' + *sb;
        QVERIFY(ed25519Verify(unb64u(v.value(QStringLiteral("hostPubKey")).toString()), msg, unb64u(v.value(QStringLiteral("hostResultSig")).toString())));
        QVERIFY(!ed25519Verify(unb64u(v.value(QStringLiteral("guestPubKey")).toString()), msg, unb64u(v.value(QStringLiteral("hostResultSig")).toString())));
        // our deterministic Ed25519 (libsodium) produces the same signature as Node
        EntryBuilder b(v);
        QCOMPARE(QString::fromLatin1(b64u(b.host.sign(msg))), v.value(QStringLiteral("hostResultSig")).toString());
        QCOMPARE(QString::fromLatin1(b64u(b.host.pub())), v.value(QStringLiteral("hostPubKey")).toString());
        // Node-signed ticket verifies with the issuer key
        QJsonObject t = v.value(QStringLiteral("ticket")).toObject();
        const QByteArray sig = unb64u(t.take(QStringLiteral("sig")).toString());
        QVERIFY(ed25519Verify(keys.begin()->second, QByteArray("Tetris/P2P/ticket/v1", 20) + '\0' + *canonicalJson(t), sig));
        // backend public bc-ticket-v1 vector
        QFile f(QStringLiteral(BC_TEST_DATA_DIR "/../../../backend/test-vectors/p2p-ticket-v1.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject tv = QJsonDocument::fromJson(f.readAll()).object();
        const auto cu = canonicalJson(tv.value(QStringLiteral("unsigned")));
        QCOMPARE(QString::fromUtf8(*cu), tv.value(QStringLiteral("canonicalUnsignedUtf8")).toString());
        QVERIFY(ed25519Verify(QByteArray::fromHex(tv.value(QStringLiteral("publicKeyRawHex")).toString().toLatin1()),
                              QByteArray::fromHex(tv.value(QStringLiteral("signingBytesHex")).toString().toLatin1()),
                              QByteArray::fromHex(tv.value(QStringLiteral("signatureHex")).toString().toLatin1())));
        // canonical encoder rejects what the contract rejects
        QVERIFY(!canonicalJson(QJsonValue(1.5)));
        QVERIFY(!canonicalJson(QJsonValue(9007199254740992.0)));
        QVERIFY(!canonicalJson(QJsonValue(QStringLiteral("é"))));   // not NFC
        QCOMPARE(*canonicalJson(QJsonObject{{QStringLiteral("b"), QStringLiteral("\x01\n/")}, {QStringLiteral("a"), 1}}),
                 QByteArray("{\"a\":1,\"b\":\"\\u0001\\n/\"}"));
        // log format violations
        QVERIFY(canonicalInputLog(QJsonArray{QJsonArray{1, 0, 0}}, 1, &err).isEmpty());          // must start at 0
        QVERIFY(canonicalInputLog(QJsonArray{QJsonArray{0, 256, 0}}, 1, &err).isEmpty());        // keys 0..255
        QVERIFY(canonicalInputLog(QJsonArray{QJsonArray{0, 0, 0}}, 2, &err).isEmpty());          // every frame
        QVERIFY(canonicalInputLog(QJsonArray{QJsonArray{0, 0, 0, QJsonArray{QJsonObject{{QStringLiteral("player"), 0}, {QStringLiteral("slot"), 8}, {QStringLiteral("target"), 1}}}}}, 1, &err).isEmpty());
        QVERIFY(canonicalInputLog(QJsonArray{QJsonArray{0, 0, 0}}, 54001, &err).isEmpty());
    }

    void stateDigestDefinition() {
        // SHA256("Tetris/P2P/state/v1" 0x00 || u32le len || host || u32le len || guest)
        const std::vector<uint8_t> h{1, 2, 3}, g{4};
        QByteArray m("Tetris/P2P/state/v1", 19);
        m += '\0';
        m += QByteArray::fromHex("03000000010203") + QByteArray::fromHex("0100000004");
        QCOMPARE(p2pFinalStateHash(h, g), sha(m));
        QVERIFY(p2pFinalStateHash(h, g) != p2pFinalStateHash(g, h));
    }

    void verifiesRealGame() {
        const Game g = playGame(*rules);
        QVERIFY2(g.finalFrame > 30 && g.finalFrame < 54000, qPrintable(QString::number(g.finalFrame)));
        QCOMPARE(g.winner, 1);
        EntryBuilder b(v);
        const P2pDecision d = verifyP2pMatch(b.entry(g.log, g.finalFrame, kGuest, g.stateHash), keys);
        QVERIFY2(d.kind == P2pDecision::Verified, qPrintable(d.reason + QLatin1Char(' ') + d.detail));
        QCOMPARE(d.verdict.keys(), QStringList({QStringLiteral("consumed"), QStringLiteral("inputLogHash"), QStringLiteral("matchId"),
                                                QStringLiteral("summaryHash"), QStringLiteral("winnerId")}));
        QCOMPARE(d.verdict.value(QStringLiteral("winnerId")).toString(), kGuest);
        const QJsonArray c = d.verdict.value(QStringLiteral("consumed")).toArray();
        QCOMPARE(c.size(), 2);
        QCOMPARE(c[0].toObject(), (QJsonObject{{QStringLiteral("playerId"), kHost}, {QStringLiteral("sku"), QStringLiteral("item_haste")}, {QStringLiteral("uses"), 1}}));
        QCOMPARE(c[1].toObject(), (QJsonObject{{QStringLiteral("playerId"), kGuest}, {QStringLiteral("sku"), QStringLiteral("item_slow")}, {QStringLiteral("uses"), 1}}));
    }

    void rejectsAndUnverifiable() {
        const Game g = playGame(*rules);
        EntryBuilder b(v);
        auto check = [&](const QJsonObject& e, P2pDecision::Kind k, const char* reason) {
            const P2pDecision d = verifyP2pMatch(e, keys);
            QVERIFY2(d.kind == k && d.reason == QLatin1String(reason), qPrintable(d.reason + QLatin1Char(' ') + d.detail));
        };
        // claims that disagree with the replay (consistently hashed and signed by both peers)
        check(b.entry(g.log, g.finalFrame, kHost, g.stateHash), P2pDecision::Rejected, "winner_mismatch");
        check(b.entry(g.log, g.finalFrame, kGuest, QString(64, QLatin1Char('0'))), P2pDecision::Rejected, "state_hash_mismatch");
        QJsonArray shorter = g.log;
        while (shorter.size() > g.finalFrame - 5) shorter.removeLast();
        check(b.entry(shorter, g.finalFrame - 5, QJsonValue(QJsonValue::Null), g.stateHash), P2pDecision::Rejected, "game_not_finished");
        QJsonArray longer = g.log;
        longer.append(QJsonArray{g.finalFrame, 0, 0});
        check(b.entry(longer, g.finalFrame + 1, kGuest, g.stateHash), P2pDecision::Rejected, "frames_after_game_end");
        // illegal item uses: wrong target, beyond allowance, cooldown
        QJsonArray badTarget = g.log;
        QJsonArray r = badTarget[30].toArray();
        r.append(QJsonArray{QJsonObject{{QStringLiteral("player"), 0}, {QStringLiteral("slot"), 0}, {QStringLiteral("target"), 0}}});
        badTarget[30] = r;
        check(b.entry(badTarget, g.finalFrame, kGuest, g.stateHash), P2pDecision::Rejected, "invalid_item_use");
        QJsonArray cooldown = g.log;
        r = cooldown[11].toArray();
        r.append(QJsonArray{QJsonObject{{QStringLiteral("player"), 0}, {QStringLiteral("slot"), 0}, {QStringLiteral("target"), 1}}});
        cooldown[11] = r;
        check(b.entry(cooldown, g.finalFrame, kGuest, g.stateHash), P2pDecision::Rejected, "invalid_item_use");
        QJsonArray unreserved = g.log;
        r = unreserved[12].toArray();
        r.append(QJsonArray{QJsonObject{{QStringLiteral("player"), 1}, {QStringLiteral("slot"), 0}, {QStringLiteral("target"), 0}}});
        unreserved[12] = r;
        check(b.entry(unreserved, g.finalFrame, kGuest, g.stateHash), P2pDecision::Rejected, "invalid_item_use");
        // tampering after signing
        QJsonObject e = b.entry(g.log, g.finalFrame, kGuest, g.stateHash);
        QJsonArray tl = e.value(QStringLiteral("inputLog")).toArray();
        tl[5] = QJsonArray{5, 4, 0};
        e[QStringLiteral("inputLog")] = tl;
        check(e, P2pDecision::Rejected, "input_hash_mismatch");
        e = b.entry(g.log, g.finalFrame, kGuest, g.stateHash);
        QJsonArray sigs = e.value(QStringLiteral("signatures")).toArray();
        QJsonObject s0 = sigs[0].toObject();
        s0[QStringLiteral("session_sig")] = sigs[1].toObject().value(QStringLiteral("session_sig"));   // guest's sig as host's
        sigs[0] = s0;
        e[QStringLiteral("signatures")] = sigs;
        check(e, P2pDecision::Rejected, "invalid_result_signature");
        e = b.entry(g.log, g.finalFrame, kGuest, g.stateHash);
        QJsonArray ts = e.value(QStringLiteral("tickets")).toArray();
        QJsonObject t0 = ts[0].toObject();
        QJsonArray it{QJsonObject{{QStringLiteral("slot"), 3}, {QStringLiteral("sku"), QStringLiteral("item_slow")}, {QStringLiteral("uses"), 9}}};
        t0[QStringLiteral("items")] = it;   // inflated allowance, signature no longer matches
        ts[0] = t0;
        e[QStringLiteral("tickets")] = ts;
        check(e, P2pDecision::Rejected, "invalid_ticket_signature");
        e = b.entry(g.log, g.finalFrame, kGuest, g.stateHash);
        e[QStringLiteral("summaryHash")] = QString(64, QLatin1Char('1'));
        check(e, P2pDecision::Rejected, "summary_hash_mismatch");
        // worker cannot decide -> nothing is claimed
        check(b.entry(g.log, g.finalFrame, kGuest, g.stateHash, QStringLiteral("unknown-kid")), P2pDecision::Unverifiable, "issuer_key_unknown");
        e = b.entry(g.log, g.finalFrame, kGuest, g.stateHash);
        QJsonObject rl = e.value(QStringLiteral("rules")).toObject();
        rl[QStringLiteral("rulesVersion")] = QStringLiteral("bc-rules-2");
        e[QStringLiteral("rules")] = rl;
        check(e, P2pDecision::Unverifiable, "unsupported_rules");
    }

    void pollerPostsVerdicts() {
        const Game g = playGame(*rules);
        EntryBuilder b(v);
        MockNestClient nest;
        Metrics m;
        nest.p2pQueue.push_back(b.entry(g.log, g.finalFrame, kGuest, g.stateHash));
        nest.p2pQueue.push_back(b.entry(g.log, g.finalFrame, kHost, g.stateHash));
        P2pVerifier pv(&nest, keys, 100000, &m);
        pv.pollNow();
        QTRY_COMPARE(nest.p2pVerdicts.size(), size_t(1));
        const QJsonObject ver = nest.p2pVerdicts[0].value(QStringLiteral("verified")).toObject();
        QCOMPARE(ver.value(QStringLiteral("winnerId")).toString(), kGuest);
        QTRY_COMPARE(pv.verdictsPosted(), qint64(1));
        pv.pollNow();
        QTRY_COMPARE(nest.p2pVerdicts.size(), size_t(2));
        QCOMPARE(nest.p2pVerdicts[1].value(QStringLiteral("reject")).toObject().value(QStringLiteral("reason")).toString(),
                 QStringLiteral("winner_mismatch"));
        // unverifiable: no verdict at all (never fake success), head entry is not re-run in a spin
        P2pVerifier noKeys(&nest, {}, 100000, &m);
        nest.p2pQueue.push_back(b.entry(g.log, g.finalFrame, kGuest, g.stateHash));
        noKeys.pollNow();
        QTRY_COMPARE(m.p2pUnverifiable, quint64(1));
        noKeys.pollNow();
        QTest::qWait(200);
        QCOMPARE(m.p2pUnverifiable, quint64(1));
        QCOMPARE(nest.p2pVerdicts.size(), size_t(2));
        QCOMPARE(m.p2pVerified, quint64(1));
        QCOMPARE(m.p2pRejected, quint64(1));
    }

    // ---------------- lease mode (backend/P2P_VERIFIER_LEASE_V1.md; contract mock) ----------------
private:
    QJsonObject leaseEntry(const QJsonValue& winner) {
        const Game g = playGame(*rules);
        EntryBuilder b(v);
        QJsonObject e = b.entry(g.log, g.finalFrame, winner, g.stateHash);
        e[QStringLiteral("expiresAt")] = QDateTime::currentSecsSinceEpoch() + 1800;
        return e;
    }
    static P2pLeaseOptions opts(const QString& w, int renewMs = 50, int leaseMs = 60000) {
        P2pLeaseOptions o;
        o.enabled = true;
        o.workerId = w;
        o.renewMs = renewMs;
        o.leaseMs = leaseMs;
        o.backoffUnitMs = 10;
        return o;
    }
    // Parks the global pool so a claimed replay waits until release() (renewal keeps running).
    struct PoolBlock {
        std::atomic<bool> go{false};
        int saved;
        PoolBlock() : saved(QThreadPool::globalInstance()->maxThreadCount()) {
            QThreadPool::globalInstance()->setMaxThreadCount(1);
            QThreadPool::globalInstance()->start([this]() { while (!go.load()) QThread::msleep(5); });
        }
        void release() { go = true; QThreadPool::globalInstance()->waitForDone(); QThreadPool::globalInstance()->setMaxThreadCount(saved); }
        ~PoolBlock() { if (!go) release(); }
    };

private slots:

    void leaseVerifiedAndRejectAreTokenBound() {
        MockNestClient nest;
        nest.p2pLeaseMode = true;
        Metrics m;
        nest.addP2pLeaseEntry(leaseEntry(kGuest));
        const QString w = QUuid::createUuid().toString(QUuid::WithoutBraces);
        P2pVerifier pv(&nest, keys, 100000, &m, nullptr, opts(w));
        pv.pollNow();
        QTRY_COMPARE(pv.verdictsPosted(), qint64(1));
        const QJsonObject ver = nest.p2pVerdicts.at(0).value(QStringLiteral("verified")).toObject();
        QCOMPARE(ver.value(QStringLiteral("workerId")).toString(), w);
        QCOMPARE(ver.value(QStringLiteral("claimToken")).toString(), nest.p2pLeases[0].token);
        QCOMPARE(ver.value(QStringLiteral("claimToken")).toString().size(), 43);
        QCOMPARE(nest.p2pLeases[0].state, QStringLiteral("terminal"));
        QVERIFY(nest.renewCalls >= 1);
        QVERIFY(!pv.holdingClaim());
        QVERIFY(pv.pendingRequestId().isEmpty());
        // terminal replay: same verdict + token ok; other verdict conflicts; other token is not authorized
        const QJsonObject same = ver;
        bool done = false;
        NestResult r;
        nest.p2pVerified(same, [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QVERIFY(r.ok);
        QJsonObject other = ver;
        other[QStringLiteral("winnerId")] = kHost;
        done = false;
        nest.p2pVerified(other, [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));
        QJsonObject stranger = ver;
        stranger[QStringLiteral("claimToken")] = QString(43, QLatin1Char('A'));
        done = false;
        nest.p2pVerified(stranger, [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_expired"));
        // owner exists but another worker id with the winning token -> claim_expired (terminal_worker_id check)
        QJsonObject otherWorker = ver;
        otherWorker[QStringLiteral("workerId")] = QUuid::createUuid().toString(QUuid::WithoutBraces);
        done = false;
        nest.p2pVerified(otherWorker, [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_expired"));
        // only one ownership field -> 409 claim_required (lease-contracts.ts leaseOwner)
        QJsonObject partial = ver;
        partial.remove(QStringLiteral("claimToken"));
        done = false;
        nest.p2pVerified(partial, [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.httpStatus, 409);
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_required"));
        // reject is bound to the token too; tokenless reject in lease mode -> claim_required
        MockNestClient nest2;   // same transcript claiming the wrong winner -> token-bound reject
        nest2.p2pLeaseMode = true;
        nest2.addP2pLeaseEntry(leaseEntry(kHost));
        P2pVerifier pv2(&nest2, keys, 100000, &m, nullptr, opts(w));
        pv2.pollNow();
        QTRY_COMPARE(pv2.verdictsPosted(), qint64(1));
        const QJsonObject rej = nest2.p2pVerdicts.back().value(QStringLiteral("reject")).toObject();
        QCOMPARE(rej.keys().size(), 4);
        QCOMPARE(rej.value(QStringLiteral("reason")).toString(), QStringLiteral("winner_mismatch"));
        QCOMPARE(rej.value(QStringLiteral("claimToken")).toString(), nest2.p2pLeases[0].token);
        done = false;
        nest2.p2pReject(kMatch, QStringLiteral("winner_mismatch"), [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_required"));   // previously leased: tokenless replay never allowed
        QCOMPARE(m.p2pVerified, quint64(1));
        QCOMPARE(m.p2pRejected, quint64(1));
    }

    // Mock alignment with backend verifier-leases.ts / p2p.service.ts fencedMatch (Codex msg 079)
    void leaseMockBackendAlignment() {
        MockNestClient nest;
        nest.p2pLeaseMode = true;
        nest.addP2pLeaseEntry(leaseEntry(kGuest));
        auto run = [&](const std::function<void(NestCallback)>& f) {
            NestResult out; bool done = false;
            f([&](const NestResult& x) { out = x; done = true; });
            (void)QTest::qWaitFor([&] { return done; }, 5000);
            return out;
        };
        const QString w = QUuid::createUuid().toString(QUuid::WithoutBraces);
        NestResult r = run([&](NestCallback cb) { nest.p2pClaim({{QStringLiteral("workerId"), w}, {QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces)}}, cb); });
        QVERIFY(r.ok);
        const QString token = r.body.value(QStringLiteral("matches")).toArray().at(0).toObject().value(QStringLiteral("claimToken")).toString();
        const QJsonObject rel{{QStringLiteral("matchId"), kMatch}, {QStringLiteral("workerId"), w}, {QStringLiteral("claimToken"), token},
                              {QStringLiteral("reason"), QStringLiteral("transient_failure")}};
        QVERIFY(run([&](NestCallback cb) { nest.p2pRelinquish(rel, cb); }).ok);
        QJsonObject relOther = rel;   // recorded relinquish replayed by another worker -> claim_expired
        relOther[QStringLiteral("workerId")] = QUuid::createUuid().toString(QUuid::WithoutBraces);
        QCOMPARE(run([&](NestCallback cb) { nest.p2pRelinquish(relOther, cb); }).upstreamCode, QStringLiteral("claim_expired"));
        QJsonObject relReason = rel;
        relReason[QStringLiteral("reason")] = QStringLiteral("shutdown");
        QCOMPARE(run([&](NestCallback cb) { nest.p2pRelinquish(relReason, cb); }).upstreamCode, QStringLiteral("idempotency_conflict"));
        // first verdict at the match deadline: expiry wins (state expired), 409 claim_expired
        nest.clockOffsetSec = 2;
        r = run([&](NestCallback cb) { nest.p2pClaim({{QStringLiteral("workerId"), w}, {QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces)}}, cb); });
        QVERIFY(r.ok);
        const QJsonObject e = r.body.value(QStringLiteral("matches")).toArray().at(0).toObject();
        nest.clockOffsetSec = e.value(QStringLiteral("expiresAt")).toInteger() - QDateTime::currentSecsSinceEpoch();
        const QJsonObject rej{{QStringLiteral("matchId"), kMatch}, {QStringLiteral("reason"), QStringLiteral("invalid_log")},
                              {QStringLiteral("workerId"), w}, {QStringLiteral("claimToken"), e.value(QStringLiteral("claimToken")).toString()}};
        QCOMPARE(run([&](NestCallback cb) { nest.p2pRejectClaimed(rej, cb); }).upstreamCode, QStringLiteral("claim_expired"));
        QCOMPARE(nest.p2pLeases[0].state, QStringLiteral("expired"));
    }

    void leaseDeploymentReplayException() {
        MockNestClient nest;
        nest.p2pLeaseMode = true;
        nest.addP2pLeaseEntry(leaseEntry(kGuest));
        auto& l = nest.p2pLeases[0];   // finalized while leases were OFF: no attempt history
        l.state = QStringLiteral("terminal");
        l.terminalBody = QJsonObject{{QStringLiteral("matchId"), kMatch}, {QStringLiteral("reason"), QStringLiteral("winner_mismatch")},
                                     {QStringLiteral("kind"), QStringLiteral("reject")}};
        l.terminalResponse = QJsonObject{{QStringLiteral("matchId"), kMatch}, {QStringLiteral("state"), QStringLiteral("rejected")}};
        NestResult r;
        bool done = false;
        nest.p2pReject(kMatch, QStringLiteral("winner_mismatch"), [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QVERIFY(r.ok);
        done = false;
        nest.p2pReject(kMatch, QStringLiteral("invalid_replay"), [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));
        // a nonterminal match still requires a claim
        nest.addP2pLeaseEntry([&] { QJsonObject e = leaseEntry(kGuest); QJsonObject reg = e[QStringLiteral("registration")].toObject();
                                    reg[QStringLiteral("matchId")] = QStringLiteral("p2p-match-0003"); e[QStringLiteral("registration")] = reg; return e; }());
        done = false;
        nest.p2pReject(QStringLiteral("p2p-match-0003"), QStringLiteral("invalid_replay"), [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_required"));
    }

    void leaseUncertainClaimAndEmptyReplay() {
        MockNestClient nest;
        nest.p2pLeaseMode = true;
        Metrics m;
        const QString w = QUuid::createUuid().toString(QUuid::WithoutBraces);
        P2pVerifier pv(&nest, keys, 100000, &m, nullptr, opts(w));
        // empty, reply lost -> same requestId -> identical empty -> then a fresh one
        nest.dropNextReplies = 1;
        pv.pollNow();
        QTRY_COMPARE(pv.claimFailures(), qint64(1));
        const QString rid = pv.pendingRequestId();
        QVERIFY(!rid.isEmpty());
        QTest::qWait(30);
        pv.pollNow();
        QTRY_VERIFY(pv.pendingRequestId().isEmpty());
        QCOMPARE(nest.p2pClaims.size(), size_t(1));
        QVERIFY(nest.p2pClaims.count(rid));
        // nonempty, reply lost -> same requestId replays the same claim (no second allocation)
        nest.addP2pLeaseEntry(leaseEntry(kGuest));
        nest.dropNextReplies = 1;
        pv.pollNow();
        QTRY_COMPARE(pv.claimFailures(), qint64(2));
        const QString rid2 = pv.pendingRequestId();
        QCOMPARE(nest.p2pLeases[0].attempt, 1);
        QTest::qWait(30);
        pv.pollNow();
        QTRY_COMPARE(pv.verdictsPosted(), qint64(1));
        QCOMPARE(nest.p2pLeases[0].attempt, 1);
        QCOMPARE(nest.p2pClaims.size(), size_t(2));
        QCOMPARE(nest.p2pClaims[rid2].token, nest.p2pLeases[0].terminalToken);
        // requestId of another worker -> idempotency_conflict; definitive -> fresh id next time
        bool done = false;
        NestResult r;
        nest.p2pClaim({{QStringLiteral("workerId"), QUuid::createUuid().toString(QUuid::WithoutBraces)}, {QStringLiteral("requestId"), rid2}},
                      [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));
        // old nonempty requestId after terminal -> claim_expired (never a different match)
        done = false;
        nest.p2pClaim({{QStringLiteral("workerId"), w}, {QStringLiteral("requestId"), rid2}}, [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_expired"));
    }

    void leaseSingleFlightRenewAndLoss() {
        MockNestClient nest;
        nest.p2pLeaseMode = true;
        Metrics m;
        nest.addP2pLeaseEntry(leaseEntry(kGuest));
        nest.addP2pLeaseEntry([&] { QJsonObject e = leaseEntry(kGuest); QJsonObject reg = e[QStringLiteral("registration")].toObject();
                                    reg[QStringLiteral("matchId")] = QStringLiteral("p2p-match-0009"); e[QStringLiteral("registration")] = reg; return e; }());
        const QString w = QUuid::createUuid().toString(QUuid::WithoutBraces);
        P2pVerifier pv(&nest, keys, 100000, &m, nullptr, opts(w, 40));
        {
            PoolBlock block;
            pv.pollNow();
            QTRY_VERIFY(pv.holdingClaim());
            pv.pollNow();   // single-flight: no second claim while one is held
            pv.pollNow();
            QCOMPARE(nest.claimCalls, 1);
            QTRY_VERIFY(nest.renewCalls >= 3);   // renewal runs while the replay is parked
            // a fresh requestId from the same worker while it owns a live claim -> worker_busy
            bool done = false;
            NestResult r;
            nest.p2pClaim({{QStringLiteral("workerId"), w}, {QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces)}},
                          [&](const NestResult& x) { r = x; done = true; });
            QTRY_VERIFY(done);
            QCOMPARE(r.upstreamCode, QStringLiteral("worker_busy"));
            // competing worker gets the other match, not ours
            done = false;
            const QString w2 = QUuid::createUuid().toString(QUuid::WithoutBraces);
            nest.p2pClaim({{QStringLiteral("workerId"), w2}, {QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces)}},
                          [&](const NestResult& x) { r = x; done = true; });
            QTRY_VERIFY(done);
            QCOMPARE(r.body.value(QStringLiteral("matches")).toArray().at(0).toObject().value(QStringLiteral("registration")).toObject()
                         .value(QStringLiteral("matchId")).toString(), QStringLiteral("p2p-match-0009"));
            // DB clock passes leaseUntil -> renew 409 claim_expired -> lease lost
            nest.clockOffsetSec = 120;
            QTRY_COMPARE(pv.leaseLosses(), qint64(1));
            block.release();
        }
        QTRY_VERIFY(!pv.holdingClaim());
        QTest::qWait(100);
        QCOMPARE(pv.verdictsPosted(), qint64(0));   // result discarded, nothing finalized
        QCOMPARE(nest.p2pVerdicts.size(), size_t(0));
        // local deadline without a successful renew -> also never finalizes
        MockNestClient nest2;
        nest2.p2pLeaseMode = true;
        nest2.addP2pLeaseEntry(leaseEntry(kGuest));
        P2pVerifier pv2(&nest2, keys, 100000, &m, nullptr, opts(QUuid::createUuid().toString(QUuid::WithoutBraces), 40, 0));
        pv2.pollNow();
        QTRY_VERIFY(pv2.leaseLosses() >= 1);
        QTest::qWait(200);
        QCOMPARE(nest2.p2pVerdicts.size(), size_t(0));
    }

    void leaseRelinquishBackoffAndQuarantine() {
        MockNestClient nest;
        nest.p2pLeaseMode = true;
        Metrics m;
        nest.addP2pLeaseEntry(leaseEntry(kGuest));
        // no issuer keys -> unverifiable -> relinquish(unsupported_worker), never a reject
        const QString w1 = QUuid::createUuid().toString(QUuid::WithoutBraces);
        P2pVerifier pv(&nest, {}, 100000, &m, nullptr, opts(w1, 60000));
        {
            PoolBlock block;
            pv.pollNow();
            QTRY_VERIFY(pv.holdingClaim());
            QTRY_COMPARE(nest.renewCalls, 1);
            nest.busyNext = 2;   // 503 verification_busy twice: retried with the same token/reason
            block.release();
        }
        QTRY_COMPARE(pv.relinquishes(), qint64(1));
        QCOMPARE(nest.relinquishCalls, 3);
        QCOMPARE(nest.p2pVerdicts.size(), size_t(0));
        QCOMPARE(m.p2pUnverifiable, quint64(1));
        auto& l = nest.p2pLeases[0];
        QCOMPARE(l.state, QStringLiteral("pending"));
        QCOMPARE(l.nextAttemptAt, nest.mockNowSec() + 1);   // min(60, 2^(1-1))
        QCOMPARE(l.relinquished.begin()->second.first, QStringLiteral("unsupported_worker"));
        // retry after reassignment returns the recorded response without touching the new claim
        const QString oldToken = l.relinquished.begin()->first;
        const QJsonObject oldResp = l.relinquished.begin()->second.second;
        nest.clockOffsetSec = 2;
        const QString w2 = QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool done = false;
        NestResult r;
        nest.p2pClaim({{QStringLiteral("workerId"), w2}, {QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces)}},
                      [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(l.state, QStringLiteral("claimed"));
        const QString newToken = l.token;
        done = false;
        nest.p2pRelinquish({{QStringLiteral("matchId"), kMatch}, {QStringLiteral("workerId"), w1},
                            {QStringLiteral("claimToken"), oldToken}, {QStringLiteral("reason"), QStringLiteral("unsupported_worker")}},
                           [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QVERIFY(r.ok);
        QCOMPARE(r.body, oldResp);
        QCOMPARE(l.token, newToken);
        QCOMPARE(l.state, QStringLiteral("claimed"));
        done = false;
        nest.p2pRelinquish({{QStringLiteral("matchId"), kMatch}, {QStringLiteral("workerId"), w2}, {QStringLiteral("claimToken"), oldToken},
                            {QStringLiteral("reason"), QStringLiteral("shutdown")}}, [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        // backend verifier-leases.ts relinquish(): recorded token of another worker -> claim_expired (checked before reason)
        QCOMPARE(r.upstreamCode, QStringLiteral("claim_expired"));
        done = false;
        nest.p2pRelinquish({{QStringLiteral("matchId"), kMatch}, {QStringLiteral("workerId"), w1}, {QStringLiteral("claimToken"), oldToken},
                            {QStringLiteral("reason"), QStringLiteral("shutdown")}}, [&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));
        // lease timeouts / relinquishes up to attempt 8 -> quarantined; no ninth claim; stats exposes it
        for (int k = 0; k < 10; ++k) {
            nest.clockOffsetSec += 200;   // lease times out, backoff passes
            done = false;
            nest.p2pClaim({{QStringLiteral("workerId"), w2}, {QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces)}},
                          [&](const NestResult& x) { r = x; done = true; });
            QTRY_VERIFY(done);
        }
        QCOMPARE(l.attempt, 8);
        QVERIFY(l.quarantined);
        done = false;
        nest.p2pVerificationStats([&](const NestResult& x) { r = x; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(r.body.value(QStringLiteral("quarantined")).toInt(), 1);
    }

    void leaseFailsClosedAndShutdownRelinquishes() {
        MockNestClient nest;
        nest.p2pLeaseMode = true;
        nest.leasesEnabled = false;
        Metrics m;
        nest.addP2pLeaseEntry(leaseEntry(kGuest));
        nest.p2pQueue.push_back(leaseEntry(kGuest));   // the legacy GET queue must not be used
        P2pVerifier pv(&nest, keys, 100000, &m, nullptr, opts(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        pv.pollNow();
        QTRY_COMPARE(pv.claimFailures(), qint64(1));
        QVERIFY(!pv.pendingRequestId().isEmpty());   // 503 is not definitive: same requestId later
        QCOMPARE(nest.p2pVerdicts.size(), size_t(0));
        QCOMPARE(nest.p2pQueue.size(), size_t(1));
        nest.leasesEnabled = true;
        PoolBlock block;
        QTest::qWait(30);
        pv.pollNow();
        QTRY_VERIFY(pv.holdingClaim());
        pv.stop();   // shutdown: relinquish(shutdown), the parked replay result is discarded
        QTRY_COMPARE(pv.relinquishes(), qint64(1));
        QCOMPARE(nest.p2pLeases[0].relinquished.begin()->second.first, QStringLiteral("shutdown"));
        block.release();
        QTest::qWait(100);
        QCOMPARE(nest.p2pVerdicts.size(), size_t(0));
    }
};

QTEST_GUILESS_MAIN(TstP2pVerify)
#include "tst_p2p_verify.moc"
