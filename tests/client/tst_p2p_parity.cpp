// I-10 / I-26: the client P2P lockstep (GameSession, two peers) must produce exactly the state the server's
// P2P replay verifier reproduces from the signed input log. The verifier path is server/src/P2pVerifier.cpp
// -> bcs::MatchSim (compiled into this test unchanged, read-only), so here we replay the client's own
// settlement rows through MatchSim the same way verifyP2pMatch does and compare every frame.
// Also pins the cross-language finalStateHash vectors recorded in docs/PROTOCOL.md (I-26).
#include "GameSession.h"
#include "MatchSim.h"
#include "NetClient.h"
#include <blockclash/Protocol.h>
#include <deque>
#include <QtTest>
#include <blockclash/Sha256.h>

using namespace blockclash;

namespace {
QByteArray qb(const std::vector<uint8_t>& v) { return QByteArray(reinterpret_cast<const char*>(v.data()), qsizetype(v.size())); }
// finalStateHash = SHA256("Tetris/P2P/state/v1" 0x00 || u32le len || host || u32le len || guest), computed independently.
QString refFinalHash(const QByteArray& host, const QByteArray& guest) {
    QByteArray m("Tetris/P2P/state/v1"); m.append('\0');
    for (const QByteArray* p : {&host, &guest}) {
        const quint32 n = quint32(p->size());
        m.append(char(n & 0xFF)); m.append(char((n >> 8) & 0xFF)); m.append(char((n >> 16) & 0xFF)); m.append(char((n >> 24) & 0xFF));
        m.append(*p);
    }
    return QString::fromLatin1(QCryptographicHash::hash(m, QCryptographicHash::Sha256).toHex());
}
bcp2p::Ticket ticket(const QString& id) {
    bcp2p::Ticket t; t.v = 1; t.playerId = id; t.ticketId = "tk-" + id; t.matchId = "pm-parity"; t.seed = 4242; t.rulesVersion = "bc-rules-1";
    t.items = {{0, "item_slow", 2}, {1, "item_haste", 2}, {2, "item_obscure", 1}};
    return t;
}
// verifier-side loadout from the same tickets (P2pVerifier: rules->bySku(sku)->itemId; bc-rules-1 ids)
bcs::Loadout loadout() { return {{0, 2, 2}, {1, 1, 2}, {2, 3, 1}}; }
}  // namespace

class TestP2pParity : public QObject {
    Q_OBJECT
private slots:
    void lockstepMatchesVerifierReplay() {
        const quint64 seed = 4242;
        const bcp2p::Ticket th = ticket("amy"), tg = ticket("bob");
        GameSession host, guest;
        host.debugStartP2p(seed, true, &th, &tg);
        guest.debugStartP2p(seed, false, &th, &tg);
        QVERIFY(host.itemsActive()); QVERIFY(guest.itemsActive());
        // verifier replay: MatchSim(seed, {0,1}, Rotate, loadouts, coreRulesVersion 1), default Settings
        bcs::MatchSim sim(seed, {0, 1}, GarbageStrategy::Rotate, {loadout(), loadout()}, 1);
        QVERIFY2(sim.valid(), qPrintable(sim.error()));
        // inputs: two CPU players (Expert host, Easy guest) reading the VERIFIER's fields, so any divergence
        // in the client would also change the inputs and is caught by the per-frame comparison below.
        CpuPlayer c0(CpuPlayer::Difficulty::Expert, 11), c1(CpuPlayer::Difficulty::Easy, 22);
        using P2pItem = proto::P2pItem;
        auto itemAt = [](int f, int p) -> std::optional<P2pItem> {
            if (p == 0 && f == 120) return P2pItem{1, "enemy"};   // haste (gravity_up) -> guest
            if (p == 1 && f == 240) return P2pItem{0, "self"};    // slow (gravity_down) -> self
            if (p == 1 && f == 241) return P2pItem{0, "self"};    // on cooldown -> rejected, must NOT be logged
            if (p == 0 && f == 400) return P2pItem{2, "enemy"};   // obscure (preview_hide) -> guest
            if (p == 0 && f == 1200) return P2pItem{1, "enemy"};  // second haste
            return std::nullopt;
        };
        int f = 0, garbageFrames = 0, usesLogged = 0;
        bool liveH = true, liveG = true;
        for (; f < 54000 && !sim.finished(); ++f) {
            const quint16 k0 = c0.nextInput(sim.game(0)), k1 = c1.nextInput(sim.game(1));
            const int pend = sim.game(0).pendingGarbage() + sim.game(1).pendingGarbage();
            liveH = host.debugP2pFrame(k0, itemAt(f, 0), k1, itemAt(f, 1));
            liveG = guest.debugP2pFrame(k0, itemAt(f, 0), k1, itemAt(f, 1));
            // verifier replay of the row the client just logged (P2pVerifier.cpp "deterministic replay")
            const QJsonArray row = host.p2pRowsForTest().last().toArray();
            QCOMPARE(guest.p2pRowsForTest().last().toArray(), row);
            QCOMPARE(row.at(0).toInt(), f);
            if (row.size() == 4) {
                for (const auto& uv : row.at(3).toArray()) {
                    const QJsonObject u = uv.toObject();
                    const int p = u.value("player").toInt(), slot = u.value("slot").toInt(), target = u.value("target").toInt();
                    const int expectTarget = (slot == 0 ? p : 1 - p);   // item_slow is Self; haste/obscure Opponent
                    QCOMPARE(target, expectTarget);
                    QCOMPARE(int(sim.useItem(p, slot, target, nullptr)), int(ItemUseError::Ok));
                    ++usesLogged;
                }
            }
            sim.step({quint16(row.at(1).toInt()), quint16(row.at(2).toInt())}, nullptr);
            if (sim.game(0).pendingGarbage() + sim.game(1).pendingGarbage() > pend) ++garbageFrames;
            for (int p = 0; p < 2; ++p) {
                const QByteArray ref = qb(sim.game(p).stateBytes());
                if (host.stateBytesForTest(p) != ref || guest.stateBytesForTest(p) != ref)
                    QFAIL(qPrintable(QStringLiteral("state diverged from verifier replay at frame %1 player %2").arg(f).arg(p)));
            }
            QCOMPARE(liveH, !sim.finished()); QCOMPARE(liveG, !sim.finished());
        }
        QVERIFY2(sim.finished(), "the CPU match must end by top-out within the frame cap");
        QCOMPARE(usesLogged, 4);                       // the cooldown-rejected use at f=241 is not in the log
        QVERIFY2(garbageFrames >= 3, qPrintable(QString::number(garbageFrames)));   // garbage routing exercised
        QCOMPARE(host.p2pRowsForTest().size(), f);     // rows cover frames 0..finalFrame-1
        const QString verifierHash = refFinalHash(qb(sim.game(0).stateBytes()), qb(sim.game(1).stateBytes()));
        QCOMPARE(host.finalStateHashForTest(), verifierHash);
        QCOMPARE(guest.finalStateHashForTest(), verifierHash);
        // golden (I-26 vector V3): any core/sim/routing change that alters this match must be deliberate
        QCOMPARE(f, 5586); QCOMPARE(sim.winnerTeam(), 0);
        QCOMPARE(verifierHash, QStringLiteral("efc4564e3a6543493596b5311b7ca834c69b20bd95c9d32951ee7a65c6a2b921"));
        qInfo("parity match: finalFrame=%d winnerTeam=%d garbageFrames=%d finalStateHash=%s", f, sim.winnerTeam(), garbageFrames,
              qPrintable(verifierHash));
    }

    // I-31: ONLINE prediction parity. 2v2 in MatchSim index order a(0, team 1), me(1, team 0), c(2, team 1),
    // d(3, team 0); the two enemy Expert CPUs attack while "me" and ally d idle (keys 0, as the client's local input in this test). Garbage from c (index 2 > 1) reaches me
    // after my step in that tick (readyFrame = frame+1); garbage from a (index 0 < 1) before it (readyFrame = frame).
    // Messages are built from the MatchSim events exactly as MatchRoom::tickOnce sends them and delivered with
    // `lag` ticks of latency (rollback path). The predicted state must equal MatchSim's for player 1 at every
    // frame where nothing is in flight, snaps must never mismatch, and without readyFrame (pre-I-31) it must diverge.
private:
    struct OnlineRun { bool readyFrameOk = true; int compared = 0, early = 0, late = 0, divergedAt = -1, rollbacks = 0, mismatches = 0; bool authoritative = false; };
    OnlineRun runOnline(bool sendReadyFrame, int lag) {
        OnlineRun r;
        const quint64 seed = 9001;
        const QStringList ids = {"a", "me", "c", "d"};
        NetClient net; GameSession gs; gs.setNet(&net);
        proto::MatchFound mf; mf.matchId = "m31"; mf.seed = seed; mf.teamSize = 2; mf.youId = "me"; mf.youTeam = 0; mf.youSlot = 0;
        mf.players = {{"a", "A", 1, 0}, {"me", "Me", 0, 0}, {"c", "C", 1, 1}, {"d", "D", 0, 1}};
        net.injectMessage(QString::fromUtf8(proto::toBytes(proto::matchFound(mf))));
        if (gs.mode() != int(GameSession::Online)) return r;
        bcs::MatchSim sim(seed, {1, 0, 1, 0}, GarbageStrategy::Rotate);
        CpuPlayer ca(CpuPlayer::Difficulty::Expert, 5), cc(CpuPlayer::Difficulty::Expert, 6);
        std::deque<std::pair<int, QByteArray>> inFlight;   // (deliver at tick, message)
        for (int t = 0; t < 6000 && !sim.finished() && sim.alive(1); ++t) {
            const quint16 k0 = ca.nextInput(sim.game(0)), k2 = cc.nextInput(sim.game(2));
            std::vector<bcs::SimEvent> ev;
            sim.step({k0, 0, k2, 0}, &ev);   // MatchRoom::tickOnce: f = frame before step
            for (const auto& e : ev) {
                if (e.kind != bcs::SimEvent::Garbage || e.to != 1) continue;
                if (e.readyFrame != (e.from > e.to ? qint64(t) + 1 : qint64(t))) r.readyFrameOk = false;
                (e.readyFrame == t ? r.early : r.late)++;
                inFlight.emplace_back(t + lag, proto::toBytes(proto::garbage("m31", ids[e.from], ids[e.to], e.lines, t, e.holeSeed,
                                                                             sendReadyFrame ? e.readyFrame : -1)));
            }
            gs.advanceFrames(1);   // client count t+1
            while (!inFlight.empty() && inFlight.front().first <= t) { net.injectMessage(QString::fromUtf8(inFlight.front().second)); inFlight.pop_front(); }
            if (!inFlight.empty() || gs.authoritative()) continue;
            ++r.compared;
            if (gs.stateBytesForTest(0) != qb(sim.game(1).stateBytes())) { r.divergedAt = t + 1; break; }
            if ((t + 1) % 30 == 0) {   // the server's own snap of my field: the client's real fallback check
                proto::Snap sn; sn.matchId = "m31"; sn.frame = t + 1;
                proto::SnapPlayer sp; sp.playerId = "me";
                sp.board = QByteArray(reinterpret_cast<const char*>(sim.game(1).board().data()), kCols * kRows);
                sn.players = {sp};
                net.injectMessage(QString::fromUtf8(proto::toBytes(proto::snap(sn))));
            }
        }
        r.rollbacks = gs.rollbacks(); r.mismatches = gs.mismatches(); r.authoritative = gs.authoritative();
        gs.quit();
        return r;
    }
private slots:
    void onlineGarbagePredictionMatchesMatchSim() {
        for (int lag : {0, 4}) {
            const OnlineRun r = runOnline(true, lag);
            qInfo("I-31 lag=%d compared=%d early(readyFrame=f)=%d late(readyFrame=f+1)=%d rollbacks=%d mismatches=%d", lag,
                  r.compared, r.early, r.late, r.rollbacks, r.mismatches);
            QVERIFY(r.readyFrameOk);
            QVERIFY2(r.divergedAt < 0, qPrintable(QStringLiteral("lag %1: prediction diverged from MatchSim at frame %2").arg(lag).arg(r.divergedAt)));
            QVERIFY2(r.early >= 2 && r.late >= 2, qPrintable(QStringLiteral("both orders must be exercised: early %1 late %2").arg(r.early).arg(r.late)));
            QVERIFY(r.compared > 300);
            QCOMPARE(r.mismatches, 0);
            QVERIFY(!r.authoritative);
            QVERIFY(r.rollbacks >= r.early + r.late);   // every delivery of an already-simulated frame rolls back
        }
        // sensitivity: the same match without readyFrame (pre-I-31 wire) applies the f+1 garbage one frame early
        const OnlineRun old = runOnline(false, 0);
        qInfo("I-31 pre-fix wire (no readyFrame): divergedAt=%d authoritative=%d mismatches=%d", old.divergedAt, int(old.authoritative), old.mismatches);
        QVERIFY2(old.divergedAt >= 0 || old.authoritative || old.mismatches > 0, "pre-I-31 behaviour should diverge in this scripted match");
    }

    // I-26 cross-language vectors (docs/PROTOCOL.md "P2P finalStateHash"). Changing any of these hex values
    // is a protocol break: Codex's Node implementation and the server verifier must change in the same pass.
    void finalStateHashVectors() {
        // V1: hash framing only (host = 00 01 02, guest = empty)
        QCOMPARE(refFinalHash(QByteArray::fromHex("000102"), QByteArray()),
                 QStringLiteral("ce170c876f8d1876c454a0315c02c77174192c7b4067d592136f2e20d0be9679"));
        // V2: seed 4242, no items, default Settings, 120 lockstep frames, host hard-drops on every 30th frame
        //     (keys=8 on f%30==0, else 0), guest idle.
        GameSession s; s.debugStartP2p(4242, true, nullptr, nullptr);
        for (int f = 0; f < 120; ++f) QVERIFY(s.debugP2pFrame(f % 30 == 0 ? 8 : 0, std::nullopt, 0, std::nullopt));
        const QByteArray h = s.stateBytesForTest(0), g = s.stateBytesForTest(1);
        qInfo("V2 host len=%d sha256=%s guest len=%d sha256=%s final=%s", int(h.size()),
              QCryptographicHash::hash(h, QCryptographicHash::Sha256).toHex().constData(), int(g.size()),
              QCryptographicHash::hash(g, QCryptographicHash::Sha256).toHex().constData(), qPrintable(s.finalStateHashForTest()));
        QCOMPARE(s.finalStateHashForTest(), refFinalHash(h, g));
        QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(h, QCryptographicHash::Sha256).toHex()), QStringLiteral("748dd5f8b0f7301bb73c3efdec64d899212c2a33ad35b5789a9a63a646b958a0"));
        QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(g, QCryptographicHash::Sha256).toHex()), QStringLiteral("2dd95856f446feec639e4df5022c0651350e54e9a5a9d7fff9149701bded76d6"));
        QCOMPARE(s.finalStateHashForTest(), QStringLiteral("8511f623651db83b7959f18bfc9450e9278d9bb8251192855d438e01d76061fc"));
    }
};

QTEST_GUILESS_MAIN(TestP2pParity)
#include "tst_p2p_parity.moc"
