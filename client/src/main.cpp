#include <QElapsedTimer>
#include <QFontDatabase>
#include "PerfStats.h"
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include "Lang.h"

int main(int argc, char* argv[]) {
    // Custom-styled controls need a non-native style; respect an explicit user override.
    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("BlockClash"));
    QCoreApplication::setApplicationName(QStringLiteral("BlockClash"));
    // bundled OFL font (Noto Sans TC); falls back to the platform font if loading fails
    const int fr = QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/NotoSansTC-Regular.otf"));
    QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/NotoSansTC-Bold.otf"));
    const QFont platformFont = QGuiApplication::font();
    if (fr >= 0) {
        QFont f(QFontDatabase::applicationFontFamilies(fr).value(0));
        f.setHintingPreference(QFont::PreferNoHinting);
        QGuiApplication::setFont(f);
        Lang::instance()->setFonts(f, platformFont);   // Noto Sans TC for zh_TW only (see Lang::applyFont)
    } else qWarning("font: bundled Noto Sans TC not loaded");
    QQmlApplicationEngine engine;
    Lang::instance()->attach(&engine);
    Lang::instance()->applyStored();
    // --lang=en|ja|ko|zh_CN|zh_TW: force a UI language for this run only (screenshots / tests; not persisted)
    for (const QString& a : QCoreApplication::arguments())
        if (a.startsWith(QLatin1String("--lang="))) Lang::instance()->forceLanguage(a.mid(7));
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("BlockClash", "Main");

    if (!engine.rootObjects().isEmpty())
        if (auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().first()))
            QObject::connect(w, &QQuickWindow::frameSwapped, w, [] { PerfStats::instance()->frameSwapped(); });
    // --fps: log rendered frames per second every 2 s (measurement evidence for the 60 FPS target)
    if (QCoreApplication::arguments().contains(QStringLiteral("--fps")) && !engine.rootObjects().isEmpty()) {
        if (auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().first())) {
            auto* clock = new QElapsedTimer; clock->start();
            auto* frames = new int(0);
            auto* worst = new qint64(0);
            auto* last = new qint64(0);
            QObject::connect(w, &QQuickWindow::frameSwapped, w, [=] {
                const qint64 now = clock->nsecsElapsed();
                if (*last) *worst = qMax(*worst, now - *last);
                *last = now; ++*frames;
                static qint64 windowStart = now;
                if (now - windowStart >= 2000000000LL) {
                    qInfo("fps=%.1f worst_frame_ms=%.1f", *frames * 1e9 / double(now - windowStart), *worst / 1e6);
                    windowStart = now; *frames = 0; *worst = 0;
                }
            });
        }
    }
    return app.exec();
}
