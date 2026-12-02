#include "Icons.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QRegularExpression>
#ifndef BC_SOURCE_ASSETS_DIR
#define BC_SOURCE_ASSETS_DIR ""
#endif

QStringList Icons::searchDirs() {
    QStringList d;
    if (qEnvironmentVariableIsSet("BLOCKCLASH_ASSETS")) d << qEnvironmentVariable("BLOCKCLASH_ASSETS") + QStringLiteral("/icons");
    d << QCoreApplication::applicationDirPath() + QStringLiteral("/assets/icons");
    if (QByteArray(BC_SOURCE_ASSETS_DIR).size()) d << QString::fromUtf8(BC_SOURCE_ASSETS_DIR) + QStringLiteral("/icons");
    return d;
}
QUrl Icons::url(const QString& name) {
    if (name.isEmpty()) return {};
    const auto it = cache_.constFind(name);
    if (it != cache_.cend()) return *it;
    QUrl u;
    static const QRegularExpression ok(QStringLiteral("^[a-z0-9_]+$"));   // no path traversal
    if (ok.match(name).hasMatch())
        for (const QString& dir : searchDirs()) {
            const QFileInfo f(dir + QLatin1Char('/') + name + QStringLiteral(".svg"));
            if (f.isFile()) { u = QUrl::fromLocalFile(f.absoluteFilePath()); break; }
        }
    if (u.isEmpty() && !warned_.contains(name)) { warned_.insert(name); qInfo("icons: %s.svg not found, using text fallback", qPrintable(name)); }
    cache_.insert(name, u);
    return u;
}
