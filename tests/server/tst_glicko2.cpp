// Glicko-2 against the published example (Glickman, "Example of the Glicko-2 system", 2013):
// player 1500/200/0.06, tau 0.5; wins vs 1400/30, loses vs 1550/100 and 1700/300
// => rating 1464.06, RD 151.52, volatility 0.05999.
#include "Glicko2.h"
#include <QtTest>

using namespace bcs;

class TstGlicko2 : public QObject {
    Q_OBJECT
private slots:
    void publishedExample() {
        const Glicko2Rating p{1500, 200, 0.06};
        const auto r = glicko2Update(p, {{1400, 30, 1}, {1550, 100, 0}, {1700, 300, 0}}, 0.5);
        QVERIFY2(std::fabs(r.rating - 1464.06) < 0.01, qPrintable(QString::number(r.rating, 'f', 4)));
        QVERIFY2(std::fabs(r.rd - 151.52) < 0.01, qPrintable(QString::number(r.rd, 'f', 4)));
        QVERIFY2(std::fabs(r.vol - 0.05999) < 0.00001, qPrintable(QString::number(r.vol, 'f', 6)));
    }
    void noGamesOnlyRdGrows() {
        const auto r = glicko2Update({1500, 200, 0.06}, {});
        QCOMPARE(r.rating, 1500.0);
        QVERIFY(std::fabs(r.rd - 200.2714) < 0.001);
        QCOMPARE(r.vol, 0.06);
        QCOMPARE(glicko2Update({1500, 350, 0.06}, {}).rd, 350.0);  // capped
    }
    void winRaisesLossLowers() {
        const Glicko2Rating p;
        QVERIFY(glicko2Update(p, {{1500, 350, 1}}).rating > 1500);
        QVERIFY(glicko2Update(p, {{1500, 350, 0}}).rating < 1500);
        QVERIFY(std::fabs(glicko2Update(p, {{1500, 350, 0.5}}).rating - 1500) < 1e-6);
    }
    void teamUsesEnemyAverage() {
        const Glicko2Rating p{1500, 100, 0.06};
        const auto a = glicko2TeamUpdate(p, {{1400, 100, 0.06}, {1600, 100, 0.06}}, 1);
        const auto b = glicko2Update(p, {{1500, 100, 1}});
        QVERIFY(std::fabs(a.rating - b.rating) < 1e-9);
        QVERIFY(std::fabs(a.rd - b.rd) < 1e-9);
    }
    void tiers() {
        QCOMPARE(rankTier(1100), QStringLiteral("Bronze"));
        QCOMPARE(rankTier(1500), QStringLiteral("Gold"));
        QCOMPARE(rankTier(2100), QStringLiteral("Master"));
    }
};

QTEST_APPLESS_MAIN(TstGlicko2)
#include "tst_glicko2.moc"
