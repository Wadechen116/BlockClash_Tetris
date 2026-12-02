#include <QtTest>
#include <QSignalSpy>
#include <QFile>
#include <QJsonDocument>
#include "GameSession.h"
#include "Feedback.h"
#include "KeyInput.h"
#include "NetClient.h"
#include "CatalogText.h"
#include <QJsonArray>
#include "P2PSession.h"
#include <blockclash/Protocol.h>
#include "P2PCrypto.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpSocket>
#include <QtEndian>
#include <QElapsedTimer>
using namespace blockclash;
namespace P = blockclash::proto;

class TstClient : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("BlockClashTest");
        QCoreApplication::setApplicationName("bc_client_tests");
        QSettings().clear();
    }
    void keyRebinding() {
        KeyInput k;
        QVERIFY(k.keyPressed(Qt::Key_Left)); QCOMPARE(k.mask(), int(InLeft));
        k.keyReleased(Qt::Key_Left); QCOMPARE(k.mask(), 0);
        QVERIFY(k.bind("hardDrop", 1, Qt::Key_Up));   // Up was rotateCW -> moved
        QVERIFY(k.keyPressed(Qt::Key_Up)); QCOMPARE(k.mask(), int(InHardDrop)); k.clear();
        QCOMPARE(k.bindingText("rotateCW", 0), QString("—"));
        QVERIFY(!k.bind("hold", 0, Qt::Key_Escape));   // reserved for pause
        KeyInput k2; QVERIFY(k2.keyPressed(Qt::Key_Up)); QCOMPARE(k2.mask(), int(InHardDrop));   // persisted
        k2.setDas(99); QCOMPARE(k2.das(), 30);
        k2.resetBindings(); KeyInput k3; QVERIFY(k3.keyPressed(Qt::Key_Up)); QCOMPARE(k3.mask(), int(InRotateCW));
        k3.touchPress(InHold); k3.touchPress(InHold); k3.touchRelease(InHold); QVERIFY(k3.mask() & InHold);
    }
    void urlPolicy() {
        QVERIFY(NetClient::urlAllowed("wss://example.com/ws", false));
        QVERIFY(!NetClient::urlAllowed("ws://example.com/ws", false));
        QVERIFY(NetClient::urlAllowed("ws://example.com/ws", true));
        QVERIFY(NetClient::urlAllowed("ws://127.0.0.1:7650/ws", false));
        QVERIFY(!NetClient::urlAllowed("http://example.com", true));
        QCOMPARE(NetClient::origin("WSS://Example.com/ws"), QString("wss://example.com:443"));
    }
    void netServerErrors() {
        NetClient n;
        QSignalSpy rej(&n, &NetClient::itemRejected), rep(&n, &NetClient::sessionReplaced), err(&n, &NetClient::errorOccurred);
        n.injectMessage(QStringLiteral("{\"t\":\"error\",\"code\":\"item_rejected\",\"msg\":\"cooldown\"}"));
        QCOMPARE(rej.count(), 1); QCOMPARE(rej.at(0).at(0).toString(), QString("cooldown"));
        QCOMPARE(err.count(), 0);   // not surfaced as a connection error
        n.injectMessage(QStringLiteral("{\"t\":\"error\",\"code\":\"session_replaced\",\"msg\":\"x\"}"));
        QCOMPARE(rep.count(), 1);
        QCOMPARE(NetClient::kPingIntervalMs, 15000);
    }
    void netSettlementFlow() {
        NetClient n;
        QSignalSpy ended(&n, &NetClient::matchEnded), settled(&n, &NetClient::matchSettled), lu(&n, &NetClient::loadoutUnavailable);
        n.injectMessage(QStringLiteral(R"({"t":"match_found","matchId":"m1","seed":"7","teamSize":1,"you":{"playerId":"a","team":0,"slot":0},"players":[{"playerId":"a","name":"A","team":0,"slot":0},{"playerId":"b","name":"B","team":1,"slot":0}]})"));
        n.injectMessage(QStringLiteral(R"({"t":"match_end","matchId":"m1","winnerTeam":0,"aborted":false,"frames":600,"settlement":"awaiting","results":[{"playerId":"a","team":0,"forfeited":false}]})"));
        QCOMPARE(ended.count(), 1);
        n.injectMessage(QStringLiteral(R"({"t":"match_settled","matchId":"other","results":[{"playerId":"a","coins":999,"mmrDelta":0}]})"));
        QCOMPARE(settled.count(), 0);   // not the match we await
        n.injectMessage(QStringLiteral(R"({"t":"match_settled","matchId":"m1","results":[{"playerId":"a","coins":25,"mmrDelta":0}]})"));
        QCOMPARE(settled.count(), 1);
        n.injectMessage(QStringLiteral(R"({"t":"match_settled","matchId":"m1","results":[{"playerId":"a","coins":25,"mmrDelta":0}]})"));
        QCOMPARE(settled.count(), 1);   // duplicate ignored
        n.injectMessage(QStringLiteral(R"({"t":"error","code":"loadout_unavailable","msg":"x","retryable":true})"));
        QCOMPARE(lu.count(), 1);
    }
    // shop item localization fallback (Codex msg 054): pure function, every rule
    void catalogTextFallback() {
        using namespace CatalogText;
        auto tbl = [](const char* json) { return sanitize(QJsonDocument::fromJson(QByteArray("[") + json + "]").array().at(0)); };
        const Table all = tbl(R"({"zh-TW":{"name":"霓光","description":"繁"},"zh-CN":{"name":"霓光简","description":"简"},
            "en":{"name":"Neon","description":"EN"},"th":{"name":"นีออน","description":"TH"},"vi":{"name":"Neon VI","description":"VI"},
            "ja":{"name":"ネオン","description":"JA"},"ko":{"name":"네온","description":"KO"},"ru":{"name":"Неон","description":"RU"}})");
        QCOMPARE(all.size(), 8);
        auto P = [](const Table& t, const char* ui) { const Entry e = pick(t, QString::fromUtf8(ui), "LEGACY", "legacy desc"); return e.name + "|" + e.description; };
        // exact
        QCOMPARE(P(all, "en"), QStringLiteral("Neon|EN")); QCOMPARE(P(all, "th"), QStringLiteral("นีออน|TH"));
        QCOMPARE(P(all, "zh_TW"), QStringLiteral("霓光|繁")); QCOMPARE(P(all, "zh-CN"), QStringLiteral("霓光简|简"));
        // language / script mapping
        for (const char* ui : {"zh-Hant", "zh-HK", "zh_HK", "zh-MO", "zh-Hant-HK", "ZH-hant-tw"}) QCOMPARE(P(all, ui), QStringLiteral("霓光|繁"));
        for (const char* ui : {"zh-Hans", "zh-SG", "zh_SG", "zh-Hans-HK", "zh-Hans-SG"}) QCOMPARE(P(all, ui), QStringLiteral("霓光简|简"));
        QCOMPARE(P(all, "ja-JP"), QStringLiteral("ネオン|JA")); QCOMPARE(P(all, "ja_JP"), QStringLiteral("ネオン|JA"));
        QCOMPARE(P(all, "ko-KR"), QStringLiteral("네온|KO")); QCOMPARE(P(all, "th-TH"), QStringLiteral("นีออน|TH"));
        QCOMPARE(P(all, "vi-VN"), QStringLiteral("Neon VI|VI")); QCOMPARE(P(all, "ru-RU"), QStringLiteral("Неон|RU"));
        QCOMPARE(P(all, "en_US"), QStringLiteral("Neon|EN"));
        // bare "zh" has no script: never guessed -> en
        QCOMPARE(P(all, "zh"), QStringLiteral("Neon|EN"));
        // no cross-script substitution: zh-CN UI without zh-CN goes to en, not zh-TW
        const Table noCn = tbl(R"({"zh-TW":{"name":"霓光","description":"繁"},"en":{"name":"Neon","description":"EN"}})");
        QCOMPARE(P(noCn, "zh-CN"), QStringLiteral("Neon|EN"));
        const Table noTw = tbl(R"({"zh-CN":{"name":"霓光简","description":"简"},"en":{"name":"Neon","description":"EN"}})");
        QCOMPARE(P(noTw, "zh-HK"), QStringLiteral("Neon|EN"));
        // en fallback, then zh-TW, then legacy
        QCOMPARE(P(noCn, "ru"), QStringLiteral("Neon|EN"));
        const Table twOnly = tbl(R"({"zh-TW":{"name":"霓光","description":"繁"}})");
        QCOMPARE(P(twOnly, "ja"), QStringLiteral("霓光|繁"));
        const Table cnOnly = tbl(R"({"zh-CN":{"name":"霓光简","description":"简"}})");
        QCOMPARE(P(cnOnly, "ja"), QStringLiteral("LEGACY|legacy desc"));   // zh-CN never substitutes for zh-TW
        QCOMPARE(P(Table(), "en"), QStringLiteral("LEGACY|legacy desc"));
        QCOMPARE(P(all, ""), QStringLiteral("Neon|EN"));
        // empty description is content (not a reason to fall back); missing/null description -> empty
        const Table emptyDesc = tbl(R"({"ja":{"name":"ネオン","description":""},"ko":{"name":"네온"},"th":{"name":"นีออน","description":null},"en":{"name":"Neon","description":"EN"}})");
        QCOMPARE(emptyDesc.size(), 4);
        QCOMPARE(P(emptyDesc, "ja"), QStringLiteral("ネオン|")); QCOMPARE(P(emptyDesc, "ko"), QStringLiteral("네온|")); QCOMPARE(P(emptyDesc, "th"), QStringLiteral("นีออน|"));
        // whole-entry fallback: an entry without a valid name is dropped whole (its description is not used)
        int dropped = 0;
        const Table partial = sanitize(QJsonDocument::fromJson(R"([{"ja":{"description":"JA only"},"ru":{"name":"","description":"RU"},
            "vi":{"name":5},"th":{"name":"T","description":7},"ko":"x","fr":{"name":"F"},"zh-tw":{"name":"lower"},"en":{"name":"Neon","description":"EN"}}])").array().at(0), &dropped);
        QCOMPARE(partial.size(), 1); QCOMPARE(dropped, 7);
        QCOMPARE(P(partial, "ja"), QStringLiteral("Neon|EN")); QCOMPARE(P(partial, "th"), QStringLiteral("Neon|EN"));
        // invalid container -> empty table -> legacy
        for (const char* bad : {R"("x")", "null", "[1]", "5"}) QVERIFY(tbl(bad).isEmpty());
        // length caps (code points) and control characters
        // backend bounds: name <= 96, description <= 4096 Unicode code points (not UTF-16 units)
        QCOMPARE(sanitize(QJsonObject{{"th", QJsonObject{{"name", QString(96, QChar(0x0E01))}}}}).size(), 1);
        QCOMPARE(sanitize(QJsonObject{{"th", QJsonObject{{"name", QString(97, QChar(0x0E01))}}}}).size(), 0);
        const QString sq = QString::fromUcs4(U"\U0001F7E6");   // supplementary plane: 2 UTF-16 units
        QString n96, d4096, d4097; for (int k = 0; k < 96; ++k) n96 += sq; for (int k = 0; k < 4096; ++k) d4096 += sq; d4097 = d4096 + sq;
        QCOMPARE(sanitize(QJsonObject{{"en", QJsonObject{{"name", n96}}}}).size(), 1);
        QJsonObject every, everyOver;
        for (const QString& tag : supportedTags()) {
            every.insert(tag, QJsonObject{{"name", tag}, {"description", d4096}});
            everyOver.insert(tag, QJsonObject{{"name", tag}, {"description", d4097}});
        }
        QCOMPARE(sanitize(every).size(), 8);
        int over = 0; QCOMPARE(sanitize(everyOver, &over).size(), 0); QCOMPARE(over, 8);
        // one over-long entry -> only that entry dropped, fallback used
        QJsonObject mixed = every; mixed.insert("ja", QJsonObject{{"name", "J"}, {"description", d4097}});
        const Table mixedT = sanitize(mixed);
        QCOMPARE(mixedT.size(), 7); QCOMPARE(pick(mixedT, "ja", "L", "l").name, QStringLiteral("en"));
        // unpaired surrogates rejected
        QCOMPARE(sanitize(QJsonObject{{"en", QJsonObject{{"name", QString(QChar(0xD83D)) + "x"}}}}).size(), 0);
        QCOMPARE(sanitize(QJsonObject{{"en", QJsonObject{{"name", "N"}, {"description", QString(QChar(0xDC00))}}}}).size(), 0);
        const Table cc = sanitize(QJsonObject{{"en", QJsonObject{{"name", QStringLiteral("Ne\u0007on\n")}, {"description", QStringLiteral("a b\tc")}}}});
        QCOMPARE(cc.value("en").name, QStringLiteral("Neon")); QCOMPARE(cc.value("en").description, QStringLiteral("abc"));
        QCOMPARE(sanitize(QJsonObject{{"en", QJsonObject{{"name", QStringLiteral("\n\u0001 ")}}}}).size(), 0);   // only control/space -> invalid
    }
    // size caps (Codex msg 055): shop_catalog alone may use up to 1 MiB; everything else stays at 256 KiB
    void shopCatalogSizeCaps() {
        namespace P = blockclash::proto;
        const QByteArray pad(300 * 1024, 'x');
        const auto msgWith = [](const char* type, const QByteArray& p) {
            return QJsonDocument(QJsonObject{{"t", QLatin1String(type)}, {"items", QJsonArray()}, {"code", "x"}, {"pad", QString::fromLatin1(p)}}).toJson(QJsonDocument::Compact);
        };
        QVERIFY(P::parse(msgWith("shop_catalog", pad)));
        QVERIFY(!P::parse(msgWith("error", pad)));
        QVERIFY(!P::parse(msgWith("profile", pad)));
        QVERIFY(!P::parse(msgWith("shop_catalog", QByteArray(P::kMaxShopCatalogBytes, 'x'))));
        // > 1 MiB catalog in the client: rejected cleanly, error raised, never stuck loading
        NetClient n;
        QSignalSpy err(&n, &NetClient::errorOccurred);
        n.injectMessage(QString::fromUtf8(msgWith("shop_catalog", QByteArray(P::kMaxShopCatalogBytes, 'x'))));
        QVERIFY(!n.catalogLoading());
        QCOMPARE(err.count(), 1); QCOMPARE(err.at(0).at(0).toString(), QStringLiteral("bad_catalog"));
        // a legal ~787 KiB 8-language catalog loads whole
        const QString sq = QString::fromUcs4(U"\U0001F7E6"); QString d; for (int k = 0; k < 4096; ++k) d += sq;
        QJsonObject loc; for (const QString& tag : CatalogText::supportedTags()) loc.insert(tag, QJsonObject{{"name", tag}, {"description", d}});
        QJsonArray items;
        for (int k = 0; k < 6; ++k)
            items.append(QJsonObject{{"sku", QStringLiteral("s%1").arg(k)}, {"name", "N"}, {"kind", "theme"}, {"price", 1}, {"currency", "coins"},
                                     {"stackable", false}, {"description", QString(1025, 'd')}, {"localized", loc}});
        const QByteArray big = QJsonDocument(QJsonObject{{"t", "shop_catalog"}, {"items", items}}).toJson(QJsonDocument::Compact);
        QVERIFY(big.size() > 256 * 1024 && big.size() < P::kMaxShopCatalogBytes);
        n.injectMessage(QString::fromUtf8(big));
        QCOMPARE(n.catalog().size(), 6);
        QCOMPARE(n.catalog().at(0).toMap().value("legacyDescription").toString().size(), 1025);   // > old 1024 limit: accepted
        // legacy base text over the backend bounds: that item is dropped (warning), the rest of the catalog loads
        const auto one = [](const char* sku, const QString& name, const QString& desc) {
            return QJsonObject{{"sku", QLatin1String(sku)}, {"name", name}, {"kind", "theme"}, {"price", 1}, {"currency", "coins"},
                               {"stackable", false}, {"description", desc}};
        };
        const auto cat = P::parseShopCatalog(QJsonObject{{"t", "shop_catalog"}, {"items", QJsonArray{
            one("ok", QString(96, QChar(0x0E01)), QString(4096, 'd')), one("longname", QString(97, 'n'), QString()),
            one("longdesc", "N", QString(4097, 'd')), one("ok2", "N", QString())}}});
        QVERIFY(cat); QCOMPARE(cat->size(), 2);
        QCOMPARE(cat->at(0).sku, QStringLiteral("ok")); QCOMPARE(cat->at(1).sku, QStringLiteral("ok2"));
    }
    // shop_catalog parse: items[].localized validated, invalid types ignored (catalog still loads), live relocalize
    void shopCatalogLocalized() {
        const QLocale saved;
        QLocale::setDefault(QLocale(QStringLiteral("ja_JP")));
        NetClient n;
        n.injectMessage(QStringLiteral(R"({"t":"shop_catalog","items":[
            {"sku":"neon","name":"霓光競技場","kind":"theme","currency":"coins","price":180,"stackable":false,"description":"繁中",
             "localized":{"en":{"name":"Neon Arena","description":"EN desc"},"ja":{"name":"ネオンアリーナ","description":""},"th":{"name":3}}},
            {"sku":"ocean","name":"深海脈衝","kind":"theme","currency":"coins","price":180,"stackable":false,"description":"海","localized":"bad"},
            {"sku":"sun","name":"落日","kind":"theme","currency":"coins","price":180,"stackable":false,"localized":{"zh-CN":{"name":"落日简"}}},
            {"sku":"plain","name":"P","kind":"skin","currency":"coins","price":1,"stackable":false}]})"));
        QCOMPARE(n.catalog().size(), 4);
        QCOMPARE(n.badMessages(), 2);   // dropped th entry + non-object localized (counted, not fatal)
        auto at = [&](int k) { return n.catalog().at(k).toMap(); };
        QCOMPARE(at(0).value("localizedName").toString(), QStringLiteral("ネオンアリーナ"));
        QCOMPARE(at(0).value("localizedDescription").toString(), QString());   // empty is content
        QCOMPARE(at(0).value("name").toString(), QStringLiteral("ネオンアリーナ"));
        QCOMPARE(at(0).value("legacyName").toString(), QStringLiteral("霓光競技場"));
        QCOMPARE(at(1).value("localizedName").toString(), QStringLiteral("深海脈衝"));     // invalid -> legacy
        QCOMPARE(at(2).value("localizedName").toString(), QStringLiteral("落日"));         // zh-CN never used for ja
        QCOMPARE(at(3).value("localizedName").toString(), QStringLiteral("P"));
        // UI language change -> immediate update (Lang sets QLocale default, then LanguageChange)
        QSignalSpy cs(&n, &NetClient::catalogChanged);
        QLocale::setDefault(QLocale(QStringLiteral("th_TH")));
        QEvent ev(QEvent::LanguageChange); QCoreApplication::sendEvent(qApp, &ev);
        QCOMPARE(cs.count(), 1);
        QCOMPARE(at(0).value("localizedName").toString(), QStringLiteral("Neon Arena"));   // th dropped -> en
        QCOMPARE(at(0).value("localizedDescription").toString(), QStringLiteral("EN desc"));
        QLocale::setDefault(QLocale(QStringLiteral("zh_CN")));
        QCoreApplication::sendEvent(qApp, &ev);
        QCOMPARE(at(2).value("localizedName").toString(), QStringLiteral("落日简"));
        QCOMPARE(at(0).value("localizedName").toString(), QStringLiteral("Neon Arena"));   // no zh-CN -> en, not zh-TW
        // currency name follows the UI language, never walletPolicy.displayName
        n.injectMessage(QStringLiteral(R"({"t":"shop_catalog","items":[{"sku":"plain","name":"P","kind":"skin","currency":"coins","price":1,"stackable":false}],"walletPolicy":{"currency":"coins","displayName":"Gold","initialGrant":500,"matchRewards":{"win":25,"other":10},"realMoneyEnabled":false,"offlineRewards":false}})"));
        QVERIFY(n.walletPolicyKnown());
        QCOMPARE(n.currencyName(), QStringLiteral("遊戲幣"));   // no translator in this test: source text
        QLocale::setDefault(saved);
    }
    void walletPolicyParsing() {
        const QString item = QStringLiteral(R"("items":[{"sku":"s1","name":"S","kind":"skin","currency":"coins","price":300,"stackable":false}])");
        const QString good = QStringLiteral(R"({"currency":"coins","displayName":"遊戲幣","initialGrant":500,"matchRewards":{"win":25,"other":10},"realMoneyEnabled":false,"offlineRewards":false})");
        NetClient n;
        QSignalSpy wp(&n, &NetClient::walletPolicyChanged);
        QVERIFY(!n.walletPolicyKnown());
        QCOMPARE(n.walletInfoText(), QStringLiteral("連線後取得遊戲幣資訊"));
        QCOMPARE(n.currencyName(), QStringLiteral("遊戲幣"));
        // missing (older backend): catalog still loads, policy unknown, not counted as bad
        n.injectMessage(QStringLiteral(R"({"t":"shop_catalog",%1})").arg(item));
        QCOMPARE(n.catalog().size(), 1); QVERIFY(!n.walletPolicyKnown()); QCOMPARE(n.badMessages(), 0);
        // valid
        n.injectMessage(QStringLiteral(R"({"t":"shop_catalog",%1,"walletPolicy":%2})").arg(item, good));
        QVERIFY(n.walletPolicyKnown()); QCOMPARE(wp.count(), 1);
        const QVariantMap w = n.walletPolicy();
        QCOMPARE(w.value("initialGrant").toLongLong(), 500LL);
        QCOMPARE(w.value("matchRewards").toMap().value("win").toLongLong(), 25LL);
        QCOMPARE(w.value("matchRewards").toMap().value("other").toLongLong(), 10LL);
        QCOMPARE(w.value("realMoneyEnabled").toBool(), false);
        QVERIFY(n.walletInfoText().contains("500")); QVERIFY(n.walletInfoText().contains("25"));
        QVERIFY(n.walletInfoText().contains(QStringLiteral("目前不開放儲值")));
        // malformed variants -> unknown
        const char* bad[] = {
            R"({"currency":"gems","displayName":"x","initialGrant":500,"matchRewards":{"win":25,"other":10},"realMoneyEnabled":false,"offlineRewards":false})",
            R"({"currency":"coins","displayName":"x","initialGrant":-1,"matchRewards":{"win":25,"other":10},"realMoneyEnabled":false,"offlineRewards":false})",
            R"({"currency":"coins","displayName":"x","initialGrant":500,"matchRewards":{"win":2.5,"other":10},"realMoneyEnabled":false,"offlineRewards":false})",
            R"({"currency":"coins","displayName":"x","initialGrant":500,"matchRewards":{"win":"25","other":10},"realMoneyEnabled":false,"offlineRewards":false})",
            R"({"currency":"coins","displayName":"x","initialGrant":500,"matchRewards":{"win":25,"other":10},"realMoneyEnabled":"no","offlineRewards":false})",
            R"({"currency":"coins","displayName":"x","initialGrant":500,"realMoneyEnabled":false,"offlineRewards":false})",
            R"({"currency":"coins","initialGrant":500,"matchRewards":{"win":25,"other":10},"realMoneyEnabled":false,"offlineRewards":false})",
            R"("coins")", "null"};
        for (const char* b : bad) {
            QVERIFY(NetClient::parseWalletPolicy(QJsonDocument::fromJson(QByteArray("[") + b + "]").array().at(0)).isEmpty());
            n.injectMessage(QStringLiteral(R"({"t":"shop_catalog",%1,"walletPolicy":%2})").arg(item, QString::fromUtf8(b)));
            QVERIFY2(!n.walletPolicyKnown(), b);
            QCOMPARE(n.catalog().size(), 1);   // items still usable
            n.injectMessage(QStringLiteral(R"({"t":"shop_catalog",%1,"walletPolicy":%2})").arg(item, good));
            QVERIFY(n.walletPolicyKnown());
        }
        n.disconnectFromServer();
        QVERIFY(!n.walletPolicyKnown());   // offline -> unknown
    }
    void profilePushReplacesCoins() {
        NetClient n;
        const QString prof = QStringLiteral(R"({"id":"a","name":"A","coins":%1,"gems":0,"mmr":1000,"inventory":[],"equipped":{}})");
        n.injectMessage(QStringLiteral(R"({"t":"welcome","playerId":"a","token":"T","profile":%1})").arg(prof.arg(500)));
        QCOMPARE(n.profile().value("coins").toLongLong(), 500LL);
        n.injectMessage(QStringLiteral(R"({"t":"match_found","matchId":"m1","seed":"7","teamSize":1,"you":{"playerId":"a","team":0,"slot":0},"players":[{"playerId":"a","name":"A","team":0,"slot":0},{"playerId":"b","name":"B","team":1,"slot":0}]})"));
        n.injectMessage(QStringLiteral(R"({"t":"match_end","matchId":"m1","winnerTeam":0,"aborted":false,"frames":600,"settlement":"awaiting","results":[{"playerId":"a","team":0,"forfeited":false}]})"));
        n.injectMessage(QStringLiteral(R"({"t":"match_settled","matchId":"m1","results":[{"playerId":"a","coins":25,"mmrDelta":0}]})"));
        QCOMPARE(n.profile().value("coins").toLongLong(), 500LL);   // delta is never summed locally
        n.injectMessage(QStringLiteral(R"({"t":"profile","reason":"match_settled","matchId":"m1","profile":%1})").arg(prof.arg(525)));
        QCOMPARE(n.profile().value("coins").toLongLong(), 525LL);
        n.injectMessage(QStringLiteral(R"({"t":"profile","reason":"match_settled","matchId":"m1","profile":%1})").arg(prof.arg(525)));
        QCOMPARE(n.profile().value("coins").toLongLong(), 525LL);   // duplicate push: still replace, no double-add
    }
    void insufficientFundsMessage() {
        QCOMPARE(NetClient::insufficientFundsMessage(300, 120, QStringLiteral("遊戲幣")), QStringLiteral("遊戲幣不足：需要 300，目前 120"));
        NetClient n;
        n.injectMessage(QStringLiteral(R"({"t":"welcome","playerId":"a","token":"T","profile":{"id":"a","name":"A","coins":120,"gems":0,"mmr":1000,"inventory":[],"equipped":{}}})"));
        n.injectMessage(QStringLiteral(R"({"t":"shop_catalog","items":[{"sku":"s1","name":"S","kind":"skin","currency":"coins","price":300,"stackable":false}]})"));
        QSignalSpy failed(&n, &NetClient::purchaseFailed);
        const QString pid = n.buy(QStringLiteral("s1"));
        QVERIFY(!pid.isEmpty());
        n.injectMessage(QStringLiteral(R"({"t":"error","code":"insufficient_funds","msg":"insufficient funds","rid":"%1"})").arg(pid));
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(1).toString(), QStringLiteral("遊戲幣不足：需要 300，目前 120"));
        QCOMPARE(n.pendingPurchases(), 0);
    }
    void netMalformed() {
        NetClient n;
        const char* junk[] = {"", "{", "[]", "{\"t\":1}", "{\"t\":\"snap\"}", "{\"t\":\"welcome\",\"playerId\":5}",
                              "{\"t\":\"match_found\",\"matchId\":\"m\",\"seed\":-1}", "{\"t\":\"unknown_type\"}", "null"};
        for (const char* j : junk) n.injectMessage(QString::fromUtf8(j));
        QCOMPARE(n.badMessages(), int(std::size(junk)));
        QVERIFY(!n.loggedIn());
    }
    void feedbackWav() {
        const QByteArray w = Feedback::synthesize("clear4");
        QVERIFY(w.startsWith("RIFF")); QVERIFY(w.size() > 44 + 1000);
        QCOMPARE(Feedback::synthesize("nope").size(), 44);
    }

    // Online: garbage for a past frame triggers rollback; result equals a straight re-simulation.
    void onlineRollbackMatchesReference() {
        NetClient net; GameSession gs; gs.setNet(&net);
        P::MatchFound mf; mf.matchId = "m1"; mf.seed = 777; mf.teamSize = 1; mf.youId = "me";
        mf.players = {{"me", "Me", 0, 0}, {"op", "Op", 1, 0}};
        net.injectMessage(QString::fromUtf8(P::toBytes(P::matchFound(mf))));
        QCOMPARE(gs.mode(), int(GameSession::Online));
        gs.advanceFrames(150);
        net.injectMessage(QString::fromUtf8(P::toBytes(P::garbage("m1", "op", "me", 3, 100, 0xABCDu))));
        QCOMPARE(gs.rollbacks(), 1);
        QVERIFY(!gs.authoritative());
        gs.advanceFrames(50);
        Game ref(777);
        for (int f = 0; f < 200; ++f) { ref.step(0); if (f + 1 == 100) ref.receiveGarbage(3, 0xABCDu); }
        P::Snap sn; sn.matchId = "m1"; sn.frame = 200;
        P::SnapPlayer sp; sp.playerId = "me";
        sp.board = QByteArray(reinterpret_cast<const char*>(ref.board().data()), kCols * kRows);
        sn.players = {sp};
        net.injectMessage(QString::fromUtf8(P::toBytes(P::snap(sn))));
        QVERIFY2(!gs.authoritative(), "predicted board must equal reference after rollback");
        QCOMPARE(gs.mismatches(), 0);
        // a diverging snap switches to authoritative-render mode
        sn.frame = 200; sp.board[0] = 8; sn.players = {sp};
        net.injectMessage(QString::fromUtf8(P::toBytes(P::snap(sn))));
        QVERIFY(gs.authoritative());
        // garbage too old for the rollback window also forces authoritative mode
        GameSession gs2; NetClient net2; gs2.setNet(&net2);
        net2.injectMessage(QString::fromUtf8(P::toBytes(P::matchFound(mf))));
        gs2.advanceFrames(GameSession::kRollbackFrames + 60);
        net2.injectMessage(QString::fromUtf8(P::toBytes(P::garbage("m1", "op", "me", 1, 10, 1))));
        QVERIFY(gs2.authoritative());
        gs.quit(); gs2.quit();
    }

    // ---------- crypto primitives ----------
    // I-19: server-announced effects on MY field are applied to the local prediction at the effect frame (before
    // that frame's step, as MatchSim does), with rollback when already simulated; the predicted state must equal
    // a reference core game that received the same effects at the same frames.
    void onlineEffectPrediction() {
        NetClient net; GameSession gs; gs.setNet(&net);
        P::MatchFound mf; mf.matchId = "m1"; mf.seed = 777; mf.teamSize = 1; mf.youId = "me";
        mf.players = {{"me", "Me", 0, 0}, {"op", "Op", 1, 0}};
        net.injectMessage(QString::fromUtf8(P::toBytes(P::matchFound(mf))));
        auto eff = [&](const char* kind, qint64 f, int dur, bool rejected = false) {
            P::EffectMsg e{"m1", kind, "op", "me", f, dur}; e.rejected = rejected;
            net.injectMessage(QString::fromUtf8(P::toBytes(P::effect(e))));
        };
        const ItemRules core = ItemRules::defaults();
        auto mk = [&](EffectKind k, qint64 f) {
            for (const auto& d : core.items) if (d.kind == k) { Effect x; x.kind = k; x.itemId = d.id; x.startFrame = uint64_t(f); x.durationFrames = d.durationFrames; x.magnitude = d.magnitude; x.stack = d.stack; return x; }
            return Effect{};
        };
        gs.advanceFrames(1000);
        eff("gravity_up", 900, 300);                 // past (inside the rollback window) -> rollback + replay
        QCOMPARE(gs.rollbacks(), 1); QVERIFY(!gs.authoritative()); QCOMPARE(gs.predictedEffects(), 1);
        eff("hold_lock", 1010, 300);                 // future -> applied when the count reaches 1010
        QCOMPARE(gs.rollbacks(), 1);
        eff("gravity_down", 1000, 300);              // exactly the next frame -> no rollback
        QCOMPARE(gs.rollbacks(), 1);
        eff("gravity_up", 1005, 300, true);          // rejected by the server core -> nothing to apply
        QCOMPARE(gs.predictedEffects(), 3);
        gs.advanceFrames(500);
        Game ref(777), noFx(777);
        bool holdLockedAt1100 = false;
        for (int f = 0; f < 1500; ++f) {
            if (f == 900) ref.applyEffect(mk(EffectKind::GravityUp, 900));
            if (f == 1000) ref.applyEffect(mk(EffectKind::GravityDown, 1000));
            if (f == 1010) ref.applyEffect(mk(EffectKind::HoldLock, 1010));
            if (f == 1100) holdLockedAt1100 = ref.holdLocked() && !noFx.holdLocked();
            ref.step(0); noFx.step(0);
        }
        QCOMPARE(gs.frameCount(), 1500);
        QCOMPARE(gs.stateBytesForTest(0), QByteArray(reinterpret_cast<const char*>(ref.stateBytes().data()), qsizetype(ref.stateBytes().size())));
        // the effects really changed the simulation (gravity counters / effect table), or this test proves nothing
        QVERIFY(ref.stateBytes() != noFx.stateBytes());
        QVERIFY(holdLockedAt1100);
        P::Snap sn; sn.matchId = "m1"; sn.frame = 1500;
        P::SnapPlayer sp; sp.playerId = "me";
        sp.board = QByteArray(reinterpret_cast<const char*>(ref.board().data()), kCols * kRows);
        sn.players = {sp};
        net.injectMessage(QString::fromUtf8(P::toBytes(P::snap(sn))));
        QVERIFY(!gs.authoritative()); QCOMPARE(gs.mismatches(), 0);
        // visual-only kinds never force authoritative mode; unpredictable ones do
        eff("board_shake", 1600, 999);               // duration disagrees with core -> not applied, but visual only
        QVERIFY(!gs.authoritative());
        eff("instant_garbage", 1500, 0);             // hole seed needs server player indices -> authoritative
        QVERIFY(gs.authoritative());
        // duration mismatch on a simulation-affecting kind -> authoritative
        GameSession gs2; NetClient net2; gs2.setNet(&net2);
        net2.injectMessage(QString::fromUtf8(P::toBytes(P::matchFound(mf))));
        gs2.advanceFrames(100);
        P::EffectMsg bad{"m1", "gravity_up", "op", "me", 90, 299};
        net2.injectMessage(QString::fromUtf8(P::toBytes(P::effect(bad))));
        QVERIFY(gs2.authoritative());
        // older than the rollback window -> authoritative
        GameSession gs3; NetClient net3; gs3.setNet(&net3);
        net3.injectMessage(QString::fromUtf8(P::toBytes(P::matchFound(mf))));
        gs3.advanceFrames(GameSession::kRollbackFrames + 60);
        P::EffectMsg old{"m1", "gravity_up", "op", "me", 10, 300};
        net3.injectMessage(QString::fromUtf8(P::toBytes(P::effect(old))));
        QVERIFY(gs3.authoritative());
        gs.quit(); gs2.quit(); gs3.quit();
    }
    void channelRejectsReplayAndTamper() {
        bcp2p::SecureChannel a, b;
        QVERIFY(a.derive(b.kxPublic(), true)); QVERIFY(b.derive(a.kxPublic(), false));
        const QByteArray f1 = a.seal("hello"), f2 = a.seal("world");
        bcp2p::SecureChannel::OpenError e;
        QCOMPARE(*b.open(f1, &e), QByteArray("hello"));
        QVERIFY(!b.open(f1, &e)); QCOMPARE(e, bcp2p::SecureChannel::OpenError::Replay);       // replayed packet
        QByteArray flipped = f2; flipped[12] = char(flipped[12] ^ 0x01);
        QVERIFY(!b.open(flipped, &e)); QCOMPARE(e, bcp2p::SecureChannel::OpenError::Auth);     // bit-flipped ciphertext
        QByteArray ctrFlip = f2; ctrFlip[7] = char(ctrFlip[7] ^ 0x02);
        QVERIFY(!b.open(ctrFlip, &e));                                                          // tampered counter
        QCOMPARE(*b.open(f2, &e), QByteArray("world"));                                         // original still opens in order
        // a third party with its own keys cannot forge
        bcp2p::SecureChannel m; QVERIFY(m.derive(b.kxPublic(), true));
        QVERIFY(!b.open(m.seal("evil"), &e));
        // reverse direction works independently
        QCOMPARE(*a.open(b.seal("pong"), &e), QByteArray("pong"));
    }
    // Test issuer = the PUBLIC RFC 8032 key from backend/test-vectors (never a shipped default).
    static QByteArray rfcSeed() { return QByteArray::fromHex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"); }
    static bcp2p::Keyring testKeyring() {
        return {{"test-rfc8032-1", QByteArray::fromHex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")}};
    }
    static QJsonObject makeTicket(const QString& me, const QString& peer, const QByteArray& spk, qint64 now,
                                  const QString& match = "pm1", quint64 seed = 4242, qint64 ttl = 600) {
        QJsonObject t{{"v", 1}, {"kid", "test-rfc8032-1"}, {"ticketId", "tk-" + me}, {"matchId", match}, {"seed", QString::number(seed)},
                      {"playerId", me}, {"peerPlayerId", peer}, {"rulesVersion", "bc-rules-1"},
                      {"sessionPubKey", QString::fromLatin1(bcp2p::b64u(spk))},
                      {"issuedAt", double(now - 10)}, {"expiresAt", double(now - 10 + ttl)},
                      {"items", QJsonArray{QJsonObject{{"slot", 0}, {"sku", "item_slow"}, {"uses", 2}},
                                           QJsonObject{{"slot", 1}, {"sku", "item_haste"}, {"uses", 2}}}}};
        return bcp2p::signTicketForTest(t, rfcSeed());
    }
    static void prep(P2PSession& s, const QString& me, const QString& peer) {
        s.setTicketVerifier(bcp2p::TicketVerifier(testKeyring()));
        s.setLocalPlayerId(me); s.setExpectedPeerId(peer);
    }
    static QJsonObject loadFixture() {
        QFile f(QStringLiteral(BC_TEST_VECTORS_DIR "/p2p-ticket-v1.json"));
        if (!f.open(QIODevice::ReadOnly)) return {};
        return QJsonDocument::fromJson(f.readAll()).object();
    }
    // backend/test-vectors/p2p-ticket-v1.json must be reproduced byte-for-byte and verify with libsodium
    void ticketFixtureInterop() {
        const QJsonObject fx = loadFixture();
        QVERIFY2(!fx.isEmpty(), "fixture missing");
        const QJsonObject uns = fx.value("unsigned").toObject();
        const auto canon = bcp2p::canonicalJson(uns);
        QVERIFY(canon);
        QCOMPARE(QString::fromUtf8(*canon), fx.value("canonicalUnsignedUtf8").toString());
        const auto sb = bcp2p::TicketVerifier::signingBytes(fx.value("signed").toObject());
        QVERIFY(sb);
        QCOMPARE(sb->toHex(), fx.value("signingBytesHex").toString().toLatin1());
        QCOMPARE(sb->size(), 468);
        QCOMPARE(bcp2p::sha256(*sb).toHex(), QByteArray("930436609dc974da76e23bb7e7d5cf46d0b2b4724cce994c8165d977d68f2155"));
        const auto sig = bcp2p::unb64u(fx.value("signatureBase64url").toString(), 64);
        const auto pk = bcp2p::unb64u(fx.value("publicKeyRawBase64url").toString(), 32);
        QVERIFY(sig && pk);
        QVERIFY(bcp2p::SessionIdentity::verify(*pk, *sb, *sig));   // crypto_sign_verify_detached
        // our signer reproduces the fixture signature (Ed25519 is deterministic)
        QCOMPARE(bcp2p::signTicketForTest(uns, rfcSeed()).value("sig").toString(), fx.value("signatureBase64url").toString());
        // full verify with the expected context
        bcp2p::TicketVerifier v({{"test-rfc8032-1", *pk}});
        bcp2p::TicketVerifier::Expect e;
        e.matchId = "p2p-vector-001"; e.seed = 18446744073709551615ULL; e.rulesVersion = "bc-rules-1";
        e.playerId = "11111111-1111-4111-8111-111111111111"; e.peerPlayerId = "22222222-2222-4222-8222-222222222222";
        e.sessionPubKey = *bcp2p::unb64u(uns.value("sessionPubKey").toString(), 32); e.nowSecs = 1735689600;
        const QJsonObject signedT = fx.value("signed").toObject();
        QCOMPARE(v.verify(signedT, e), bcp2p::TicketError::Ok);
        auto x = e; x.nowSecs = 1735689900; QCOMPARE(v.verify(signedT, x), bcp2p::TicketError::Expired);     // expiresAt exclusive
        x = e; x.nowSecs = 1735689599; QCOMPARE(v.verify(signedT, x), bcp2p::TicketError::NotYetValid);
        x = e; x.rulesVersion = "bc-rules-2"; QCOMPARE(v.verify(signedT, x), bcp2p::TicketError::WrongRules);
        x = e; x.seed = 1; QCOMPARE(v.verify(signedT, x), bcp2p::TicketError::WrongSeed);
        QCOMPARE(bcp2p::TicketVerifier().verify(signedT, e), bcp2p::TicketError::UnknownKey);   // no default issuer key
        QJsonObject reordered = signedT; const QJsonArray it0 = reordered["items"].toArray(); reordered["items"] = QJsonArray{it0.at(1), it0.at(0)};
        QCOMPARE(v.verify(reordered, e), bcp2p::TicketError::BadSignature);   // array order is signed
        QJsonObject extra = signedT; extra["alg"] = "none"; QCOMPARE(v.verify(extra, e), bcp2p::TicketError::Malformed);
        QJsonObject padded = signedT; padded["sig"] = signedT["sig"].toString() + "=="; QCOMPARE(v.verify(padded, e), bcp2p::TicketError::Malformed);
        QJsonObject numSeed = signedT; numSeed["seed"] = 5; QCOMPARE(v.verify(numSeed, e), bcp2p::TicketError::Malformed);
        QJsonObject kid2 = signedT; kid2["kid"] = "other"; QCOMPARE(v.verify(kid2, e), bcp2p::TicketError::UnknownKey);
    }
    void canonicalJsonRules() {
        QCOMPARE(*bcp2p::canonicalJson(QJsonObject{{"b", 1}, {"a", QJsonArray{"x\n\u0001/", true, QJsonValue()}}}),
                 QByteArray("{\"a\":[\"x\\n\\u0001/\",true,null],\"b\":1}"));
        QCOMPARE(*bcp2p::canonicalJson(QJsonValue(QStringLiteral("é "))), QByteArray("\"\xc3\xa9\xe2\x80\xa8\""));
        QVERIFY(!bcp2p::canonicalJson(QJsonValue(1.5)));
        QVERIFY(!bcp2p::canonicalJson(QJsonValue(9007199254740992.0)));
        QVERIFY(!bcp2p::canonicalJson(QJsonValue(QStringLiteral("é"))));   // not NFC
        QVERIFY(bcp2p::jsonHasDuplicateKeys("{\"a\":1,\"b\":{\"c\":1},\"a\":2}"));
        QVERIFY(bcp2p::jsonHasDuplicateKeys("{\"x\":{\"k\":1,\"k\":1}}"));
        QVERIFY(!bcp2p::jsonHasDuplicateKeys("{\"a\":{\"a\":1},\"b\":[{\"a\":1},{\"a\":2}]}"));
    }
    void ticketVerification() {
        bcp2p::SessionIdentity id;
        const qint64 now = 1800000000;
        const QJsonObject t = makeTicket("bob", "amy", id.publicKey(), now);
        bcp2p::TicketVerifier v(testKeyring());
        bcp2p::TicketVerifier::Expect e; e.matchId = "pm1"; e.seed = 4242; e.rulesVersion = "bc-rules-1";
        e.playerId = "bob"; e.peerPlayerId = "amy"; e.sessionPubKey = id.publicKey(); e.nowSecs = now;
        QCOMPARE(v.verify(t, e), bcp2p::TicketError::Ok);
        QJsonObject tampered = t; tampered["items"] = QJsonArray{QJsonObject{{"slot", 0}, {"sku", "item_slow"}, {"uses", 99}}};
        QCOMPARE(v.verify(tampered, e), bcp2p::TicketError::BadSignature);                         // tampered ticket
        auto e2 = e; e2.peerPlayerId = "carol"; QCOMPARE(v.verify(t, e2), bcp2p::TicketError::WrongPeer);
        auto e3 = e; e3.nowSecs = now + 100000; QCOMPARE(v.verify(t, e3), bcp2p::TicketError::Expired);
        auto e4 = e; e4.matchId = "other"; QCOMPARE(v.verify(t, e4), bcp2p::TicketError::WrongMatch);
        bcp2p::SessionIdentity other;
        auto e5 = e; e5.sessionPubKey = other.publicKey(); QCOMPARE(v.verify(t, e5), bcp2p::TicketError::SessionKeyMismatch);
        QJsonObject unsignedT = t; unsignedT.remove("sig");
        QCOMPARE(v.verify(bcp2p::signTicketForTest(unsignedT, QByteArray(32, 'z')), e), bcp2p::TicketError::BadSignature);
        QJsonObject noSig = t; noSig.remove("sig"); QCOMPARE(v.verify(noSig, e), bcp2p::TicketError::Malformed);
        QVERIFY(!bcp2p::TicketVerifier::parse(makeTicket("bob", "amy", id.publicKey(), now, "pm1", 4242, 901)));   // lifetime > 900 s
        QVERIFY(bcp2p::TicketVerifier::builtinKeyring().isEmpty());   // nothing trusted by default
    }

    // ---------- P2P over real loopback TCP (encrypted, authenticated) ----------
    void p2pLoopback() {
        P2PSession host, join; KeyInput hk, jk; GameSession hg, jg; hg.setCountdownEnabled(false); jg.setCountdownEnabled(false);
        hg.setKeys(&hk); jg.setKeys(&jk); hg.setP2p(&host); jg.setP2p(&join);
        hk.setDas(6); jk.setDas(12);   // different timings exchanged in hello
        QSignalSpy desyncH(&host, &P2PSession::desync), desyncJ(&join, &P2PSession::desync);
        QVERIFY(host.host(0));
        join.join("127.0.0.1", host.listenPort());
        QTRY_COMPARE_WITH_TIMEOUT(hg.mode(), int(GameSession::P2P), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(jg.mode(), int(GameSession::P2P), 5000);
        QVERIFY(!host.itemsEnabled()); QVERIFY(!join.itemsEnabled());   // no tickets -> items off
        hk.touchPress(InLeft); jk.touchPress(InRight | InSoftDrop);
        QTest::qWait(1500);
        hk.touchRelease(InLeft); hk.touchPress(InHardDrop);
        QTest::qWait(1500);
        QCOMPARE(desyncH.count(), 0); QCOMPARE(desyncJ.count(), 0);
        QVERIFY(host.state() == P2PSession::Running || host.state() == P2PSession::Ended);
        QVERIFY(hg.elapsedSeconds() >= 1);
        // the wire is encrypted: the last frame we sent contains no JSON
        QVERIFY(!host.lastSentFrameForTest().contains("p2p_"));
        // garbage injected into the stream (not sealed by the peer) -> rejected as tampering
        join.injectFrame(P::frameRaw(QByteArray(40, 'x')));
        QCOMPARE(join.state(), int(P2PSession::Error));
        hg.quit(); jg.quit();
    }
    // I-22: every field of the direct-connection handshake exactly as docs/PROTOCOL.md "P2P 直連擴充欄位" states,
    // driven against a real host P2PSession by a hand-written peer (no client code on the peer side).
    void p2pWireExtensionFields() {
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        P2PSession host; prep(host, "amy", "bob"); host.setLocalTiming(7, 1);
        const QJsonObject amyTicket = makeTicket("amy", "bob", host.sessionPublicKey(), now);
        QVERIFY(host.setOwnTicket(amyTicket, now));
        QVERIFY(host.host(0));
        QTcpSocket sock; sock.connectToHost("127.0.0.1", host.listenPort()); QVERIFY(sock.waitForConnected(3000));
        P::RawFrameReader rd;
        auto nextFrame = [&]() -> QByteArray {
            QElapsedTimer t; t.start();
            while (t.elapsed() < 3000) {
                if (auto f = rd.next()) return *f;
                QTest::qWait(10); rd.append(sock.readAll());
            }
            return {};
        };
        // 1) host hello: plaintext, exact key set, kx/spk canonical base64url (32 bytes), ticket = signed object
        const QByteArray hostHello = nextFrame(); QVERIFY(!hostHello.isEmpty());
        QVERIFY(!bcp2p::jsonHasDuplicateKeys(hostHello));
        const QJsonObject hh = QJsonDocument::fromJson(hostHello).object();
        QStringList keys = hh.keys(); keys.sort();
        QCOMPARE(keys, QStringList({"arr", "das", "kx", "name", "seed", "spk", "t", "ticket", "version"}));
        QCOMPARE(hh.value("t").toString(), QString("p2p_hello"));
        QCOMPARE(hh.value("version").toInt(), P::kVersion);
        QVERIFY(hh.value("seed").isString()); QCOMPARE(hh.value("seed").toString(), QString("4242"));
        QCOMPARE(hh.value("das").toInt(), 7); QCOMPARE(hh.value("arr").toInt(), 1);
        const auto hostKx = bcp2p::unb64u(hh.value("kx").toString(), 32); QVERIFY(hostKx);
        QCOMPARE(*bcp2p::unb64u(hh.value("spk").toString(), 32), host.sessionPublicKey());
        QCOMPARE(hh.value("ticket").toObject(), amyTicket);
        const auto ph = P::parseP2pHello(hh); QVERIFY(ph); QCOMPARE(*ph->seed, quint64(4242)); QCOMPARE(*ph->das, 7);
        // 2) our hello (guest): no seed, own kx/spk/ticket
        bcp2p::SessionIdentity me; bcp2p::SecureChannel ch;
        QJsonObject gh = P::p2pHelloJoin("bob", 10, 2);
        gh.insert("kx", QString::fromLatin1(bcp2p::b64u(ch.kxPublic())));
        gh.insert("spk", QString::fromLatin1(bcp2p::b64u(me.publicKey())));
        gh.insert("ticket", makeTicket("bob", "amy", me.publicKey(), now));
        const QByteArray guestHello = P::toBytes(gh);
        sock.write(P::frameRaw(guestHello));
        QVERIFY(ch.derive(*hostKx, false));   // guest = client role of crypto_kx
        // 3) host p2p_auth: sealed {t, sig}; sig = standard base64 (with padding) Ed25519 over label || hostHello || guestHello
        const QByteArray sealedAuth = nextFrame(); QVERIFY(!sealedAuth.isEmpty());
        QCOMPARE(qFromBigEndian<quint64>(reinterpret_cast<const uchar*>(sealedAuth.constData())), quint64(0));   // tx counter 0
        bcp2p::SecureChannel::OpenError oe;
        const auto authPt = ch.open(sealedAuth, &oe); QVERIFY(authPt);
        const QJsonObject auth = QJsonDocument::fromJson(*authPt).object();
        QStringList ak = auth.keys(); ak.sort(); QCOMPARE(ak, QStringList({"sig", "t"}));
        QCOMPARE(auth.value("t").toString(), QString("p2p_auth"));
        const QString sigStr = auth.value("sig").toString();
        QCOMPARE(sigStr.size(), 88); QVERIFY(sigStr.endsWith("=="));
        const QByteArray transcript = QByteArray("BlockClash-P2P-v1") + hostHello + guestHello;
        QVERIFY(bcp2p::SessionIdentity::verify(host.sessionPublicKey(), transcript, *bcp2p::unb64(sigStr, 64)));
        // 4) our p2p_auth -> host Running with items enabled; then a sealed p2p_input carrying an item use
        QJsonObject myAuth{{"t", "p2p_auth"}, {"sig", QString::fromLatin1(me.sign(transcript).toBase64())}};
        sock.write(P::frameRaw(ch.seal(P::toBytes(myAuth))));
        QTRY_COMPARE_WITH_TIMEOUT(host.state(), int(P2PSession::Running), 3000);
        QVERIFY(host.itemsEnabled());
        QCOMPARE(host.peerDas(), 10); QCOMPARE(host.peerArr(), 2);
        const QJsonObject in = P::p2pInput(P2PSession::kInputDelay, InHardDrop, P::P2pItem{1, "enemy"});
        QCOMPARE(in.value("item").toObject(), QJsonObject({{"slot", 1}, {"target", "enemy"}}));
        sock.write(P::frameRaw(ch.seal(P::toBytes(in))));
        QTRY_VERIFY_WITH_TIMEOUT(host.hasRemoteInput(P2PSession::kInputDelay), 3000);
        const auto rec = host.takeRemoteInput(P2PSession::kInputDelay);
        QCOMPARE(rec.keys, quint16(InHardDrop)); QVERIFY(rec.item); QCOMPARE(rec.item->slot, 1); QCOMPARE(rec.item->target, QString("enemy"));
        host.close();
    }
    // I-28: combo pitch ladder + danger loop state
    void comboSoundLadder() {
        QCOMPARE(GameSession::comboSoundId(1), QString("sfx.combo1"));
        QCOMPARE(GameSession::comboSoundId(5), QString("sfx.combo5"));
        QCOMPARE(GameSession::comboSoundId(8), QString("sfx.combo8"));
        QCOMPARE(GameSession::comboSoundId(20), QString("sfx.combo8"));   // clamped to the ladder top
        QCOMPARE(GameSession::comboSoundId(0), QString("sfx.combo1"));
        // a real game: every combo clear emits exactly the ladder id for its combo count
        GameSession g; g.setCountdownEnabled(false); g.debugSetup(777, false); g.setAutoPilot(true);
        QList<int> combos; QStringList comboSounds;
        connect(&g, &GameSession::cleared, this, [&](int, const QVariantList&, bool, bool, bool, bool, int c) { if (c >= 1) combos << c; });
        connect(&g, &GameSession::sound, this, [&](const QString& n) { if (n.startsWith("sfx.combo")) comboSounds << n; });
        g.startSolo();
        for (int i = 0; i < 40 && g.running() && combos.size() < 6; ++i) g.advanceFrames(600);
        QVERIFY2(combos.size() >= 2, qPrintable(QString::number(combos.size())));
        QCOMPARE(comboSounds.size(), combos.size());
        for (int i = 0; i < combos.size(); ++i) QCOMPARE(comboSounds.at(i), GameSession::comboSoundId(combos.at(i)));
        QVERIFY(!comboSounds.contains("sfx.combo"));
        g.quit();
    }
    void dangerLoopFollowsStackPauseAndEnd() {
        KeyInput k; GameSession g; g.setCountdownEnabled(false); g.setKeys(&k); g.debugSetup(4242, false);
        QSignalSpy spy(&g, &GameSession::dangerLoopChanged);
        g.startSolo();
        QVERIFY(!g.dangerLoop());
        int guard = 0;
        while (g.running() && !g.dangerLoop() && guard++ < 400) {
            k.touchPress(InHardDrop); g.advanceFrames(1); k.touchRelease(InHardDrop); g.advanceFrames(2);
        }
        QVERIFY2(g.dangerLoop(), "stacking in the middle must reach the danger zone before topping out");
        QVERIFY(g.running()); QVERIFY(g.me()->danger());
        QCOMPARE(spy.count(), 1);
        g.togglePause(); QVERIFY(!g.dangerLoop());   // pause stops it
        g.togglePause(); QVERIFY(g.dangerLoop());    // resume restarts it (still high)
        QCOMPARE(spy.count(), 3);
        g.quit(); QVERIFY(!g.dangerLoop());          // quit / game end stops it
        QCOMPARE(spy.count(), 4);
        // online authoritative rendering: a snap that lowers my stack below the danger rows stops the loop
        NetClient net; GameSession on; on.setNet(&net);
        P::MatchFound mf; mf.matchId = "m9"; mf.seed = 1; mf.teamSize = 1; mf.youId = "me";
        mf.players = {{"me", "Me", 0, 0}, {"op", "Op", 1, 0}};
        net.injectMessage(QString::fromUtf8(P::toBytes(P::matchFound(mf))));
        QVERIFY(on.running()); on.advanceFrames(40);
        auto snapRows = [&](int rows, qint64 frame) {
            P::Snap sn; sn.matchId = "m9"; sn.frame = frame;
            P::SnapPlayer sp; sp.playerId = "me"; sp.alive = true;
            sp.board = QByteArray(kCols * kRows, 0);
            for (int y = 0; y < rows; ++y) for (int x = 1; x < kCols; ++x) sp.board[y * kCols + x] = 8;
            sn.players = {sp};
            net.injectMessage(QString::fromUtf8(P::toBytes(P::snap(sn))));
        };
        snapRows(PlayerView::kDangerRows, 10);   // differs from the prediction -> authoritative, field drawn from snaps
        QVERIFY(on.authoritative()); QVERIFY(on.dangerLoop());
        snapRows(PlayerView::kDangerRows - 1, 20); QVERIFY(!on.dangerLoop());   // dropped below
        snapRows(PlayerView::kDangerRows + 2, 30); QVERIFY(on.dangerLoop());
        on.quit(); QVERIFY(!on.dangerLoop());
    }
    void p2pReplayedPacketRejected() {
        P2PSession host, join; GameSession hg, jg; hg.setCountdownEnabled(false); jg.setCountdownEnabled(false); hg.setP2p(&host); jg.setP2p(&join);
        QVERIFY(host.host(0)); join.join("127.0.0.1", host.listenPort());
        QTRY_VERIFY2_WITH_TIMEOUT(join.state() == int(P2PSession::Running), qPrintable(join.statusText() + " / " + host.statusText()), 5000);
        QTest::qWait(300);
        const QByteArray replay = host.lastSentFrameForTest();   // already delivered to join
        QVERIFY(!replay.isEmpty());
        QTest::qWait(300);   // make sure the original copy has been delivered first
        join.injectFrame(replay);
        QCOMPARE(join.state(), int(P2PSession::Error));
        hg.quit(); jg.quit();
    }
    void p2pHandshakeTimeout() {
        P2PSession host; QVERIFY(host.host(0));
        QTcpSocket silent; silent.connectToHost("127.0.0.1", host.listenPort());
        QVERIFY(silent.waitForConnected(3000));
        QTRY_COMPARE_WITH_TIMEOUT(host.state(), int(P2PSession::Error), P2PSession::kHandshakeTimeoutMs + 3000);
    }
    void p2pWithTicketsAndItems() {
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        P2PSession host, join; KeyInput hk, jk; GameSession hg, jg; hg.setCountdownEnabled(false); jg.setCountdownEnabled(false);
        hg.setKeys(&hk); jg.setKeys(&jk); hg.setP2p(&host); jg.setP2p(&join);
        prep(host, "amy", "bob"); prep(join, "bob", "amy");
        QVERIFY(host.setOwnTicket(makeTicket("amy", "bob", host.sessionPublicKey(), now), now));
        QVERIFY(join.setOwnTicket(makeTicket("bob", "amy", join.sessionPublicKey(), now), now));
        QSignalSpy desyncH(&host, &P2PSession::desync), desyncJ(&join, &P2PSession::desync);
        QSignalSpy settleH(&hg, &GameSession::settlementReady);
        QVERIFY(host.host(0)); join.join("127.0.0.1", host.listenPort());
        QTRY_VERIFY2_WITH_TIMEOUT(hg.mode() == int(GameSession::P2P), qPrintable(host.statusText() + " / " + join.statusText()), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(jg.mode(), int(GameSession::P2P), 5000);
        QVERIFY(host.itemsEnabled()); QVERIFY(join.itemsEnabled());
        QVERIFY(hg.itemsActive()); QVERIFY(jg.itemsActive());
        QCOMPARE(host.seed(), quint64(4242));
        QCOMPARE(hg.itemSlots().size(), 2);
        QTest::qWait(300);
        QVERIFY(hg.useItem(0));          // item_slow on self
        QTest::qWait(300);
        QVERIFY(jg.useItem(1));          // item_haste on host
        QTest::qWait(1500);
        QCOMPARE(desyncH.count(), 0); QCOMPARE(desyncJ.count(), 0);
        QCOMPARE(hg.suspiciousEvents(), 0); QCOMPARE(jg.suspiciousEvents(), 0);
        QCOMPARE(hg.itemSlots().at(0).toMap().value("usesLeft").toInt(), 1);
        // repeatedly hard-drop (edge-triggered) until someone tops out
        QElapsedTimer guard; guard.start();
        while (hg.running() && guard.elapsed() < 30000) {
            hk.touchPress(InHardDrop); jk.touchPress(InHardDrop); QTest::qWait(50);
            hk.touchRelease(InHardDrop); jk.touchRelease(InHardDrop); QTest::qWait(50);
        }
        QVERIFY(!hg.running());
        QTRY_VERIFY_WITH_TIMEOUT(settleH.count() == 1 || !hg.settlement().isEmpty(), 3000);
        const QJsonObject st = hg.settlement();
        QVERIFY(st.contains("sessionSig"));
        const QJsonObject sum = st.value("summary").toObject();
        QCOMPARE(sum.size(), 8);   // v matchId ticketIds finalFrame inputLogHash finalStateHash winnerId rulesVersion
        QCOMPARE(sum.value("ticketIds").toArray().at(0).toString(), QString("tk-amy"));   // host first
        QCOMPARE(sum.value("finalStateHash").toString().size(), 64);
        const auto logBytes = bcp2p::canonicalJson(st.value("inputLog").toArray(), 2 * 1024 * 1024);
        QVERIFY(logBytes);
        QCOMPARE(sum.value("inputLogHash").toString(), QString::fromLatin1(bcp2p::sha256(*logBytes).toHex()));
        QCOMPARE(st.value("inputLog").toArray().size(), sum.value("finalFrame").toInt());   // rows cover 0..finalFrame-1
        const auto canon = bcp2p::canonicalJson(sum);
        QVERIFY(canon);
        QVERIFY(bcp2p::SessionIdentity::verify(host.sessionPublicKey(), bcp2p::domainSigningBytes(bcp2p::kResultDomain, *canon),
                                               *bcp2p::unb64u(st.value("sessionSig").toString(), 64)));
        // both peers computed the same summary
        QTRY_VERIFY_WITH_TIMEOUT(!jg.settlement().isEmpty(), 3000);
        QCOMPARE(jg.settlement().value("summary").toObject(), sum);
        jg.quit();
    }
    void p2pBadPeerTicketRejected_data() {
        QTest::addColumn<int>("variant");
        QTest::newRow("tampered") << 0; QTest::newRow("wrong-peer") << 1; QTest::newRow("expired") << 2; QTest::newRow("stolen-ticket") << 3;
    }
    void p2pBadPeerTicketRejected() {
        QFETCH(int, variant);
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        P2PSession host, join; GameSession hg, jg; hg.setCountdownEnabled(false); jg.setCountdownEnabled(false); hg.setP2p(&host); jg.setP2p(&join);
        prep(host, "amy", "bob"); prep(join, "bob", "amy");
        QVERIFY(host.setOwnTicket(makeTicket("amy", "bob", host.sessionPublicKey(), now), now));
        QJsonObject jt;
        bcp2p::SessionIdentity thief;
        if (variant == 0) { jt = makeTicket("bob", "amy", join.sessionPublicKey(), now); jt["items"] = QJsonArray{QJsonObject{{"slot", 0}, {"sku", "item_slow"}, {"uses", 9}}}; }
        if (variant == 1) jt = makeTicket("bob", "carol", join.sessionPublicKey(), now);
        if (variant == 2) jt = makeTicket("bob", "amy", join.sessionPublicKey(), now - 100000, "pm1", 4242, 60);
        if (variant == 3) jt = makeTicket("bob", "amy", thief.publicKey(), now);   // valid ticket, wrong session key
        join.forceOwnTicketForTest(jt);   // a modified client sends it anyway
        QVERIFY(host.host(0)); join.join("127.0.0.1", host.listenPort());
        QTRY_COMPARE_WITH_TIMEOUT(host.state(), int(P2PSession::Error), 5000);   // host rejects the peer ticket
        QVERIFY2(host.statusText().contains("票證"), qPrintable(host.statusText()));
        hg.quit(); jg.quit();
    }
};
QTEST_GUILESS_MAIN(TstClient)
#include "tst_client.moc"
