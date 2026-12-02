#include "CanonicalJson.h"
#include <QJsonArray>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <vector>

namespace bcs {
namespace {
struct Ctx { int maxBytes; int values = 0; };

bool encString(const QString& s, QByteArray* out) {
    if (s.normalized(QString::NormalizationForm_C) != s) return false;
    for (qsizetype i = 0; i < s.size(); ++i) {   // Unicode scalar values only
        const QChar c = s.at(i);
        if (c.isHighSurrogate()) { if (i + 1 >= s.size() || !s.at(i + 1).isLowSurrogate()) return false; ++i; }
        else if (c.isLowSurrogate()) return false;
    }
    out->append('"');
    for (const char ch : s.toUtf8()) {
        const unsigned char u = static_cast<unsigned char>(ch);
        switch (u) {
        case '"': out->append("\\\""); break;
        case '\\': out->append("\\\\"); break;
        case '\b': out->append("\\b"); break;
        case '\f': out->append("\\f"); break;
        case '\n': out->append("\\n"); break;
        case '\r': out->append("\\r"); break;
        case '\t': out->append("\\t"); break;
        default:
            if (u < 0x20) out->append(QByteArray("\\u00") + QByteArray::number(u, 16).rightJustified(2, '0'));
            else out->append(ch);
        }
    }
    out->append('"');
    return true;
}

bool enc(const QJsonValue& v, QByteArray* out, Ctx& c, int depth) {
    if (depth > 16 || ++c.values > 2048) return false;
    switch (v.type()) {
    case QJsonValue::Null: out->append("null"); break;
    case QJsonValue::Bool: out->append(v.toBool() ? "true" : "false"); break;
    case QJsonValue::Double: {
        const double d = v.toDouble();
        if (!std::isfinite(d) || d != std::floor(d) || std::fabs(d) > 9007199254740991.0) return false;
        if (d == 0 && std::signbit(d)) return false;
        out->append(QByteArray::number(static_cast<qint64>(d)));
        break;
    }
    case QJsonValue::String: if (!encString(v.toString(), out)) return false; break;
    case QJsonValue::Array: {
        const QJsonArray a = v.toArray();
        if (a.size() > 1024) return false;
        out->append('[');
        for (qsizetype i = 0; i < a.size(); ++i) {
            if (i) out->append(',');
            if (!enc(a.at(i), out, c, depth + 1)) return false;
        }
        out->append(']');
        break;
    }
    case QJsonValue::Object: {
        const QJsonObject o = v.toObject();
        if (o.size() > 128) return false;
        std::vector<std::pair<QByteArray, QString>> keys;
        for (auto it = o.begin(); it != o.end(); ++it) {
            const QByteArray k = it.key().toUtf8();
            if (k.isEmpty()) return false;
            for (const char ch : k) if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) > 0x7e) return false;
            keys.emplace_back(k, it.key());
        }
        std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        out->append('{');
        bool first = true;
        for (const auto& k : keys) {
            if (!first) out->append(',');
            first = false;
            if (!encString(k.second, out)) return false;
            out->append(':');
            if (!enc(o.value(k.second), out, c, depth + 1)) return false;
        }
        out->append('}');
        break;
    }
    default: return false;
    }
    return out->size() <= c.maxBytes;
}
}  // namespace

std::optional<QByteArray> canonicalJson(const QJsonValue& v, int maxBytes) {
    QByteArray out;
    Ctx c{maxBytes};
    if (!enc(v, &out, c, 0)) return std::nullopt;
    return out;
}
}  // namespace bcs
