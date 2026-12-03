// Unit tests: config, tokens, rate limiter, input validation, names, matchmaker, garbage routing
// (1v1..5v5), simulation/replay verification (incl. tampering), match room, settlement outbox.
#include "Common.h"
#include "Config.h"
#include "GarbageRouter.h"
#include "InputBuffer.h"
#include "Log.h"
#include "MatchRoom.h"
#include "MatchSim.h"
#include "Matchmaker.h"
#include "NestClient.h"
#include <QJsonArray>
#include <QUuid>
#include "Outbox.h"
#include "Presence.h"
#include "RateLimiter.h"
#include "Replay.h"
#include "Validation.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>
#include <set>

using namespace bcs;

namespace {
std::vector<int> teams(int n) {
    std::vector<int> t;
    for (int i = 0; i < 2 * n; ++i) t.push_back(i < n ? 0 : 1);
    return t;
}
// Deterministic pseudo-random "player": changes held keys every few frames.
uint16_t botKeys(uint64_t& s) {
    s = mix64(s);
    static const uint16_t opts[] = {0, 1, 2, 4, 8, 16, 32, 8, 8, 128, 0};
    return opts[s % 11];
}
// Same, without hard drop: survives long enough for deterministic assertions.
uint16_t softKeys(uint64_t& s) {
    s = mix64(s);
    static const uint16_t opts[] = {0, 1, 2, 4, 16, 32, 0};
    return opts[s % 7];
}
}  // namespace

class TstServerUnits : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { Log::setSink([](const QByteArray&) {}); }

    // ---------- config ----------
    void configPrecedence() {
        QTemporaryDir dir;
        const QString f = dir.filePath(QStringLiteral("c.json"));
        QFile file(f);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"port": 9000, "rate-burst": 50, "log-level": "warn", "dev": true})");
        file.close();
        QProcessEnvironment env;
        env.insert(QStringLiteral("BC_RATE_BURST"), QStringLiteral("70"));
        env.insert(QStringLiteral("BC_NEST_TOKEN"), QString(40, QLatin1Char('s')));
        Config c;
        QString err;
        QVERIFY2(Config::load({QStringLiteral("x"), QStringLiteral("--config"), f, QStringLiteral("--port=9100")}, env, &c, &err), qPrintable(err));
        QCOMPARE(c.port, quint16(9100));      // CLI beats file
        QCOMPARE(c.rateBurst, 70.0);          // env beats file
        QCOMPARE(c.logLevel, QStringLiteral("warn"));
        QCOMPARE(c.nestToken, QString(40, QLatin1Char('s')));
        QVERIFY(c.validate().isEmpty());
    }
    void configRejects() {
        Config c;
        QString err;
        QVERIFY(!Config::load({QStringLiteral("x"), QStringLiteral("--nope=1")}, {}, &c, &err));
        QVERIFY(!Config::load({QStringLiteral("x"), QStringLiteral("--port=70000")}, {}, &c, &err));
        QVERIFY(!Config::load({QStringLiteral("x"), QStringLiteral("--garbage-strategy=foo")}, {}, &c, &err));
        QVERIFY(Config::load({QStringLiteral("x"), QStringLiteral("--nest-token"), QString(40, QLatin1Char('t'))}, {}, &c, &err));
        QVERIFY(c.validate().contains(QStringLiteral("TLS")));       // no TLS without --dev
        c.dev = true;
        QVERIFY(c.validate().isEmpty());
        c.nestToken = QStringLiteral("short");
        QVERIFY(!c.validate().isEmpty());                             // INTERNAL_API_KEY needs >= 32 chars
        c.nestToken.clear();
        QVERIFY(!c.validate().isEmpty());                             // service token required
        c.nestMock = true;
        QVERIFY(c.validate().isEmpty());
        c.dev = false; c.tlsCert = QStringLiteral("a"); c.tlsKey = QStringLiteral("b");
        QVERIFY(!c.validate().isEmpty());                             // mock only in dev
    }

    void p2pRegisterConfigAndKeys() {
        Config c; c.dev = true; c.nestToken = QString(40, QLatin1Char('t'));
        QVERIFY(c.p2pRegister);                                        // default on
        c.p2pRegister = false;
        QVERIFY(c.validate().contains(QStringLiteral("p2p-register"))); // no ticketless downgrade with a real backend
        c.nestMock = true; c.nestToken.clear();
        QVERIFY(c.validate().isEmpty());
        QString err;
        QVERIFY(Config::load({QStringLiteral("x"), QStringLiteral("--p2p-register=false")}, {}, &c, &err));
        QVERIFY(!c.p2pRegister);
        const QString k = QString::fromLatin1(QByteArray(32, '\x7f').toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
        QVERIFY(isValidSessionPubKey(k));
        QVERIFY(!isValidSessionPubKey(k + QStringLiteral("=")));
        QVERIFY(!isValidSessionPubKey(k.left(42)));
        QString nc = k; nc[42] = QLatin1Char('9');                     // '8' -> '9': nonzero spare bits
        QVERIFY(!isValidSessionPubKey(nc));
        QVERIFY(!isValidSessionPubKey(QString(k).replace(0, 1, QStringLiteral("+"))));
    }
    void mockP2pRegisterContract() {
        MockNestClient m;
        auto key = [](char f) { return QString::fromLatin1(QByteArray(32, f).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)); };
        const QString a = QUuid::createUuid().toString(QUuid::WithoutBraces), b = QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto body = [&](const QString& id, const QString& code) {
            return QJsonObject{{"matchId", id}, {"p2pCode", code}, {"seed", "18446744073709551615"}, {"rulesVersion", "bc-rules-1"},
                               {"players", QJsonArray{QJsonObject{{"playerId", a}, {"sessionPubKey", key('a')}},
                                                      QJsonObject{{"playerId", b}, {"sessionPubKey", key('b')}}}}};
        };
        auto call = [&](const QJsonObject& o) {
            NestResult out; bool done = false;
            m.p2pRegister(o, [&](const NestResult& r) { out = r; done = true; });
            [&] { QTRY_VERIFY(done); }();
            return out;
        };
        NestResult r = call(body("p2p-match-1", "ABCDEFGH2345JKLM"));
        QVERIFY(r.ok); QCOMPARE(r.body.value("state").toString(), QStringLiteral("registered"));
        QVERIFY(call(body("p2p-match-1", "ABCDEFGH2345JKLM")).ok);                        // idempotent
        r = call(body("p2p-match-1", "ZZZZZZZZ2345JKLM"));
        QCOMPARE(r.httpStatus, 409); QCOMPARE(r.upstreamCode, QStringLiteral("idempotency_conflict"));
        r = call(body("p2p-match-2", "ABCDEFGH2345JKLM"));
        QCOMPARE(r.httpStatus, 409); QCOMPARE(r.upstreamCode, QStringLiteral("code_conflict")); // codes never recycled
        QJsonObject bad = body("p2p-match-3", "abcdef");
        QCOMPARE(call(bad).httpStatus, 400);
        bad = body("p2p-match-3", "ABCDEF"); bad["seed"] = "18446744073709551616";
        QCOMPARE(call(bad).httpStatus, 400);
        bad = body("p2p-match-3", "ABCDEF"); bad["seed"] = 5;
        QCOMPARE(call(bad).httpStatus, 400);
        bad = body("p2p-match-3", "ABCDEF"); bad["extra"] = 1;
        QCOMPARE(call(bad).httpStatus, 400);
        bad = body("p2p-match-3", "ABCDEF");
        bad["players"] = QJsonArray{QJsonObject{{"playerId", a}, {"sessionPubKey", key('a')}}, QJsonObject{{"playerId", b}, {"sessionPubKey", key('a')}}};
        QCOMPARE(call(bad).upstreamCode, QStringLiteral("invalid_players"));
        m.p2pRegisterFailNext = 1; m.p2pRegisterFailStatus = 0;
        r = call(body("p2p-match-4", "ABCDEFGH2345JKLN"));
        QVERIFY(!r.ok); QCOMPARE(r.httpStatus, 0);
    }
    void nestUrlAndLoopback() {
        QString out, err;
        // base URL: origin only; "/v1" accepted and stripped so routes are never doubled
        QVERIFY(normalizeNestUrl(QStringLiteral("http://127.0.0.1:3000/v1"), &out, &err));
        QCOMPARE(out, QStringLiteral("http://127.0.0.1:3000"));
        QVERIFY(normalizeNestUrl(QStringLiteral("https://api.example.com/"), &out, &err));
        QCOMPARE(out, QStringLiteral("https://api.example.com"));
        QVERIFY(!normalizeNestUrl(QStringLiteral("http://u:p@127.0.0.1/"), &out, &err));        // userinfo
        QVERIFY(!normalizeNestUrl(QStringLiteral("http://127.0.0.1/?x=1"), &out, &err));        // query
        QVERIFY(!normalizeNestUrl(QStringLiteral("http://127.0.0.1/#f"), &out, &err));          // fragment
        QVERIFY(!normalizeNestUrl(QStringLiteral("http://127.0.0.1/api"), &out, &err));         // other path
        QVERIFY(!normalizeNestUrl(QStringLiteral("ftp://127.0.0.1/"), &out, &err));
        QVERIFY(isLoopbackHost(QStringLiteral("localhost")));
        QVERIFY(isLoopbackHost(QStringLiteral("127.0.0.1")));
        QVERIFY(isLoopbackHost(QStringLiteral("127.8.9.10")));
        QVERIFY(isLoopbackHost(QStringLiteral("::1")));
        QVERIFY(!isLoopbackHost(QStringLiteral("localhost.attacker")));
        QVERIFY(!isLoopbackHost(QStringLiteral("127.0.0.1.attacker.com")));
        QVERIFY(!isLoopbackHost(QStringLiteral("10.0.0.1")));
        Config c;
        c.dev = true;
        c.nestToken = QString(40, QLatin1Char('k'));
        for (const char* bad : {"http://localhost.attacker", "http://localhost.attacker:3000/v1", "http://127.0.0.1.nip.io",
                                "http://10.0.0.5:3000", "http://user@127.0.0.1:3000"}) {
            c.nestUrl = QLatin1String(bad);
            QVERIFY2(!c.validate().isEmpty(), bad);   // the internal key never goes to a non-loopback http host
        }
        for (const char* good : {"http://localhost:3000", "http://127.0.0.1:3000/v1", "http://[::1]:3000", "https://api.example.com"}) {
            c.nestUrl = QLatin1String(good);
            QVERIFY2(c.validate().isEmpty(), good);
        }
        QString e2;
        QVERIFY(!c.set(QStringLiteral("nest-url"), QStringLiteral("http://x@127.0.0.1"), &e2));
        // issuer keys
        std::map<QString, QByteArray> keys;
        QVERIFY(parseIssuerKeys(QStringLiteral("test-rfc8032-1=11qYAYKxCrfVS_7TyWQHOg7hcvPapiMlrwIaaPcHURo"), &keys));
        QCOMPARE(keys.at(QStringLiteral("test-rfc8032-1")).toHex(), QByteArray("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"));
        QVERIFY(!parseIssuerKeys(QStringLiteral("k=short"), &keys));
        QVERIFY(!parseIssuerKeys(QStringLiteral("=11qYAYKxCrfVS_7TyWQHOg7hcvPapiMlrwIaaPcHURo"), &keys));
    }

    // ---------- tokens ----------
    void tokens() {
        std::set<QString> seen;
        for (int i = 0; i < 1000; ++i) {
            const QString t = generateToken();
            QCOMPARE(t.size(), 43);  // 256 bits base64url
            QCOMPARE(QByteArray::fromBase64(t.toLatin1(), QByteArray::Base64UrlEncoding).size(), 32);
            QVERIFY(seen.insert(t).second);
        }
        QCOMPARE(hashToken(QStringLiteral("abc")),
                 QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        QCOMPARE(randomCode(6).size(), 6);
        QVERIFY(isValidCode(randomCode(6), 6));
    }

    // ---------- rate limiter ----------
    void tokenBucket() {
        TokenBucket b(5, 10);
        for (int i = 0; i < 5; ++i) QVERIFY(b.take(1000));
        QVERIFY(!b.take(1000));
        QVERIFY(!b.take(1050));   // +0.5 token
        QVERIFY(b.take(1100));    // +1 token after 100 ms
        QVERIFY(!b.take(1100));
        for (int i = 0; i < 5; ++i) QVERIFY(b.take(10000));  // refills only to capacity
        QVERIFY(!b.take(10000));
    }

    // ---------- input validation ----------
    void inputBuffer() {
        InputBuffer ib;
        ib.configure(120, 60);
        using R = InputBuffer::Result;
        QCOMPARE(ib.submit(10, 8, 5, 0), R::Accepted);
        QCOMPARE(ib.submit(10, 8, 5, 0), R::RejectRewrite);       // same frame twice
        QCOMPARE(ib.submit(9, 1, 5, 0), R::RejectRewrite);        // going backwards
        QCOMPARE(ib.submit(500, 1, 5, 0), R::RejectFuture);       // beyond window
        QCOMPARE(ib.submit(20, 0x100, 5, 0), R::RejectBadKeys);   // undefined bit
        QCOMPARE(ib.submit(21, -1, 5, 0), R::RejectBadKeys);
        QCOMPARE(ib.keysFor(9), uint16_t(0));
        QCOMPARE(ib.keysFor(10), uint16_t(8));
        QCOMPARE(ib.keysFor(11), uint16_t(8));                    // held
        // late input (frame 12 when server is at 15) applies at 15, never rewrites 12..14
        QCOMPARE(ib.submit(12, 2, 15, 0), R::AcceptedLate);
        QCOMPARE(ib.keysFor(14), uint16_t(8));
        QCOMPARE(ib.keysFor(15), uint16_t(2));
        QCOMPARE(ib.late(), qint64(1));
        // rate cap
        InputBuffer r;
        r.configure(100000, 60);
        int accepted = 0;
        for (int f = 1; f <= 200; ++f) accepted += r.submit(f, 0, 0, 1000) == R::Accepted;
        QVERIFY(accepted <= 41 && accepted >= 39);
    }

    void displayNames() {
        // backend/src/validation.ts playerName(): NFC, JS trim, 1..24 code points, no Cc/Cf
        QCOMPARE(*normalizeDisplayName(QStringLiteral("  Neo   Blocks ")), QStringLiteral("Neo   Blocks"));
        QCOMPARE(*normalizeDisplayName(QStringLiteral("玩家")), QStringLiteral("玩家"));        // client default (2 chars)
        QCOMPARE(*normalizeDisplayName(QStringLiteral("A")), QStringLiteral("A"));             // min 1
        QVERIFY(normalizeDisplayName(QString(24, QLatin1Char('x'))).has_value());
        QVERIFY(!normalizeDisplayName(QString(25, QLatin1Char('x'))));
        QVERIFY(normalizeDisplayName(QStringLiteral("😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀")).has_value());  // 24 code points (48 UTF-16 units)
        QVERIFY(!normalizeDisplayName(QStringLiteral("   ")));
        QVERIFY(!normalizeDisplayName(QString()));
        QVERIFY(normalizeDisplayName(QStringLiteral("bad<name>")).has_value());   // backend accepts any visible text
        QVERIFY(normalizeDisplayName(QStringLiteral("Admin")).has_value());
        QVERIFY(!normalizeDisplayName(QStringLiteral("tab\there")));             // Cc
        QVERIFY(!normalizeDisplayName(QStringLiteral("a\u200Bb")));              // Cf (zero width space)
        QVERIFY(!normalizeDisplayName(QString(QChar(0xD800)) + QStringLiteral("x")));   // lone surrogate
        QCOMPARE(*normalizeDisplayName(QStringLiteral("\u3000name\u00A0")), QStringLiteral("name"));   // JS trims Zs/NBSP
        QCOMPARE(*normalizeDisplayName(QStringLiteral("e\u0301")), QStringLiteral("\u00E9"));          // NFC
        QVERIFY(isValidPurchaseId(QStringLiteral("p-12345678")));
        QVERIFY(!isValidPurchaseId(QStringLiteral("short")));
        QVERIFY(isValidUuid(QStringLiteral("11111111-1111-4111-8111-111111111111")));
        QVERIFY(!isValidUuid(QStringLiteral("a_0123")));
        QVERIFY(!isValidPurchaseId(QStringLiteral("has space 123")));
    }

    void jsonFieldChecks() {
        const QJsonObject o = QJsonDocument::fromJson(R"({"s":"x","n":3,"f":1.5,"big":1e30,"neg":-1})").object();
        QString s; qint64 n = 0;
        QVERIFY(readString(o, "s", &s, 5, true));
        QVERIFY(!readString(o, "n", &s, 5, true));
        QVERIFY(!readString(o, "missing", &s, 5, true));
        QVERIFY(readString(o, "missing", &s, 5, false));
        QVERIFY(readInt(o, "n", &n, 0, 10, true) && n == 3);
        QVERIFY(!readInt(o, "f", &n, 0, 10, true));
        QVERIFY(!readInt(o, "big", &n, 0, 1LL << 40, true));
        QVERIFY(!readInt(o, "neg", &n, 0, 10, true));
        QVERIFY(!readInt(o, "s", &n, 0, 10, true));
    }

    // ---------- garbage routing ----------
    void garbageRouting_data() {
        QTest::addColumn<int>("n");
        for (int n = 1; n <= 5; ++n) QTest::newRow(qPrintable(QStringLiteral("%1v%1").arg(n))) << n;
    }
    void garbageRouting() {
        QFETCH(int, n);
        const auto t = teams(n);
        std::vector<bool> ok(t.size(), true);
        for (auto strat : {GarbageStrategy::Rotate, GarbageStrategy::TargetAttacker, GarbageStrategy::RandomSeeded}) {
            GarbageRouter r(strat, 42, t);
            for (int a = 0; a < 2 * n; ++a) {
                std::set<int> hit;
                for (int k = 0; k < 20 * n; ++k) {
                    const int x = r.pickTarget(a, ok);
                    QVERIFY(x >= 0);
                    QVERIFY(t[static_cast<size_t>(x)] != t[static_cast<size_t>(a)]);  // never a teammate
                    hit.insert(x);
                }
                if (strat != GarbageStrategy::TargetAttacker) QCOMPARE(static_cast<int>(hit.size()), n);  // spreads over all enemies
            }
        }
        // rotate visits enemies in order
        GarbageRouter rot(GarbageStrategy::Rotate, 1, t);
        for (int k = 0; k < 2 * n; ++k) QCOMPARE(rot.pickTarget(0, ok), n + (k % n));
        // dead enemies are skipped; none alive -> -1
        std::vector<bool> some = ok;
        some[static_cast<size_t>(n)] = false;
        for (int k = 0; k < 3 * n; ++k) QVERIFY(rot.pickTarget(0, some) != n || n == 1);
        std::vector<bool> none = ok;
        for (int i = n; i < 2 * n; ++i) none[static_cast<size_t>(i)] = false;
        QCOMPARE(rot.pickTarget(0, none), -1);
        // target-attacker retaliates against the last attacker while alive
        GarbageRouter ta(GarbageStrategy::TargetAttacker, 1, t);
        const int attacker = 2 * n - 1;
        ta.noteAttack(attacker, 0);
        QCOMPARE(ta.pickTarget(0, ok), attacker);
        std::vector<bool> dead = ok;
        dead[static_cast<size_t>(attacker)] = false;
        const int fallback = ta.pickTarget(0, dead);
        QVERIFY(fallback != attacker && (n == 1 ? fallback == -1 : t[static_cast<size_t>(fallback)] == 1));
        // random-seeded is deterministic for a seed
        GarbageRouter r1(GarbageStrategy::RandomSeeded, 7, t), r2(GarbageStrategy::RandomSeeded, 7, t);
        for (int k = 0; k < 50; ++k) QCOMPARE(r1.pickTarget(0, ok), r2.pickTarget(0, ok));
        QVERIFY(MatchSim::holeSeed(1, 2, 0, 1) != MatchSim::holeSeed(1, 3, 0, 1));
        QCOMPARE(MatchSim::holeSeed(9, 2, 0, 1), MatchSim::holeSeed(9, 2, 0, 1));
    }

    // ---------- simulation + replay ----------
    void replayRoundTripAndTamper_data() {
        QTest::addColumn<int>("n");
        QTest::addColumn<QString>("strategy");
        QTest::newRow("1v1 rotate") << 1 << QStringLiteral("rotate");
        QTest::newRow("2v2 target") << 2 << QStringLiteral("target-attacker");
        QTest::newRow("3v3 random") << 3 << QStringLiteral("random");
        QTest::newRow("5v5 rotate") << 5 << QStringLiteral("rotate");
    }
    void replayRoundTripAndTamper() {
        QFETCH(int, n);
        QFETCH(QString, strategy);
        const auto strat = *parseGarbageStrategy(strategy);
        const auto t = teams(n);
        const uint64_t seed = 0xC0FFEEull + static_cast<uint64_t>(n);
        MatchSim sim(seed, t, strat);
        ReplayRecorder rec(seed, t, strat);
        std::vector<uint64_t> rng(t.size());
        for (size_t i = 0; i < rng.size(); ++i) rng[i] = i * 977 + 1;
        std::vector<uint16_t> keys(t.size(), 0);
        int garbageEvents = 0;
        for (int f = 0; f < 60 * 120 && !sim.finished(); ++f) {
            if (f == 600 && n > 1) { rec.recordForfeit(sim.frame(), 1); sim.forfeit(1); }
            for (size_t i = 0; i < keys.size(); ++i)
                if (f % 4 == 0) keys[i] = botKeys(rng[i]);
            rec.recordKeys(sim.frame(), keys);
            std::vector<SimEvent> ev;
            sim.step(keys, &ev);
            for (const auto& e : ev)
                if (e.kind == SimEvent::Garbage) {
                    ++garbageEvents;
                    QVERIFY(t[static_cast<size_t>(e.from)] != t[static_cast<size_t>(e.to)]);
                }
        }
        if (!sim.finished()) sim.finishByTimeout();
        const QByteArray replay = rec.finish(sim.frame(), false, sim.winnerTeam(), sim.combinedHash());
        auto check = verifyReplay(replay);
        if (!check.ok) {  // timeout path
            const QByteArray r2 = rec.finish(sim.frame(), true, sim.winnerTeam(), sim.combinedHash());
            check = verifyReplay(r2);
        }
        QVERIFY2(check.ok, qPrintable(check.error));
        QCOMPARE(check.winner, sim.winnerTeam());
        // tamper: flip one input in the middle
        QJsonObject o = QJsonDocument::fromJson(replay).object();
        QJsonArray in = o.value(QStringLiteral("inputs")).toArray();
        QVERIFY(in.size() > 10);
        QJsonArray e = in.at(2).toArray();   // early input: the player is certainly alive
        e[2] = e.at(2).toInt() == 8 ? 1 : 8;
        in[2] = e;
        QJsonObject tampered = o;
        tampered[QStringLiteral("inputs")] = in;
        QVERIFY(!verifyReplay(QJsonDocument(tampered).toJson()).ok);
        // tamper: claimed winner
        QJsonObject w = o;
        w[QStringLiteral("winner")] = o.value(QStringLiteral("winner")).toInt() == 0 ? 1 : 0;
        QVERIFY(!verifyReplay(QJsonDocument(w).toJson()).ok);
        // tamper: seed
        QJsonObject s = o;
        s[QStringLiteral("seed")] = QString::number(seed + 1);
        QVERIFY(!verifyReplay(QJsonDocument(s).toJson()).ok);
        QVERIFY(!verifyReplay("garbage").ok);
        Q_UNUSED(garbageEvents);
    }

    void itemsInSim() {
        using namespace blockclash;
        const auto t = teams(2);
        // bc-rules-1: 1 item_haste (gravity_up, opponent), 2 item_slow (gravity_down, self), 3 item_obscure (preview_hide, opponent)
        std::vector<Loadout> lo{{{0, 1, 1}, {1, 3, 2}}, {}, {{0, 2, 1}}, {}};
        MatchSim sim(5, t, GarbageStrategy::Rotate, lo, 1);
        QVERIFY2(sim.valid(), qPrintable(sim.error()));
        std::vector<SimEvent> ev;
        QCOMPARE(sim.useItem(0, 0, 1, &ev), ItemUseError::TargetInvalid);   // teammate for Opponent rule
        QCOMPARE(sim.useItem(0, 9, -1, &ev), ItemUseError::NoSuchSlot);
        QCOMPARE(sim.useItem(1, 0, 2, &ev), ItemUseError::NoSuchSlot);      // empty loadout
        QCOMPARE(sim.useItem(2, 0, -1, &ev), ItemUseError::Ok);             // slow on self
        QCOMPARE(sim.useItem(0, 0, 3, &ev), ItemUseError::Ok);              // haste on player 3
        QCOMPARE(sim.useItem(0, 0, 3, &ev), ItemUseError::NoUsesLeft);
        QCOMPARE(sim.useItem(0, 1, -1, &ev), ItemUseError::Ok);             // obscure on first alive enemy (2)
        QCOMPARE(sim.useItem(0, 1, -1, &ev), ItemUseError::OnCooldown);
        int hides = 0;
        for (const auto& e : ev)
            if (e.kind == SimEvent::Effect && e.effect == EffectKind::PreviewHide) { QCOMPARE(e.to, 2); ++hides; }
        QCOMPARE(hides, 1);
        QCOMPARE(sim.itemUsesConsumed(0), 2);
        sim.step(std::vector<uint16_t>(4, 0));
        QVERIFY(sim.game(2).previewHidden());
        // invalid loadouts / rules: ids outside bc-rules-1 (4..7 and unknown) are refused
        QVERIFY(!MatchSim(1, t, GarbageStrategy::Rotate, {{{0, 99, 1}}}, 1).valid());
        QVERIFY(!MatchSim(1, t, GarbageStrategy::Rotate, {{{0, 5, 1}}}, 1).valid());
        QVERIFY(!MatchSim(1, t, GarbageStrategy::Rotate, {{{0, 1, 1}}}, 0).valid());
        QVERIFY(!MatchSim(1, t, GarbageStrategy::Rotate, {}, 42).valid());
        QCOMPARE(effectKindName(EffectKind::GarbageShield), QStringLiteral("garbage_shield"));
    }

    void replayWithItemsAndTamper() {
        const auto t = teams(1);
        std::vector<Loadout> lo{{{0, 1, 2}, {1, 3, 1}}, {{0, 2, 1}}};
        MatchSim sim(77, t, GarbageStrategy::Rotate, lo, 1);
        ReplayRecorder rec(77, t, GarbageStrategy::Rotate, lo, 1);
        uint64_t rng = 3;
        std::vector<uint16_t> keys(2, 0);
        for (int f = 0; f < 3000 && !sim.finished(); ++f) {
            if (f == 10) { QCOMPARE(sim.useItem(1, 0, -1), blockclash::ItemUseError::Ok); rec.recordItem(f, 1, 0, -1); }
            if (f == 20) { QCOMPARE(sim.useItem(0, 0, 1), blockclash::ItemUseError::Ok); rec.recordItem(f, 0, 0, 1); }
            if (f == 30) { QCOMPARE(sim.useItem(0, 1, 1), blockclash::ItemUseError::Ok); rec.recordItem(f, 0, 1, 1); }
            if (f % 4 == 0) for (auto& k : keys) k = f < 600 ? softKeys(rng) : botKeys(rng);
            rec.recordKeys(sim.frame(), keys);
            sim.step(keys);
        }
        const bool timeout = !sim.finished();
        if (timeout) sim.finishByTimeout();
        const QByteArray good = rec.finish(sim.frame(), timeout, sim.winnerTeam(), sim.combinedHash());
        const auto ok = verifyReplay(good);
        QVERIFY2(ok.ok, qPrintable(ok.error + QLatin1Char(' ') + ok.detail));
        QCOMPARE(ok.itemUsesConsumed[0], 2);
        QCOMPARE(ok.itemUsesConsumed[1], 1);
        QCOMPARE(ok.playerHashes[0], sim.game(0).stateHash());
        const QJsonObject o = QJsonDocument::fromJson(good).object();
        auto withItems = [&](const QJsonArray& items) {
            QJsonObject x = o;
            x[QStringLiteral("items")] = items;
            x.remove(QStringLiteral("hash"));
            x.remove(QStringLiteral("winner"));
            return verifyReplay(QJsonDocument(x).toJson(), false);
        };
        QJsonArray items = o.value(QStringLiteral("items")).toArray();
        // extra use beyond owned uses (slot 1 has 1 use) -> rejected
        QJsonArray more = items;
        more.append(QJsonArray{40, 0, 1, 1});
        QCOMPARE(withItems(more).error, QStringLiteral("item_use_rejected"));
        // use during cooldown (haste cooldown 600) -> rejected
        QJsonArray cd = items;
        cd.append(QJsonArray{25, 0, 0, 1});
        QCOMPARE(withItems(cd).error, QStringLiteral("item_use_rejected"));
        // slot not in loadout
        QJsonArray bad = items;
        bad.append(QJsonArray{50, 1, 5, 0});
        QCOMPARE(withItems(bad).error, QStringLiteral("item_use_rejected"));
        // forged loadout with more uses changes nothing silently: hash/winner claims mismatch
        QJsonObject forged = o;
        QJsonArray l0 = forged.value(QStringLiteral("loadouts")).toArray();
        l0[0] = QJsonArray{QJsonObject{{QStringLiteral("slot"), 0}, {QStringLiteral("itemId"), 1}, {QStringLiteral("uses"), 9}},
                           QJsonObject{{QStringLiteral("slot"), 1}, {QStringLiteral("itemId"), 3}, {QStringLiteral("uses"), 1}}};
        forged[QStringLiteral("loadouts")] = l0;
        QCOMPARE(verifyReplay(QJsonDocument(forged).toJson()).error, QStringLiteral("hash_mismatch"));
        // without claims (P2P) the untampered log returns the same results
        const auto p2p = withItems(items);
        QVERIFY(p2p.ok);
        QCOMPARE(p2p.hash, ok.hash);
        // bounds
        ReplayLimits tiny;
        tiny.maxBytes = 100;
        QCOMPARE(verifyReplay(good, true, tiny).error, QStringLiteral("too_large"));
        QJsonObject huge = o;
        huge[QStringLiteral("frames")] = 1e12;
        QCOMPARE(verifyReplay(QJsonDocument(huge).toJson()).error, QStringLiteral("bad_format"));
        QJsonObject badKey = o;
        QJsonArray in = badKey.value(QStringLiteral("inputs")).toArray();
        in.append(QJsonArray{5, 0, 4096});
        badKey[QStringLiteral("inputs")] = in;
        QCOMPARE(verifyReplay(QJsonDocument(badKey).toJson()).error, QStringLiteral("bad_format"));
    }

    void matchRoomOutcomeMatchesReplay() {
        std::vector<RoomPlayer> ps;
        for (int i = 0; i < 4; ++i) ps.push_back({QStringLiteral("p%1").arg(i), QStringLiteral("P%1").arg(i), i < 2 ? 0 : 1, i % 2, {}});
        RoomConfig rc;
        rc.maxFrames = 60 * 60;
        rc.rulesVersion = 1;
        rc.loadouts = {{{0, 1, 1}}, {}, {}, {}};
        rc.rulesDocVersion = QStringLiteral("bc-rules-1");
        rc.slotSkus = {{{0, QStringLiteral("item_haste")}}, {}, {}, {}};
        std::vector<ItemConsumeRequest> consumed;
        rc.consume = [&](const ItemConsumeRequest& rq, NestCallback cb) {   // backend replies twice: retry/replay
            consumed.push_back(rq);
            NestResult r;
            r.ok = true;
            r.httpStatus = 200;
            r.body = QJsonObject{{QStringLiteral("useId"), rq.useId}, {QStringLiteral("sku"), rq.sku}};
            cb(r);
            cb(r);
        };
        MatchOutcome out;
        bool done = false;
        int snaps = 0, effects = 0, rejects = 0;
        MatchRoom room(QStringLiteral("m_test"), QStringLiteral("party"), 2, 1234, ps, rc, nullptr,
                       [&](const QString&, const QByteArray& b) {
                           snaps += b.contains("\"snap\"");
                           effects += b.contains("\"effect\"");
                           rejects += b.contains("item_rejected");
                       },
                       [&](const MatchOutcome& o) { out = o; done = true; });
        QCOMPARE(room.queueItemUse(QStringLiteral("p0"), 0, 0, QStringLiteral("nobody")), QStringLiteral("bad_target"));
        QCOMPARE(room.queueItemUse(QStringLiteral("p0"), 100000, 0, QString()), QStringLiteral("stale_frame"));
        QCOMPARE(room.queueItemUse(QStringLiteral("p0"), 5, 0, QStringLiteral("p2")), QString());
        QCOMPARE(room.queueItemUse(QStringLiteral("p0"), 6, 0, QStringLiteral("p2")), QStringLiteral("item_pending"));
        QCOMPARE(room.queueItemUse(QStringLiteral("p1"), 6, 0, QStringLiteral("p2")), QStringLiteral("no_such_slot"));
        QCOMPARE(room.queueItemUse(QStringLiteral("p0"), 6, 0, QStringLiteral("p1")), QStringLiteral("item_pending"));
        QCOMPARE(consumed.size(), size_t(1));
        QCOMPARE(consumed[0].playerId, QStringLiteral("p0"));
        QCOMPARE(consumed[0].targetId, QStringLiteral("p2"));          // debit bound to the resolved target
        QCOMPARE(consumed[0].sku, QStringLiteral("item_haste"));
        QCOMPARE(consumed[0].matchId, QStringLiteral("m_test"));
        QCOMPARE(consumed[0].rulesVersion, QStringLiteral("bc-rules-1"));
        uint64_t rng = 99;
        for (int f = 0; f < 400 && !done; ++f) {
            for (int i = 0; i < 4; ++i)
                if (f % 5 == 0) room.submitInput(QStringLiteral("p%1").arg(i), room.frame(), softKeys(rng));
            room.tickForTest(1);
        }
        QVERIFY(snaps > 100);
        QVERIFY(effects >= 4);   // one effect broadcast to 4 players
        QCOMPARE(rejects, 0);
        QCOMPARE(room.appliedUses(), 1);                              // duplicated success applied once
        QCOMPARE(room.itemUseCount(consumed[0].useId), 1);
        QCOMPARE(room.queueItemUse(QStringLiteral("p0"), room.frame(), 0, QStringLiteral("p2")), QStringLiteral("no_uses_left"));
        QCOMPARE(consumed.size(), size_t(1));                         // no debit for an illegal use
        room.forfeit(QStringLiteral("p2"));
        room.forfeit(QStringLiteral("p3"));
        QVERIFY(done);
        QCOMPARE(out.winnerTeam, 0);
        QCOMPARE(out.itemUsesConsumed[0], 1);
        QCOMPARE(out.slotUses[0].size(), size_t(1));
        const auto c = verifyReplay(out.replay);
        QVERIFY2(c.ok, qPrintable(c.error + QLatin1Char(' ') + c.detail));
        QCOMPARE(c.hash, out.hash);
        QCOMPARE(c.frames, out.frames);
        // modes without a reservation refuse items
        MatchRoom ranked(QStringLiteral("m_r"), QStringLiteral("ranked"), 2, 1, ps, RoomConfig{}, nullptr, [](const QString&, const QByteArray&) {}, [](const MatchOutcome&) {});
        QCOMPARE(ranked.queueItemUse(QStringLiteral("p0"), 0, 0, QString()), QStringLiteral("items_disabled"));
    }

    // I-9: rooms are driven by one shared PreciseTimer; each room's tick count still follows its
    // own clock exactly (ticks + slipped == floor(elapsed * 60), give or take the tick in flight).
    void sharedDriverTickCountExact() {
        std::vector<RoomPlayer> ps{{QStringLiteral("a"), QStringLiteral("A"), 0, 0, {}}, {QStringLiteral("b"), QStringLiteral("B"), 1, 0, {}}};
        std::vector<std::unique_ptr<MatchRoom>> rooms;
        for (int i = 0; i < 3; ++i) {
            rooms.push_back(std::make_unique<MatchRoom>(QStringLiteral("m_d%1").arg(i), QStringLiteral("ranked"), 1, 11 + i, ps, RoomConfig{},
                                                        nullptr, [](const QString&, const QByteArray&) {}, [](const MatchOutcome&) {}));
            rooms.back()->start();
            QTest::qWait(7);   // different phases
        }
        QTest::qWait(600);
        for (auto& r : rooms) {
            const qint64 due = r->clockNs() * 60 / 1000000000LL;
            const qint64 have = r->ticksDone() + r->slippedTicks();
            QVERIFY2(have <= due && have >= due - 6, qPrintable(QStringLiteral("have %1 due %2").arg(have).arg(due)));
            QCOMPARE(r->frame(), r->ticksDone());
            QVERIFY(r->ticksDone() >= 25);
        }
        rooms.erase(rooms.begin());   // destroying a running room unregisters it; the rest keep ticking
        const qint64 before = rooms[0]->ticksDone();
        QTest::qWait(100);
        QVERIFY(rooms[0]->ticksDone() > before);
    }

    // I-31: garbage.readyFrame. MatchSim::step steps players in index order, so garbage made in tick f reaches a
    // receiver with a lower index than the attacker only before its step f+1. The room's broadcast must carry
    // readyFrame = f (to > from) or f+1 (to < from), equal to an independent MatchSim fed the same inputs.
    void garbageReadyFrameField() {
        QCOMPARE(MatchSim::garbageReadyFrame(10, 0, 1), qint64(10));
        QCOMPARE(MatchSim::garbageReadyFrame(10, 2, 1), qint64(11));
        // 2v2 in index order: p0 (team 1, CPU), p1 (team 0, idle), p2 (team 1, CPU), p3 (team 0, idle)
        std::vector<RoomPlayer> ps;
        const int team[4] = {1, 0, 1, 0};
        for (int i = 0; i < 4; ++i) ps.push_back({QStringLiteral("p%1").arg(i), QStringLiteral("P%1").arg(i), team[i], i / 2, {}});
        RoomConfig rc;
        rc.maxInputsPerSec = 1000000;   // ticks run back-to-back here: no real-time rate cap
        rc.snapEvery = 1000000;
        QList<QJsonObject> garbage;
        bool done = false;
        MatchRoom room(QStringLiteral("m_rf"), QStringLiteral("party"), 2, 31, ps, rc, nullptr,
                       [&](const QString& acc, const QByteArray& b) {
                           if (acc != QStringLiteral("p1") || !b.contains("\"garbage\"")) return;
                           garbage << QJsonDocument::fromJson(b).object();
                       },
                       [&](const MatchOutcome&) { done = true; });
        MatchSim mirror(31, {1, 0, 1, 0}, GarbageStrategy::Rotate);
        blockclash::CpuPlayer c0(blockclash::CpuPlayer::Difficulty::Expert, 5), c2(blockclash::CpuPlayer::Difficulty::Expert, 6);
        std::vector<SimEvent> expect;
        uint16_t last[4] = {0, 0, 0, 0};
        for (int f = 0; f < 6000 && !done && mirror.alive(1) && mirror.alive(3); ++f) {
            QCOMPARE(room.frame(), qint64(f));
            const uint16_t k[4] = {c0.nextInput(mirror.game(0)), 0, c2.nextInput(mirror.game(2)), 0};
            for (int i = 0; i < 4; ++i)
                if (k[i] != last[i]) {
                    QCOMPARE(int(room.submitInput(QStringLiteral("p%1").arg(i), f, k[i])), int(InputBuffer::Result::Accepted));
                    last[i] = k[i];
                }
            std::vector<SimEvent> ev;
            mirror.step({k[0], k[1], k[2], k[3]}, &ev);
            for (const auto& e : ev) if (e.kind == SimEvent::Garbage) expect.push_back(e);
            room.tickForTest(1);
        }
        QCOMPARE(garbage.size(), qsizetype(expect.size()));
        int early = 0, late = 0;
        for (qsizetype j = 0; j < garbage.size(); ++j) {
            const QJsonObject& m = garbage[j];
            const SimEvent& e = expect[size_t(j)];
            const qint64 frame = m.value(QStringLiteral("frame")).toInteger();
            const int from = m.value(QStringLiteral("from")).toString().mid(1).toInt(), to = m.value(QStringLiteral("to")).toString().mid(1).toInt();
            QCOMPARE(from, e.from); QCOMPARE(to, e.to);
            QVERIFY(m.contains(QStringLiteral("readyFrame")));
            const qint64 ready = m.value(QStringLiteral("readyFrame")).toInteger();
            QCOMPARE(ready, e.readyFrame);
            QCOMPARE(ready, to < from ? frame + 1 : frame);
            (to < from ? late : early)++;
        }
        qInfo("I-31 room garbage: total=%d readyFrame=f:%d readyFrame=f+1:%d", int(garbage.size()), early, late);
        QVERIFY2(early >= 2 && late >= 2, qPrintable(QStringLiteral("early %1 late %2").arg(early).arg(late)));
    }

    void reconnectGraceForfeits() {
        std::vector<RoomPlayer> ps{{QStringLiteral("a"), QStringLiteral("A"), 0, 0, {}}, {QStringLiteral("b"), QStringLiteral("B"), 1, 0, {}}};
        RoomConfig rc;
        rc.reconnectGraceMs = 100;
        MatchOutcome out;
        bool done = false;
        MatchRoom room(QStringLiteral("m_g"), QStringLiteral("ranked"), 1, 7, ps, rc, nullptr, [](const QString&, const QByteArray&) {},
                       [&](const MatchOutcome& o) { out = o; done = true; });
        room.setConnected(QStringLiteral("a"), false);
        room.tickForTest(5);
        QVERIFY(!done);
        room.setConnected(QStringLiteral("a"), true);  // back in time
        QTest::qWait(150);
        room.tickForTest(5);
        QVERIFY(!done);
        room.setConnected(QStringLiteral("a"), false);
        QTest::qWait(150);
        room.tickForTest(1);
        QVERIFY(done);
        QCOMPARE(out.winnerTeam, 1);
        QVERIFY(out.forfeited[0]);
        QVERIFY(verifyReplay(out.replay).ok);
    }

    // ---------- matchmaker ----------
    void matchmaker1v1Window() {
        Matchmaker mm;
        QString err;
        QVERIFY(mm.enqueue({QStringLiteral("a"), {QStringLiteral("a")}, {1500}, QStringLiteral("ranked"), 1, 0}, &err));
        QVERIFY(mm.enqueue({QStringLiteral("b"), {QStringLiteral("b")}, {1900}, QStringLiteral("ranked"), 1, 0}, &err));
        QVERIFY(!mm.enqueue({QStringLiteral("a"), {QStringLiteral("a")}, {1500}, QStringLiteral("ranked"), 1, 0}, &err));
        QCOMPARE(err, QStringLiteral("already_queued"));
        QVERIFY(mm.tick(1000).empty());               // 400 apart, window 120
        QVERIFY(mm.tick(10000).empty());              // window 300
        const auto m = mm.tick(16000);                // window 420
        QCOMPARE(m.size(), size_t(1));
        QCOMPARE(mm.totalWaiting(), 0);
        QVERIFY(mm.window(QStringLiteral("ranked"), 0) < mm.window(QStringLiteral("casual"), 0));
        QCOMPARE(mm.window(QStringLiteral("ranked"), 1000000), 1000.0);
        QVERIFY(!mm.enqueue({QStringLiteral("x"), {QStringLiteral("x")}, {1500}, QStringLiteral("bogus"), 1, 0}, &err));
        QVERIFY(!mm.enqueue({QStringLiteral("x"), {QStringLiteral("x")}, {1500}, QStringLiteral("ranked"), 6, 0}, &err));
    }
    void matchmakerPartiesAndBalance() {
        Matchmaker mm;
        QString err;
        // 5v5: parties of 3,2,2,2,1 -> must split 3+2 / 2+2+1
        QVERIFY(mm.enqueue({QStringLiteral("p3"), {QStringLiteral("p3"), QStringLiteral("p3b"), QStringLiteral("p3c")}, {1500, 1500, 1500}, QStringLiteral("casual"), 5, 0}, &err));
        QVERIFY(mm.enqueue({QStringLiteral("q2"), {QStringLiteral("q2"), QStringLiteral("q2b")}, {1500, 1500}, QStringLiteral("casual"), 5, 1}, &err));
        QVERIFY(mm.enqueue({QStringLiteral("r2"), {QStringLiteral("r2"), QStringLiteral("r2b")}, {1500, 1500}, QStringLiteral("casual"), 5, 2}, &err));
        QVERIFY(mm.enqueue({QStringLiteral("s2"), {QStringLiteral("s2"), QStringLiteral("s2b")}, {1500, 1500}, QStringLiteral("casual"), 5, 3}, &err));
        QVERIFY(mm.tick(10).empty());  // only 9 players
        QVERIFY(mm.enqueue({QStringLiteral("t1"), {QStringLiteral("t1")}, {1500}, QStringLiteral("casual"), 5, 4}, &err));
        const auto m = mm.tick(20);
        QCOMPARE(m.size(), size_t(1));
        int sizes[2] = {0, 0};
        for (int t = 0; t < 2; ++t)
            for (const auto& tk : m[0].teams[t]) sizes[t] += static_cast<int>(tk.members.size());
        QCOMPARE(sizes[0], 5);
        QCOMPARE(sizes[1], 5);
        // balance: 4 solos 1000/1100/1900/2000 in casual 2v2 -> teams {1000,2000} vs {1100,1900}
        Matchmaker b(MmParams{5000, 0, 5000, 1});
        const double rs[] = {1000, 1100, 1900, 2000};
        for (int i = 0; i < 4; ++i) QVERIFY(b.enqueue({QStringLiteral("s%1").arg(i), {QStringLiteral("s%1").arg(i)}, {rs[i]}, QStringLiteral("casual"), 2, i}, &err));
        const auto mb = b.tick(10);
        QCOMPARE(mb.size(), size_t(1));
        QVERIFY(std::fabs(mb[0].teamAvg(0) - mb[0].teamAvg(1)) <= 100.0);
        // party larger than team size / removal
        Matchmaker c;
        QVERIFY(!c.enqueue({QStringLiteral("z"), {QStringLiteral("z"), QStringLiteral("y")}, {1, 1}, QStringLiteral("casual"), 1, 0}, &err));
        QVERIFY(c.enqueue({QStringLiteral("z"), {QStringLiteral("z"), QStringLiteral("y")}, {1, 1}, QStringLiteral("casual"), 2, 0}, &err));
        QCOMPARE(c.removeMember(QStringLiteral("y")).size(), 2);  // whole party leaves
        QCOMPARE(c.totalWaiting(), 0);
    }

    // ---------- settlement outbox ----------
    void outboxRetriesAndPersists() {
        QTemporaryDir dir;
        MockNestClient nest;
        QString pa, pb;
        nest.createGuest(QStringLiteral("A"), {}, [&](const NestResult& r) { pa = r.body.value(QStringLiteral("playerId")).toString(); });
        nest.createGuest(QStringLiteral("B"), {}, [&](const NestResult& r) { pb = r.body.value(QStringLiteral("playerId")).toString(); });
        QTRY_VERIFY(!pa.isEmpty() && !pb.isEmpty());
        nest.failAll = true;
        const QString id = QStringLiteral("m_") + QString(32, QLatin1Char('a'));
        const QJsonObject body{{QStringLiteral("matchId"), id},
                               {QStringLiteral("results"), QJsonArray{QJsonObject{{QStringLiteral("playerId"), pa}, {QStringLiteral("won"), true}},
                                                                      QJsonObject{{QStringLiteral("playerId"), pb}, {QStringLiteral("won"), false}}}}};
        {
            SettlementOutbox ob(&nest, dir.path());
            QString err;
            QVERIFY(ob.init(&err));
            QVERIFY(ob.enqueue(id, body));   // durable
            QTRY_COMPARE(nest.settleCalls, 1);
            QCOMPARE(ob.pending(), 1);
            QVERIFY(!ob.degraded());
            QVERIFY(QFile::exists(dir.filePath(id + QStringLiteral(".json"))));
        }
        nest.failAll = false;
        SettlementOutbox ob2(&nest, dir.path());   // "restart": reloads the spool
        QJsonObject confirmed;
        ob2.onSettled = [&](const QString&, const QJsonObject& r) { confirmed = r; };
        QString err;
        QVERIFY(ob2.init(&err));
        QCOMPARE(ob2.pending(), 1);
        ob2.flushNow();
        QTRY_COMPARE(ob2.pending(), 0);
        QVERIFY(!QFile::exists(dir.filePath(id + QStringLiteral(".json"))));
        QCOMPARE(nest.settlements.count(id), size_t(1));
        QCOMPARE(nest.coins(pa), qint64(525));   // backend reward (winner 25)
        QCOMPARE(nest.coins(pb), qint64(510));
        const QJsonArray res = confirmed.value(QStringLiteral("results")).toArray();
        QCOMPARE(res.size(), 2);
        for (const auto& v : res)
            QCOMPARE(v.toObject().value(QStringLiteral("coins")).toInt(), v.toObject().value(QStringLiteral("playerId")).toString() == pa ? 25 : 10);
    }

    void outboxWriteFailureKeepsResult() {
        QTemporaryDir dir;
        MockNestClient nest;
        nest.failAll = true;
        SettlementOutbox ob(&nest, dir.path());
        QString err;
        QVERIFY(ob.init(&err));
        ob.failWritesForTest = true;
        const QString id = QStringLiteral("m_") + QString(32, QLatin1Char('b'));
        QVERIFY(!ob.enqueue(id, {{QStringLiteral("matchId"), id}, {QStringLiteral("results"), QJsonArray()}}));   // not durable
        QCOMPARE(ob.pending(), 1);           // kept in memory, never dropped
        QCOMPARE(ob.unspooled(), 1);
        QVERIFY(ob.degraded());
        QVERIFY(!QFile::exists(dir.filePath(id + QStringLiteral(".json"))));
        ob.failWritesForTest = false;        // disk recovers: the pump spools it
        ob.flushNow();
        QTRY_COMPARE(ob.unspooled(), 0);
        QVERIFY(!ob.degraded());
        QVERIFY(QFile::exists(dir.filePath(id + QStringLiteral(".json"))));
        QCOMPARE(ob.pending(), 1);
    }

    // ---- live presence producer (contract: shared memory 043 / backend presence) ----
    void presenceBodyShape() {
        const QString sid = QStringLiteral("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa");
        const QString p1 = QStringLiteral("22222222-2222-4222-8222-222222222222"), p2 = QStringLiteral("11111111-1111-4111-8111-111111111111");
        PresenceSnapshot s;
        s.connections = 1;   // fewer sockets than players can never be sent (backend rejects)
        s.players = {{p1, QStringLiteral("lobby")}, {p2, QStringLiteral("queue")}, {p1, QStringLiteral("match")}};
        const QJsonObject b = PresenceReporter::buildBody(sid, 7, s);
        QStringList keys = b.keys();
        QCOMPARE(keys, QStringList({QStringLiteral("connections"), QStringLiteral("players"), QStringLiteral("sequence"), QStringLiteral("serverId")}));
        QCOMPARE(b.value(QStringLiteral("sequence")).toInteger(), qint64(7));
        QCOMPARE(b.value(QStringLiteral("connections")).toInt(), 2);
        const QJsonArray pl = b.value(QStringLiteral("players")).toArray();
        QCOMPARE(pl.size(), 2);   // deduplicated, sorted, strongest state wins
        QCOMPARE(pl.at(0).toObject(), (QJsonObject{{QStringLiteral("playerId"), p2}, {QStringLiteral("state"), QStringLiteral("queue")}}));
        QCOMPARE(pl.at(1).toObject(), (QJsonObject{{QStringLiteral("playerId"), p1}, {QStringLiteral("state"), QStringLiteral("match")}}));
        PresenceSnapshot big;
        big.connections = 500000;   // over capacity: fail closed (empty), never clamped/truncated
        QVERIFY(PresenceReporter::buildBody(sid, 1, big).isEmpty());
    }

    static QString nthUuid(int i) { return QStringLiteral("%1-0000-4000-8000-000000000000").arg(i, 8, 16, QLatin1Char('0')); }

    void presenceCapacityBoundary() {
        const QString sid = QStringLiteral("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa");
        PresenceSnapshot s;
        for (int i = 0; i < PresenceReporter::kMaxPlayers; ++i) s.players.push_back({nthUuid(i), QStringLiteral("lobby")});
        s.connections = PresenceReporter::kMaxConnections;
        QJsonObject b = PresenceReporter::buildBody(sid, 1, s);   // exactly at both limits: complete report
        QCOMPARE(b.value(QStringLiteral("players")).toArray().size(), PresenceReporter::kMaxPlayers);
        QCOMPARE(b.value(QStringLiteral("connections")).toInt(), PresenceReporter::kMaxConnections);
        s.players.push_back(s.players.front());                     // duplicate rows do not count
        QVERIFY(!PresenceReporter::buildBody(sid, 1, s).isEmpty());
        s.connections = PresenceReporter::kMaxConnections + 1;
        QVERIFY(PresenceReporter::buildBody(sid, 1, s).isEmpty());
        s.connections = 0;   // raised to players.size()
        QCOMPARE(PresenceReporter::buildBody(sid, 1, s).value(QStringLiteral("connections")).toInt(), PresenceReporter::kMaxPlayers);
        s.players.push_back({nthUuid(PresenceReporter::kMaxPlayers), QStringLiteral("match")});
        QVERIFY(PresenceReporter::buildBody(sid, 1, s).isEmpty());   // 10001 unique players
    }

    void presenceOversizeRecovery() {
        MockNestClient nest;
        PresenceSnapshot cur;
        cur.connections = 1; cur.players = {{nthUuid(1), QStringLiteral("lobby")}};
        PresenceReporter pr(&nest, [&]() { return cur; }, 60000, 20, 300);
        pr.start();
        QTRY_COMPARE(pr.acked(), 1);
        QCOMPARE(pr.sequence(), qint64(1));
        QVERIFY(!pr.degraded());
        // grows past the contract: nothing sent, no sequence consumed, degraded observable
        cur.players.clear();
        for (int i = 0; i <= PresenceReporter::kMaxPlayers; ++i) cur.players.push_back({nthUuid(i), QStringLiteral("lobby")});
        cur.connections = PresenceReporter::kMaxPlayers + 1;
        pr.reportNow(); pr.reportNow();
        QVERIFY(pr.degraded());
        QCOMPARE(pr.oversizedSkips(), 2);
        QCOMPARE(nest.presenceCalls, 1);
        QCOMPARE(pr.sequence(), qint64(1));
        // connections alone over capacity is degraded too
        cur.players.resize(5); cur.connections = PresenceReporter::kMaxConnections + 1;
        pr.reportNow();
        QCOMPARE(nest.presenceCalls, 1);
        // back within limits: recovers with the next sequence, accepted by the backend
        cur.connections = 5;
        pr.reportNow();
        QVERIFY(!pr.degraded());
        QTRY_COMPARE(pr.acked(), 2);
        QCOMPARE(pr.sequence(), qint64(2));
        QCOMPARE(nest.presenceLog.back().value(QStringLiteral("players")).toArray().size(), 5);
        // sequence near Number.MAX_SAFE_INTEGER: a fresh serverId stream starts at 1
        const QString oldSid = pr.serverId();
        pr.setSequenceForTest(PresenceReporter::kMaxSafeSequence - 1);
        pr.reportNow();
        QTRY_COMPARE(pr.acked(), 3);
        QVERIFY(pr.serverId() != oldSid && isValidUuid(pr.serverId()));
        QCOMPARE(pr.sequence(), qint64(1));
        pr.stop(false);
    }

    void presenceMockBackendContract() {
        MockNestClient nest;
        const QString sid = QStringLiteral("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa");
        const QString p1 = QStringLiteral("11111111-1111-4111-8111-111111111111");
        auto post = [&](const QJsonObject& body) {
            NestResult out; bool done = false;
            nest.presenceHeartbeat(body, [&](const NestResult& r) { out = r; done = true; });
            [&] { QTRY_VERIFY(done); }();
            return out;
        };
        PresenceSnapshot s; s.connections = 1; s.players = {{p1, QStringLiteral("lobby")}};
        NestResult r = post(PresenceReporter::buildBody(sid, 1, s));
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("serverId")).toString(), sid);
        QCOMPARE(r.body.value(QStringLiteral("sequence")).toInt(), 1);
        QCOMPARE(r.body.value(QStringLiteral("idempotent")).toBool(true), false);
        const QDateTime acc = QDateTime::fromString(r.body.value(QStringLiteral("acceptedAt")).toString(), Qt::ISODateWithMs);
        const QDateTime exp = QDateTime::fromString(r.body.value(QStringLiteral("expiresAt")).toString(), Qt::ISODateWithMs);
        QVERIFY(acc.isValid() && exp.isValid());
        QCOMPARE(acc.msecsTo(exp), qint64(30000));
        r = post(PresenceReporter::buildBody(sid, 1, s));              // exact replay: idempotent ack
        QVERIFY(r.ok);
        QCOMPARE(r.body.value(QStringLiteral("idempotent")).toBool(), true);
        QCOMPARE(r.body.value(QStringLiteral("acceptedAt")).toString(), acc.toString(Qt::ISODateWithMs));
        s.players[0].second = QStringLiteral("queue");
        r = post(PresenceReporter::buildBody(sid, 1, s));              // same sequence, other content
        QCOMPARE(r.httpStatus, 409);
        QCOMPARE(r.upstreamCode, QStringLiteral("presence_sequence_conflict"));
        r = post(PresenceReporter::buildBody(sid, 2, s));
        QVERIFY(r.ok);
        r = post(PresenceReporter::buildBody(sid, 1, s));              // older
        QCOMPARE(r.upstreamCode, QStringLiteral("presence_sequence_outdated"));
        // validation: players > connections, duplicates, bad state, bad id, extra field, bad sequence
        QJsonObject bad = PresenceReporter::buildBody(sid, 3, s);
        bad.insert(QStringLiteral("connections"), 0);
        QCOMPARE(post(bad).upstreamCode, QStringLiteral("invalid_presence"));
        bad = PresenceReporter::buildBody(sid, 3, s);
        bad.insert(QStringLiteral("players"), QJsonArray{QJsonObject{{QStringLiteral("playerId"), p1}, {QStringLiteral("state"), QStringLiteral("lobby")}},
                                                          QJsonObject{{QStringLiteral("playerId"), p1}, {QStringLiteral("state"), QStringLiteral("lobby")}}});
        bad.insert(QStringLiteral("connections"), 5);
        QCOMPARE(post(bad).upstreamCode, QStringLiteral("invalid_presence"));
        bad = PresenceReporter::buildBody(sid, 3, s);
        bad.insert(QStringLiteral("players"), QJsonArray{QJsonObject{{QStringLiteral("playerId"), p1}, {QStringLiteral("state"), QStringLiteral("grace")}}});
        QCOMPARE(post(bad).upstreamCode, QStringLiteral("invalid_presence"));
        bad = PresenceReporter::buildBody(QStringLiteral("not-a-uuid"), 3, s);
        QCOMPARE(post(bad).upstreamCode, QStringLiteral("invalid_presence"));
        bad = PresenceReporter::buildBody(sid, 3, s);
        bad.insert(QStringLiteral("extra"), 1);
        QCOMPARE(post(bad).upstreamCode, QStringLiteral("invalid_presence"));
        bad = PresenceReporter::buildBody(sid, 0, s);
        QCOMPARE(post(bad).httpStatus, 400);
    }

    void presenceReporterLifecycle() {
        MockNestClient nest;
        PresenceSnapshot cur;
        const QString p1 = QStringLiteral("11111111-1111-4111-8111-111111111111");
        PresenceReporter pr(&nest, [&]() { return cur; }, 60000, 50, 300);
        QVERIFY(isValidUuid(pr.serverId()));
        pr.start();
        QTRY_COMPARE(pr.acked(), 1);
        QCOMPARE(pr.sequence(), qint64(1));
        // a burst of changes coalesces into one debounced report
        cur.connections = 1; cur.players = {{p1, QStringLiteral("lobby")}};
        for (int i = 0; i < 20; ++i) pr.markDirty();
        QTRY_COMPARE(pr.acked(), 2);
        QTest::qWait(150);
        QCOMPARE(nest.presenceCalls, 2);
        QCOMPARE(pr.sequence(), qint64(2));
        QCOMPARE(pr.lastAck().value(QStringLiteral("sequence")).toInt(), 2);
        // unchanged snapshot on the periodic path still takes a new sequence (renews the lease)
        pr.reportNow();
        QTRY_COMPARE(pr.acked(), 3);
        QCOMPARE(pr.sequence(), qint64(3));
        // hung request: only one in flight; watchdog frees it; reports meanwhile coalesce
        nest.dropPresence = true;
        pr.reportNow();
        QVERIFY(pr.inFlight());
        pr.reportNow(); pr.reportNow(); pr.markDirty();
        QCOMPARE(nest.presenceCalls, 4);
        QTRY_VERIFY(!pr.inFlight());
        QCOMPARE(pr.failures(), 1);
        // unknown outcome + identical snapshot -> retried with the SAME sequence
        nest.dropPresence = false;
        QTRY_COMPARE(nest.presenceCalls, 5);   // the coalesced follow-up
        QTRY_COMPARE(pr.acked(), 4);
        QCOMPARE(nest.presenceLog[3].value(QStringLiteral("sequence")).toInteger(), qint64(4));
        QCOMPARE(nest.presenceLog[4].value(QStringLiteral("sequence")).toInteger(), qint64(4));
        // 503: retry; but the snapshot changed meanwhile -> new sequence
        nest.failPresence = true;
        pr.reportNow();
        QTRY_COMPARE(pr.failures(), 2);
        nest.failPresence = false;
        cur.players.clear(); cur.connections = 0;
        pr.reportNow();
        QTRY_COMPARE(pr.acked(), 5);
        QCOMPARE(nest.presenceLog.back().value(QStringLiteral("sequence")).toInteger(), qint64(6));
        QCOMPARE(nest.presenceLog.back().value(QStringLiteral("players")).toArray().size(), 0);
        // stop: final empty snapshot with a new sequence, then silence
        pr.stop(true);
        const int calls = nest.presenceCalls;
        QCOMPARE(nest.presenceLog.back().value(QStringLiteral("sequence")).toInteger(), qint64(7));
        pr.markDirty(); pr.reportNow(); pr.stop(true);
        QTest::qWait(150);
        QCOMPARE(nest.presenceCalls, calls);
    }
};

QTEST_GUILESS_MAIN(TstServerUnits)
#include "tst_server_units.moc"
