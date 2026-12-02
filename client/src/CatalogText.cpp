#include "CatalogText.h"
#include <QJsonObject>
#include <blockclash/Protocol.h>

namespace CatalogText {
static_assert(kMaxName == blockclash::proto::kMaxCatalogName && kMaxDescription == blockclash::proto::kMaxCatalogDescription);
const QStringList& supportedTags() {
    static const QStringList t{QStringLiteral("zh-TW"), QStringLiteral("zh-CN"), QStringLiteral("en"), QStringLiteral("th"),
                               QStringLiteral("vi"), QStringLiteral("ja"), QStringLiteral("ko"), QStringLiteral("ru")};
    return t;
}
static bool clean(const QJsonValue& v, int maxCodePoints, QString* out) {
    if (!v.isString()) return false;
    QString s; const QString in = v.toString();
    s.reserve(in.size());
    for (const QChar c : in)
        if (c.category() != QChar::Other_Control && c != QChar(0x2028) && c != QChar(0x2029)) s.append(c);
    const int n = blockclash::proto::codePointLength(s);   // -1: unpaired surrogate
    if (n < 0 || n > maxCodePoints) return false;
    *out = s;
    return true;
}
Table sanitize(const QJsonValue& localized, int* dropped) {
    Table t; int bad = 0;
    if (localized.isObject()) {
        const QJsonObject o = localized.toObject();
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (!supportedTags().contains(it.key()) || !it.value().isObject()) { ++bad; continue; }
            const QJsonObject e = it.value().toObject();
            Entry en;
            const QJsonValue d = e.value(QLatin1String("description"));
            if (!clean(e.value(QLatin1String("name")), kMaxName, &en.name) || en.name.trimmed().isEmpty()
                || (!d.isUndefined() && !d.isNull() && !clean(d, kMaxDescription, &en.description))) { ++bad; continue; }
            t.insert(it.key(), en);
        }
    }
    if (dropped) *dropped = bad;
    return t;
}
QString canonicalTag(const QString& uiLanguage) {
    const QStringList p = uiLanguage.trimmed().toLower().replace(QLatin1Char('_'), QLatin1Char('-')).split(QLatin1Char('-'), Qt::SkipEmptyParts);
    if (p.isEmpty()) return {};
    const QString lang = p.first();
    if (lang == QLatin1String("zh")) {
        // the script subtag decides; the region only when no script is given
        if (p.contains(QLatin1String("hant"))) return QStringLiteral("zh-TW");
        if (p.contains(QLatin1String("hans"))) return QStringLiteral("zh-CN");
        if (p.contains(QLatin1String("tw")) || p.contains(QLatin1String("hk")) || p.contains(QLatin1String("mo"))) return QStringLiteral("zh-TW");
        if (p.contains(QLatin1String("cn")) || p.contains(QLatin1String("sg"))) return QStringLiteral("zh-CN");
        return {};
    }
    for (const QString& s : supportedTags()) if (s == lang) return s;
    return {};
}
Entry pick(const Table& t, const QString& uiLanguage, const QString& legacyName, const QString& legacyDescription) {
    const QString tag = canonicalTag(uiLanguage);
    for (const QString& k : {tag, QStringLiteral("en"), QStringLiteral("zh-TW")})
        if (!k.isEmpty()) { auto it = t.constFind(k); if (it != t.constEnd()) return *it; }
    return {legacyName, legacyDescription};
}
}
