// Deterministic tests for the Solo short-session challenges (Sprint 40 lines / Ultra 120 s).
// Time is measured in simulated 60 Hz frames (GameSession::advanceFrames), never wall clock,
// except pausedChallengeDoesNotConsumeTime which drives the real QTimer path on purpose.
#include <QtTest>
#include <QSignalSpy>
#include "GameSession.h"
#include "KeyInput.h"
using namespace blockclash;

class TstChallenge : public QObject {
    Q_OBJECT
    static constexpr int kCountdown = 3 * kTicksPerSecond;

    // Advance until finished or `limit` frames; pulses hard drop every other frame when `drop`.
    static int runUntilFinished(GameSession& s, KeyInput& k, int limit, bool drop) {
        int n = 0;
        while (s.running() && n < limit) {
            if (drop) { if (n % 2) k.keyReleased(Qt::Key_Space); else k.keyPressed(Qt::Key_Space); }
            s.advanceFrames(1); ++n;
        }
        return n;
    }

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("BlockClashChallengeTest");
        QCoreApplication::setApplicationName("bc_challenge_tests");
        QSettings().clear();   // isolated store: never touches the player's real PBs
    }
    void cleanupTestCase() { QSettings().clear(); }

    void ultraEndsAtExactly120SimSecondsExcludingCountdown() {
        QSettings().clear();
        GameSession s; KeyInput k; s.setKeys(&k);
        QSignalSpy fin(&s, &GameSession::finished);
        s.startUltra();
        QCOMPARE(s.goal(), int(GameSession::GoalUltra));
        QCOMPARE(s.mode(), int(GameSession::Solo));
        s.advanceFrames(kCountdown);
        QCOMPARE(s.frameCount(), 0);   // 3-2-1 does not eat challenge time
        // Spread pieces to alternating walls so the board cannot top out inside 120 s at level 1 gravity.
        bool left = true; k.keyPressed(Qt::Key_Left);
        connect(&s, &GameSession::pieceLocked, &s, [&] {
            if (left) { k.keyReleased(Qt::Key_Left); k.keyPressed(Qt::Key_Right); }
            else { k.keyReleased(Qt::Key_Right); k.keyPressed(Qt::Key_Left); }
            left = !left;
        });
        s.advanceFrames(GameSession::kUltraFrames - 1);
        QVERIFY2(s.running(), "board topped out before time-up; survival heuristic failed");
        QCOMPARE(fin.count(), 0);
        s.advanceFrames(1);
        QVERIFY(!s.running());
        QCOMPARE(fin.count(), 1);
        const QVariantMap r = s.resultStats();
        QCOMPARE(r.value("goal").toInt(), int(GameSession::GoalUltra));
        QCOMPARE(r.value("timeMs").toLongLong(), 120000LL);
        QCOMPARE(r.value("completed").toBool(), true);
        QCOMPARE(s.resultTitle(), QStringLiteral("時間到！"));
        QVERIFY(r.value("tips").toStringList().size() <= 2);
        // PB only stored if strictly better than previous (0); score 0 is not a record
        const qint64 score = r.value("score").toLongLong();
        QCOMPARE(GameSession::personalBests().value("ultraScore").toLongLong(), score);
    }

    void sprintTopOutIsFailureAndKeepsPb() {
        QSettings().clear();
        QSettings().setValue(QStringLiteral("pb/sprint40ms"), 55555);
        GameSession s; KeyInput k; s.setKeys(&k);
        s.startSprint();
        s.advanceFrames(kCountdown);
        const int used = runUntilFinished(s, k, 60 * kTicksPerSecond, true);
        QVERIFY2(!s.running(), qPrintable(QStringLiteral("still running after %1 frames").arg(used)));
        const QVariantMap r = s.resultStats();
        QCOMPARE(r.value("goal").toInt(), int(GameSession::GoalSprint));
        QCOMPARE(r.value("completed").toBool(), false);
        QVERIFY(r.value("lines").toInt() < GameSession::kSprintLines);
        QCOMPARE(r.value("newBest").toBool(), false);
        QCOMPARE(r.value("previousBest").toLongLong(), 55555LL);
        QCOMPARE(GameSession::personalBests().value("sprintMs").toLongLong(), 55555LL);
        QVERIFY(!s.won());
        QCOMPARE(s.resultTitle(), QStringLiteral("挑戰失敗"));
        // reported time is exact simulated time
        QCOMPARE(r.value("timeMs").toLongLong(), qint64(s.frameCount()) * 1000 / kTicksPerSecond);
    }

    void replayRestartsSameChallenge_data() {
        QTest::addColumn<int>("goal");
        QTest::newRow("sprint") << int(GameSession::GoalSprint);
        QTest::newRow("ultra") << int(GameSession::GoalUltra);
    }
    void replayRestartsSameChallenge() {
        QFETCH(int, goal);
        GameSession s; KeyInput k; s.setKeys(&k);
        goal == GameSession::GoalSprint ? s.startSprint() : s.startUltra();
        s.advanceFrames(kCountdown);
        runUntilFinished(s, k, 60 * kTicksPerSecond, true);
        QVERIFY(!s.running());
        k.clear();
        s.replay();
        QVERIFY(s.running());
        QCOMPARE(s.mode(), int(GameSession::Solo));
        QCOMPARE(s.goal(), goal);
        QCOMPARE(s.frameCount(), 0);
        QVERIFY(s.resultStats().isEmpty());
        QVERIFY(s.modeLabel() != QStringLiteral("單人"));
        s.quit();
        // free Solo afterwards clears the goal; replay then stays free Solo
        s.startSolo();
        QCOMPARE(s.goal(), int(GameSession::GoalNone));
        s.quit(); s.replay();
        QCOMPARE(s.goal(), int(GameSession::GoalNone));
        s.quit();
    }

    void pausedChallengeDoesNotConsumeTime() {
        GameSession s; KeyInput k; s.setKeys(&k);
        s.setCountdownEnabled(false);
        s.startUltra();
        s.togglePause();
        QVERIFY(s.paused());
        QTest::qWait(400);                       // real QTimer path while paused
        QCOMPARE(s.frameCount(), 0);
        s.togglePause();
        QVERIFY(!s.paused());
        QTRY_VERIFY_WITH_TIMEOUT(s.frameCount() > 0, 2000);
        s.togglePause();
        const int f = s.frameCount();
        QTest::qWait(300);
        QCOMPARE(s.frameCount(), f);             // no catch-up burst for the paused span either
        s.togglePause();
        QTest::qWait(50);
        QVERIFY(s.frameCount() - f < 30);        // resumed from where it stopped (not +18 frames of pause)
        s.quit();
    }

    void challengeIsLocalOnlyNoSettlement() {
        GameSession s; KeyInput k; s.setKeys(&k);   // no NetClient / P2PSession wired at all
        s.startSprint();
        s.advanceFrames(kCountdown);
        runUntilFinished(s, k, 60 * kTicksPerSecond, true);
        QVERIFY(!s.running());
        QVERIFY(s.settlement().isEmpty());          // nothing that could be submitted for online rewards
        QVERIFY(!s.itemsActive());
        QCOMPARE(s.suspiciousEvents(), 0);
    }
};

QTEST_GUILESS_MAIN(TstChallenge)
#include "tst_challenge.moc"
