// I-26: exports the documented P2P finalStateHash vectors V2/V3 (docs/PROTOCOL.md) with their full stateBytes
// as tests/vectors/p2p_final_state_v1.json for Codex's Node verifier (tests/codex/check-state-digest.mjs).
// Regenerates both through bcs::MatchSim (the server replay verifier; tst_p2p_parity proves the client
// lockstep equals it frame-by-frame), replicating the inputs of tst_p2p_parity.cpp, and asserts the
// documented hashes so the artifact can never drift from the pinned vectors.
#include "MatchSim.h"
#include <QtTest>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <blockclash/Game.h>

using namespace blockclash;

namespace {
QByteArray qb(const std::vector<uint8_t>& v) { return QByteArray(reinterpret_cast<const char*>(v.data()), qsizetype(v.size())); }
QString sha(const QByteArray& b) { return QString::fromLatin1(QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex()); }
// finalStateHash = SHA256("Tetris/P2P/state/v1" 0x00 || u32le len || host || u32le len || guest)
QString finalHash(const QByteArray& host, const QByteArray& guest) {
    QByteArray m("Tetris/P2P/state/v1"); m.append('\0');
    for (const QByteArray* p : {&host, &guest}) {
        const quint32 n = quint32(p->size());
        m.append(char(n & 0xFF)); m.append(char((n >> 8) & 0xFF)); m.append(char((n >> 16) & 0xFF)); m.append(char((n >> 24) & 0xFF));
        m.append(*p);
    }
    return sha(m);
}
QJsonObject vec(const QString& name, quint64 seed, const QString& desc, const QByteArray& h, const QByteArray& g) {
    return {{"name", name}, {"seed", QString::number(seed)}, {"description", desc}, {"stateBytesVersion", int(Game::kStateBytesVersion)},
            {"hostHex", QString::fromLatin1(h.toHex())}, {"guestHex", QString::fromLatin1(g.toHex())},
            {"hostSha256", sha(h)}, {"guestSha256", sha(g)}, {"finalStateHash", finalHash(h, g)}};
}
}  // namespace

class TestStateVectors : public QObject {
    Q_OBJECT
private slots:
    void exportVectors() {
        QJsonArray out;
        {   // V2: seed 4242, no items, default Settings, 120 frames; host hard-drops (keys=8) on f%30==0, guest idle
            bcs::MatchSim sim(4242, {0, 1}, GarbageStrategy::Rotate, {}, 0);   // no tickets: no rules table
            QVERIFY2(sim.valid(), qPrintable(sim.error()));
            for (int f = 0; f < 120; ++f) sim.step({quint16(f % 30 == 0 ? 8 : 0), 0}, nullptr);
            const QByteArray h = qb(sim.game(0).stateBytes()), g = qb(sim.game(1).stateBytes());
            QCOMPARE(sha(h), QStringLiteral("748dd5f8b0f7301bb73c3efdec64d899212c2a33ad35b5789a9a63a646b958a0"));
            QCOMPARE(sha(g), QStringLiteral("2dd95856f446feec639e4df5022c0651350e54e9a5a9d7fff9149701bded76d6"));
            QCOMPARE(finalHash(h, g), QStringLiteral("8511f623651db83b7959f18bfc9450e9278d9bb8251192855d438e01d76061fc"));
            out.append(vec("V2", 4242, "seed 4242, no items, default Settings, 120 lockstep frames; host keys=8 (hard drop) when f%30==0 else 0; guest 0", h, g));
        }
        {   // V3: tickets item_slow x2 (slot 0), item_haste x2 (slot 1), item_obscure x1 (slot 2) both sides;
            // CPU Expert(11) host vs Easy(22) guest until host wins at finalFrame 5586
            const bcs::Loadout lo{{0, 2, 2}, {1, 1, 2}, {2, 3, 1}};
            bcs::MatchSim sim(4242, {0, 1}, GarbageStrategy::Rotate, {lo, lo}, 1);
            QVERIFY2(sim.valid(), qPrintable(sim.error()));
            CpuPlayer c0(CpuPlayer::Difficulty::Expert, 11), c1(CpuPlayer::Difficulty::Easy, 22);
            auto use = [&](int f, int p) -> int {   // logged uses only (f=241 cooldown reject is not logged)
                if (p == 0 && (f == 120 || f == 1200)) return 1;
                if (p == 1 && f == 240) return 0;
                if (p == 0 && f == 400) return 2;
                return -1;
            };
            int f = 0;
            for (; f < 54000 && !sim.finished(); ++f) {
                const quint16 k0 = c0.nextInput(sim.game(0)), k1 = c1.nextInput(sim.game(1));
                for (int p = 0; p < 2; ++p) {
                    const int slot = use(f, p);
                    if (slot >= 0) QCOMPARE(int(sim.useItem(p, slot, slot == 0 ? p : 1 - p, nullptr)), int(ItemUseError::Ok));
                }
                sim.step({k0, k1}, nullptr);
            }
            QCOMPARE(f, 5586); QCOMPARE(sim.winnerTeam(), 0);
            const QByteArray h = qb(sim.game(0).stateBytes()), g = qb(sim.game(1).stateBytes());
            QCOMPARE(finalHash(h, g), QStringLiteral("efc4564e3a6543493596b5311b7ca834c69b20bd95c9d32951ee7a65c6a2b921"));
            out.append(vec("V3", 4242, "seed 4242, both tickets item_slow x2 (slot 0), item_haste x2 (slot 1), item_obscure x1 (slot 2); "
                           "CPU Expert seed 11 (host) vs Easy seed 22 (guest); uses host f120 slot1->guest, guest f240 slot0->self, "
                           "host f400 slot2->guest, host f1200 slot1->guest; host wins, finalFrame 5586", h, g));
        }
        QFile file(QStringLiteral(BC_VECTORS_DIR "/p2p_final_state_v1.json"));
        QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(file.errorString()));
        file.write(QJsonDocument(out).toJson(QJsonDocument::Indented));
    }
};

QTEST_GUILESS_MAIN(TestStateVectors)
#include "tst_state_vectors.moc"
