#include "Common.h"
#include <QCryptographicHash>
#include <QRandomGenerator>

namespace bcs {

QByteArray randomBytes(int n) {
    QByteArray out(n, Qt::Uninitialized);
    int words = (n + 3) / 4;
    std::vector<quint32> buf(static_cast<size_t>(words));
    QRandomGenerator::system()->fillRange(buf.data(), static_cast<qsizetype>(buf.size()));
    memcpy(out.data(), buf.data(), static_cast<size_t>(n));
    return out;
}

quint64 randomU64() { return QRandomGenerator::system()->generate64(); }

QString randomHex(int bytes) { return QString::fromLatin1(randomBytes(bytes).toHex()); }

QString newId(const char* prefix) { return QString::fromLatin1(prefix) + randomHex(16); }

QString generateToken() {
    return QString::fromLatin1(randomBytes(32).toBase64(QByteArray::Base64UrlEncoding |
                                                        QByteArray::OmitTrailingEquals));
}

QString hashToken(const QString& token) {
    return QString::fromLatin1(
        QCryptographicHash::hash(token.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString randomCode(int len) {
    static const char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";  // 32 symbols, no 0/O/1/I
    QString s;
    s.reserve(len);
    for (int i = 0; i < len; ++i)
        s.append(QLatin1Char(kAlphabet[QRandomGenerator::system()->bounded(32)]));
    return s;
}

}  // namespace bcs
