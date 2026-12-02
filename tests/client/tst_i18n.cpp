// i18n checks: system locale -> UI language mapping, live translator switching (no restart),
// .ts completeness, and no user-visible CJK literals outside qsTr()/tr().
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTest>
#include <QXmlStreamReader>
#include "Lang.h"

class TstI18n : public QObject {
    Q_OBJECT
private slots:
    void localeMapping_data() {
        QTest::addColumn<QStringList>("ui");
        QTest::addColumn<QString>("want");
        QTest::newRow("zh-TW") << QStringList{"zh-TW"} << "zh_TW";
        QTest::newRow("zh-HK") << QStringList{"zh-HK"} << "zh_TW";
        QTest::newRow("zh-MO") << QStringList{"zh-MO"} << "zh_TW";
        QTest::newRow("zh-Hant-HK") << QStringList{"zh-Hant-HK"} << "zh_TW";
        QTest::newRow("zh-Hans-HK") << QStringList{"zh-Hans-HK"} << "zh_CN";
        QTest::newRow("zh-CN") << QStringList{"zh-CN"} << "zh_CN";
        QTest::newRow("zh-SG") << QStringList{"zh-SG"} << "zh_CN";
        QTest::newRow("zh_TW underscore") << QStringList{"zh_TW"} << "zh_TW";
        QTest::newRow("ja-JP") << QStringList{"ja-JP"} << "ja";
        QTest::newRow("ko-KR") << QStringList{"ko-KR"} << "ko";
        QTest::newRow("en-GB") << QStringList{"en-GB"} << "en";
        QTest::newRow("fr-FR") << QStringList{"fr-FR"} << "en";
        QTest::newRow("pt-BR") << QStringList{"pt-BR"} << "en";
        QTest::newRow("de then ja") << QStringList{"de-DE", "ja-JP"} << "ja";   // first supported entry in the preference list wins
        QTest::newRow("th-TH") << QStringList{"th-TH"} << "th";
        QTest::newRow("vi-VN") << QStringList{"vi-VN"} << "vi";
        QTest::newRow("ru-RU") << QStringList{"ru-RU"} << "ru";
        QTest::newRow("ru") << QStringList{"ru"} << "ru";
        QTest::newRow("uk-UA") << QStringList{"uk-UA"} << "en";
        QTest::newRow("be-BY") << QStringList{"be-BY"} << "en";
        QTest::newRow("empty") << QStringList{} << "en";
    }
    void localeMapping() {
        QFETCH(QStringList, ui);
        QFETCH(QString, want);
        QCOMPARE(Lang::pick(ui), want);
    }

    void switchingChangesStrings() {
        Lang* l = Lang::instance();
        const char* src = "落敗";   // GameSession result title
        auto tr = [src] { return QCoreApplication::translate("GameSession", src); };
        const QList<QPair<QString, QString>> want{{"en", "Defeat"}, {"ja", QString::fromUtf8("敗北")}, {"ko", QString::fromUtf8("패배")},
                                                  {"zh_CN", QString::fromUtf8("落败")}, {"ru", QString::fromUtf8("Поражение")},
                                                  {"vi", QString::fromUtf8("Thất bại")}, {"th", QString::fromUtf8("แพ้")}};
        for (const auto& w : want) {
            l->forceLanguage(w.first);
            QCOMPARE(l->effective(), w.first);
            QCOMPARE(tr(), w.second);
        }
        l->forceLanguage(QStringLiteral("zh_TW"));   // source language: translator removed, source text back
        QCOMPARE(tr(), QString::fromUtf8(src));
        QCOMPARE(l->localeName(), QStringLiteral("zh_TW"));
    }

    void choicesUseNativeNames() {
        const QVariantList c = Lang::instance()->choices();
        QCOMPARE(c.size(), 9);
        QStringList names;
        for (const QVariant& v : c) names << v.toMap().value("t").toString();
        for (const char* n : {"繁體中文", "简体中文", "English", "ไทย", "Tiếng Việt", "日本語", "한국어", "Русский"}) QVERIFY(names.contains(QString::fromUtf8(n)));
    }

    void tsFilesComplete_data() {
        QTest::addColumn<QString>("lang");
        for (const char* l : {"en", "zh_CN", "th", "vi", "ja", "ko", "ru"}) QTest::newRow(l) << QString::fromLatin1(l);
    }
    void tsFilesComplete() {
        QFETCH(QString, lang);
        QFile f(QStringLiteral(BC_CLIENT_DIR "/i18n/blockclash_%1.ts").arg(lang));
        QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(f.fileName()));
        QXmlStreamReader x(&f);
        int messages = 0; QStringList bad;
        QString source;
        while (!x.atEnd()) {
            x.readNext();
            if (!x.isStartElement()) continue;
            if (x.name() == QLatin1String("message")) ++messages;
            else if (x.name() == QLatin1String("source")) source = x.readElementText();
            else if (x.name() == QLatin1String("translation")) {
                const QString type = x.attributes().value(QLatin1String("type")).toString();
                const QString t = x.readElementText();
                if (!type.isEmpty() || t.isEmpty()) bad << QStringLiteral("[%1] %2").arg(type.isEmpty() ? "empty" : type, source);
                // placeholders must survive translation
                static const QRegularExpression ph(QStringLiteral("%\\d"));
                QStringList a, b;
                for (auto it = ph.globalMatch(source); it.hasNext();) a << it.next().captured();
                for (auto it = ph.globalMatch(t); it.hasNext();) b << it.next().captured();
                a.sort(); b.sort(); a.removeDuplicates(); b.removeDuplicates();
                if (a != b) bad << QStringLiteral("[placeholders] %1 -> %2").arg(source, t);
            }
        }
        QVERIFY(!x.hasError());
        QVERIFY2(messages > 200, qPrintable(QString::number(messages)));
        QVERIFY2(bad.isEmpty(), qPrintable(bad.mid(0, 10).join('\n')));
    }

    void noCjkLiteralsOutsideTr() {
        static const QRegularExpression cjk(QStringLiteral("[\\x{3040}-\\x{30ff}\\x{3400}-\\x{9fff}\\x{ac00}-\\x{d7af}\\x{3000}-\\x{303f}\\x{ff00}-\\x{ffef}\\x{0e00}-\\x{0e7f}\\x{0400}-\\x{04ff}]"));   // CJK + Hangul + Thai + Cyrillic
        static const QRegularExpression trCall(QStringLiteral("\\b(qsTr|tr)\\(\\s*$"));
        // language names are shown in their own script on purpose
        const QStringList allow{QStringLiteral("繁體中文"), QStringLiteral("简体中文"), QStringLiteral("日本語"), QStringLiteral("한국어"), QStringLiteral("ไทย"), QStringLiteral("Русский")};
        QStringList hits;
        for (const QString& sub : {QStringLiteral("qml"), QStringLiteral("src")}) {
            QDirIterator it(QStringLiteral(BC_CLIENT_DIR "/") + sub, {"*.qml", "*.cpp", "*.h"}, QDir::Files);
            while (it.hasNext()) {
                const QString path = it.next();
                QFile f(path);
                QVERIFY(f.open(QIODevice::ReadOnly));
                const QStringList lines = QString::fromUtf8(f.readAll()).split('\n');
                bool inBlock = false;
                for (int n = 0; n < lines.size(); ++n) {
                    const QString& line = lines[n];
                    for (int i = 0; i < line.size(); ++i) {
                        if (inBlock) { if (line.mid(i, 2) == QLatin1String("*/")) { inBlock = false; ++i; } continue; }
                        if (line.mid(i, 2) == QLatin1String("//")) break;
                        if (line.mid(i, 2) == QLatin1String("/*")) { inBlock = true; ++i; continue; }
                        const QChar q = line[i];
                        if (q != '"' && q != '\'') continue;
                        int j = i + 1;
                        while (j < line.size() && line[j] != q) j += line[j] == '\\' ? 2 : 1;
                        const QString lit = line.mid(i + 1, j - i - 1);
                        if (lit.contains(cjk) && !allow.contains(lit) && !trCall.match(line.left(i)).hasMatch())
                            hits << QStringLiteral("%1:%2: %3").arg(QFileInfo(path).fileName()).arg(n + 1).arg(lit);
                        i = j;
                    }
                }
            }
        }
        QVERIFY2(hits.isEmpty(), qPrintable(hits.join('\n')));
    }
};

QTEST_MAIN(TstI18n)
#include "tst_i18n.moc"
