#pragma once
#include <QHash>
#include <QObject>
#include <QSet>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

// Resolves UI icon names (contract list in docs/ISSUES.md, files owned by the icon designer) to
// assets/icons/<name>.svg. Search order: $BLOCKCLASH_ASSETS/icons, <exe dir>/assets/icons, source tree.
// Missing icons return an empty URL (QML shows a text fallback) and are logged once per name.
class Icons : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    explicit Icons(QObject* parent = nullptr) : QObject(parent) {}
    Q_INVOKABLE QUrl url(const QString& name);
    static QStringList searchDirs();
private:
    QHash<QString, QUrl> cache_;
    QSet<QString> warned_;
};
