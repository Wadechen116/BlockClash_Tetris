#pragma once
#include <QJsonValue>
#include <QMap>
#include <QString>

// Shop item text localization (contract: backend /v1/catalog items[].localized, Codex msg 054).
// Pure functions, no Qt event loop / QML dependency, so they are unit-testable in isolation.
namespace CatalogText {
struct Entry { QString name, description; };
using Table = QMap<QString, Entry>;   // key: one of supportedTags()

// "zh-TW","zh-CN","en","th","vi","ja","ko","ru"
const QStringList& supportedTags();
// Validates a raw items[].localized value. Not an object -> empty table (caller uses legacy text).
// Per entry: key must be a supported tag; value an object with a string `name` (non-empty after
// cleaning, <= kMaxName code points, no unpaired surrogate) and optional string `description` (missing/null -> "",
// <= kMaxDescription code points). Control characters (Cc) and U+2028/U+2029 are removed. Invalid
// entries are dropped whole; *dropped counts them.
constexpr int kMaxName = 96, kMaxDescription = 4096;   // = protocol kMaxCatalogName / kMaxCatalogDescription (backend bounds)
Table sanitize(const QJsonValue& localized, int* dropped = nullptr);
// UI language (QLocale name "zh_TW" or BCP-47 "zh-Hant-HK", case-insensitive) -> supported tag, or ""
// when there is no mapping. zh-Hant/zh-HK/zh-MO -> zh-TW, zh-Hans/zh-SG -> zh-CN; bare "zh" has no
// script and maps to "" (never guess a Chinese script). Other languages map by language subtag.
QString canonicalTag(const QString& uiLanguage);
// Fallback per item, name+description taken together from one entry:
// exact/mapped UI tag -> en -> zh-TW -> legacy name/description. An empty description is content.
Entry pick(const Table& t, const QString& uiLanguage, const QString& legacyName, const QString& legacyDescription);
}
