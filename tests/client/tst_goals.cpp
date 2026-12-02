// Sprint success path + deterministic Ultra (fixed seed via GameSession::debugSetup, auto-pilot drives).
// Separate from tst_challenge.cpp (owned by another task). Isolated QSettings store.
#include <QtTest>
#include <QSignalSpy>
#include "GameSession.h"
#include "KeyInput.h"
using namespace blockclash;

class TstGoals : public QObject {
    Q_OBJECT
    static int run(GameSession& s, int limit) { int n = 0; while (s.running() && n < limit) { s.advanceFrames(1); ++n; } return n; }
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("BlockClashGoalsTest");
        QCoreApplication::setApplicationName("bc_goals_tests");
        QSettings().clear();
    }
    void cleanupTestCase() { QSettings().clear(); }

    void sprintSuccessWritesPbAndReplayKeepsMode() {
        QSettings().clear();
        GameSession s; KeyInput k; s.setKeys(&k);
        s.debugSetup(0x5eed1234ULL, true); s.setAutoPilot(true);
        QSignalSpy fin(&s, &GameSession::finished);
        s.startSprint();
        run(s, 60 * 60 * 20);
        QVERIFY2(!s.running(), "auto-pilot did not finish 40 lines in 20 sim minutes");
        QCOMPARE(fin.count(), 1);
        const QVariantMap r = s.resultStats();
        QCOMPARE(r.value("goal").toInt(), int(GameSession::GoalSprint));
        QVERIFY(r.value("completed").toBool());
        QVERIFY(r.value("lines").toInt() >= 40);
        QVERIFY(r.value("newBest").toBool());
        const qint64 ms = r.value("timeMs").toLongLong();
        QVERIFY(ms > 0);
        QCOMPARE(GameSession::personalBests().value("sprintMs").toLongLong(), ms);
        s.replay();
        QCOMPARE(s.goal(), int(GameSession::GoalSprint));
        QCOMPARE(s.mode(), int(GameSession::Solo));
        QVERIFY(s.running());
        // same seed + same pilot -> identical time; not strictly better, so PB unchanged
        run(s, 60 * 60 * 20);
        QCOMPARE(s.resultStats().value("timeMs").toLongLong(), ms);
        QVERIFY(!s.resultStats().value("newBest").toBool());
        QCOMPARE(GameSession::personalBests().value("sprintMs").toLongLong(), ms);
    }
    void pilotWithoutTestFlagNeverWritesPb() {
        QSettings().clear();
        GameSession s; KeyInput k; s.setKeys(&k);
        s.debugSetup(0x5eed1234ULL, false); s.setAutoPilot(true);
        s.startSprint(); run(s, 60 * 60 * 20);
        QVERIFY(s.resultStats().value("completed").toBool());
        QCOMPARE(GameSession::personalBests().value("sprintMs").toLongLong(), 0LL);
    }
    void ultraFixedSeedIsDeterministic() {
        QSettings().clear();
        qint64 score[2]; int lines[2];
        for (int i = 0; i < 2; ++i) {
            GameSession s; KeyInput k; s.setKeys(&k);
            s.debugSetup(0xC0FFEEULL, true); s.setAutoPilot(true);
            s.startUltra(); run(s, GameSession::kUltraFrames + 60 * 10);
            QVERIFY(!s.running());
            const QVariantMap r = s.resultStats();
            QCOMPARE(r.value("goal").toInt(), int(GameSession::GoalUltra));
            QVERIFY2(r.value("completed").toBool(), "pilot topped out before 120 s");
            QCOMPARE(r.value("timeMs").toLongLong(), 120000LL);
            score[i] = r.value("score").toLongLong(); lines[i] = r.value("lines").toInt();
        }
        QVERIFY(score[0] > 0);
        QCOMPARE(score[1], score[0]); QCOMPARE(lines[1], lines[0]);
        QCOMPARE(GameSession::personalBests().value("ultraScore").toLongLong(), score[0]);
    }
    void advanceFramesRespectsPause() {
        GameSession s; KeyInput k; s.setKeys(&k);
        s.debugSetup(7, false); s.startSprint();
        s.advanceFrames(240);
        const int f = s.frameCount();
        s.togglePause(); QVERIFY(s.paused());
        s.advanceFrames(600);
        QCOMPARE(s.frameCount(), f);
    }
};
QTEST_MAIN(TstGoals)
#include "tst_goals.moc"
