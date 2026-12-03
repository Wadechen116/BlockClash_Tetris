#include "Validation.h"
#include <QJsonValue>
#include <QRegularExpression>
#include <cmath>

namespace bcs {

namespace {
// ECMAScript WhiteSpace + LineTerminator (ES2023 12.2/12.3): TAB VT FF SP NBSP ZWNBSP, Zs, LF CR LS PS.
bool isJsTrimSpace(char32_t c) {
    if (c == 0x09 || c == 0x0B || c == 0x0C || c == 0x20 || c == 0xA0 || c == 0xFEFF || c == 0x0A ||
        c == 0x0D || c == 0x2028 || c == 0x2029)
        return true;
    return QChar::category(c) == QChar::Separator_Space;
}
}  // namespace

std::optional<QString> normalizeDisplayName(const QString& raw) {
    if (raw.size() > 256) return std::nullopt;
    for (qsizetype i = 0; i < raw.size(); ++i) {   // reject lone surrogates before normalizing
        const QChar c = raw.at(i);
        if (c.isHighSurrogate()) {
            if (i + 1 >= raw.size() || !raw.at(i + 1).isLowSurrogate()) return std::nullopt;
            ++i;
        } else if (c.isLowSurrogate()) {
            return std::nullopt;
        }
    }
    std::u32string cps = raw.normalized(QString::NormalizationForm_C).toStdU32String();
    size_t b = 0, e = cps.size();
    while (b < e && isJsTrimSpace(cps[b])) ++b;
    while (e > b && isJsTrimSpace(cps[e - 1])) --e;
    cps = cps.substr(b, e - b);
    if (cps.empty() || cps.size() > 24) return std::nullopt;
    for (const char32_t c : cps) {
        const auto cat = QChar::category(c);
        if (cat == QChar::Other_Control || cat == QChar::Other_Format) return std::nullopt;
    }
    return QString::fromStdU32String(cps);
}

bool isValidPurchaseId(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_.:-]{8,128}$"));
    return re.match(s).hasMatch();
}
bool isValidUuid(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[1-8][0-9a-fA-F]{3}-[89abAB][0-9a-fA-F]{3}-[0-9a-fA-F]{12}$"));
    return re.match(s).hasMatch();
}
bool isValidSku(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_.:-]{1,64}$"));
    return re.match(s).hasMatch();
}
bool isValidSessionPubKey(const QString& s) {
    if (s.size() != 43) return false;
    for (QChar c : s)
        if (!((c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('a') && c <= QLatin1Char('z')) ||
              (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('-') || c == QLatin1Char('_')))
            return false;
    constexpr auto kOpt = QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals;
    const auto r = QByteArray::fromBase64Encoding(s.toLatin1(), kOpt | QByteArray::AbortOnBase64DecodingErrors);
    return r && r.decoded.size() == 32 && r.decoded.toBase64(kOpt) == s.toLatin1();
}

bool isValidCode(const QString& s, int len) {
    if (s.size() != len) return false;
    for (QChar c : s)
        if (!((c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9'))))
            return false;
    return true;
}

bool readString(const QJsonObject& o, const char* key, QString* out, int maxLen, bool required) {
    const auto it = o.constFind(QLatin1String(key));
    if (it == o.constEnd() || it->isNull()) return !required;
    if (!it->isString()) return false;
    const QString v = it->toString();
    if (v.size() > maxLen) return false;
    *out = v;
    return true;
}

bool readInt(const QJsonObject& o, const char* key, qint64* out, qint64 lo, qint64 hi, bool required) {
    const auto it = o.constFind(QLatin1String(key));
    if (it == o.constEnd() || it->isNull()) return !required;
    if (!it->isDouble()) return false;
    const double d = it->toDouble();
    if (!std::isfinite(d) || d != std::floor(d)) return false;
    if (d < static_cast<double>(lo) || d > static_cast<double>(hi)) return false;
    *out = static_cast<qint64>(d);
    return true;
}

}  // namespace bcs
