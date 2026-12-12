#include "Config.h"
#include "Reservations.h"
#include "Log.h"
#include <QFile>
#include <QHostAddress>
#include <QRegularExpression>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <functional>
#include <map>

namespace bcs {
namespace {

bool toInt(const QString& v, int lo, int hi, int* out) {
    bool ok = false;
    const int x = v.trimmed().toInt(&ok);
    if (!ok || x < lo || x > hi) return false;
    *out = x;
    return true;
}
bool toDouble(const QString& v, double lo, double hi, double* out) {
    bool ok = false;
    const double x = v.trimmed().toDouble(&ok);
    if (!ok || x < lo || x > hi) return false;
    *out = x;
    return true;
}
bool toBool(const QString& v, bool* out) {
    const QString s = v.trimmed().toLower();
    if (s == QLatin1String("1") || s == QLatin1String("true") || s == QLatin1String("yes") ||
        s == QLatin1String("on") || s.isEmpty()) { *out = true; return true; }
    if (s == QLatin1String("0") || s == QLatin1String("false") || s == QLatin1String("no") ||
        s == QLatin1String("off")) { *out = false; return true; }
    return false;
}

using Setter = std::function<bool(Config&, const QString&)>;

const std::map<QString, Setter>& setters() {
    static const std::map<QString, Setter> m = [] {
        std::map<QString, Setter> s;
        auto str = [](QString Config::*f) { return [f](Config& c, const QString& v) { c.*f = v.trimmed(); return true; }; };
        auto i = [](int Config::*f, int lo, int hi) { return [=](Config& c, const QString& v) { return toInt(v, lo, hi, &(c.*f)); }; };
        auto d = [](double Config::*f, double lo, double hi) { return [=](Config& c, const QString& v) { return toDouble(v, lo, hi, &(c.*f)); }; };
        auto b = [](bool Config::*f) { return [f](Config& c, const QString& v) { return toBool(v, &(c.*f)); }; };
        auto port = [](quint16 Config::*f, int lo) { return [=](Config& c, const QString& v) { int x; if (!toInt(v, lo, 65535, &x)) return false; c.*f = static_cast<quint16>(x); return true; }; };
        s[QStringLiteral("bind")] = str(&Config::bind);
        s[QStringLiteral("port")] = port(&Config::port, 0);
        s[QStringLiteral("ops-bind")] = str(&Config::opsBind);
        s[QStringLiteral("ops-port")] = port(&Config::opsPort, 0);
        s[QStringLiteral("dev")] = b(&Config::dev);
        s[QStringLiteral("tls-cert")] = str(&Config::tlsCert);
        s[QStringLiteral("tls-key")] = str(&Config::tlsKey);
        s[QStringLiteral("tls-reload-poll-sec")] = i(&Config::tlsReloadPollSec, 0, 86400);
        s[QStringLiteral("tls-reload-debounce-ms")] = i(&Config::tlsReloadDebounceMs, 50, 60000);
        s[QStringLiteral("handshake-timeout-ms")] = i(&Config::handshakeTimeoutMs, 100, 120000);
        s[QStringLiteral("listen-backlog")] = i(&Config::listenBacklog, 16, 65535);
        s[QStringLiteral("max-connections")] = i(&Config::maxConnections, 1, 1000000);
        s[QStringLiteral("max-connections-per-ip")] = i(&Config::maxConnectionsPerIp, 1, 1000000);
        s[QStringLiteral("max-message-bytes")] = i(&Config::maxMessageBytes, 256, 1 << 20);
        s[QStringLiteral("rate-msgs-per-sec")] = d(&Config::rateMsgsPerSec, 1, 100000);
        s[QStringLiteral("rate-burst")] = d(&Config::rateBurst, 1, 100000);
        s[QStringLiteral("max-violations")] = i(&Config::maxViolations, 1, 100000);
        s[QStringLiteral("idle-timeout-sec")] = i(&Config::idleTimeoutSec, 1, 86400);
        s[QStringLiteral("nest-url")] = [](Config& c, const QString& v) {
            QString out, e;
            if (!normalizeNestUrl(v, &out, &e)) return false;
            c.nestUrl = out; return true; };
        s[QStringLiteral("p2p-verify-poll-ms")] = i(&Config::p2pVerifyPollMs, 0, 3600000);
        s[QStringLiteral("presence-interval-ms")] = i(&Config::presenceIntervalMs, 0, 20000);
        s[QStringLiteral("presence-debounce-ms")] = i(&Config::presenceDebounceMs, 100, 10000);
        s[QStringLiteral("p2p-issuer-keys")] = [](Config& c, const QString& v) {
            std::map<QString, QByteArray> k;
            if (!v.trimmed().isEmpty() && !parseIssuerKeys(v, &k)) return false;
            c.p2pIssuerKeys = v.trimmed(); return true; };
        s[QStringLiteral("nest-token")] = [](Config& c, const QString& v) { c.nestToken = v; return true; };
        s[QStringLiteral("nest-timeout-ms")] = i(&Config::nestTimeoutMs, 100, 120000);
        s[QStringLiteral("nest-mock")] = b(&Config::nestMock);
        s[QStringLiteral("spool-dir")] = str(&Config::spoolDir);
        s[QStringLiteral("item-reservations")] = b(&Config::itemReservations);
        s[QStringLiteral("p2p-verify-lease")] = b(&Config::p2pVerifyLease);
        s[QStringLiteral("p2p-register")] = b(&Config::p2pRegister);
        s[QStringLiteral("garbage-strategy")] = [](Config& c, const QString& v) {
            const QString t = v.trimmed().toLower();
            if (t != QLatin1String("rotate") && t != QLatin1String("target-attacker") && t != QLatin1String("random")) return false;
            c.garbageStrategy = t; return true; };
        s[QStringLiteral("reconnect-grace-ms")] = i(&Config::reconnectGraceMs, 100, 600000);
        s[QStringLiteral("match-max-seconds")] = i(&Config::matchMaxSeconds, 5, 7200);
        s[QStringLiteral("input-window-frames")] = i(&Config::inputWindowFrames, 1, 600);
        s[QStringLiteral("max-inputs-per-sec")] = i(&Config::maxInputsPerSec, 1, 1000);
        s[QStringLiteral("max-catch-up-ticks")] = i(&Config::maxCatchUpTicks, 1, 60);
        s[QStringLiteral("shutdown-timeout-sec")] = i(&Config::shutdownTimeoutSec, 0, 86400);
        s[QStringLiteral("p2p-code-ttl-sec")] = i(&Config::p2pCodeTtlSec, 5, 86400);
        s[QStringLiteral("log-level")] = [](Config& c, const QString& v) {
            LogLevel l; if (!Log::parseLevel(v, &l)) return false; c.logLevel = v.trimmed().toLower(); return true; };
        return s;
    }();
    return m;
}

QString envName(const QString& key) {
    QString e = key.toUpper();
    e.replace(QLatin1Char('-'), QLatin1Char('_'));
    return QStringLiteral("BC_") + e;
}

}  // namespace

bool isLoopbackHost(const QString& host) {
    if (host.isEmpty()) return false;
    if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0) return true;
    QHostAddress a;
    if (!a.setAddress(host)) return false;   // names other than "localhost" never count
    return a.isLoopback();
}

bool normalizeNestUrl(const QString& raw, QString* out, QString* err) {
    const QString t = raw.trimmed();
    const QUrl u(t, QUrl::StrictMode);
    if (!u.isValid() || u.isRelative()) { *err = QStringLiteral("not an absolute URL"); return false; }
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) { *err = QStringLiteral("scheme must be http or https"); return false; }
    if (!u.userInfo().isEmpty() || t.contains(QLatin1Char('@'))) { *err = QStringLiteral("userinfo is not allowed"); return false; }
    if (u.hasQuery() || u.hasFragment()) { *err = QStringLiteral("query/fragment not allowed"); return false; }
    if (u.host().isEmpty()) { *err = QStringLiteral("host required"); return false; }
    const QString path = u.path();
    if (!path.isEmpty() && path != QLatin1String("/") && path != QLatin1String("/v1") && path != QLatin1String("/v1/")) {
        *err = QStringLiteral("path must be empty or /v1 (routes are appended by the client)");
        return false;
    }
    QUrl o;
    o.setScheme(scheme);
    o.setHost(u.host());
    if (u.port() != -1) o.setPort(u.port());
    *out = o.toString(QUrl::FullyEncoded);
    return true;
}

bool parseIssuerKeys(const QString& spec, std::map<QString, QByteArray>* out) {
    static const QRegularExpression kidRe(QStringLiteral("^[A-Za-z0-9_.:-]{1,64}$"));
    static const QRegularExpression b64uRe(QStringLiteral("^[A-Za-z0-9_-]{43}$"));
    out->clear();
    for (const QString& part : spec.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const qsizetype eq = part.indexOf(QLatin1Char('='));
        if (eq <= 0) return false;
        const QString kid = part.left(eq).trimmed(), key = part.mid(eq + 1).trimmed();
        if (!kidRe.match(kid).hasMatch() || !b64uRe.match(key).hasMatch() || out->count(kid)) return false;
        const auto dec = QByteArray::fromBase64Encoding(key.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals |
                                                                         QByteArray::AbortOnBase64DecodingErrors);
        if (!dec || dec.decoded.size() != 32) return false;
        if (QString::fromLatin1(dec.decoded.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)) != key) return false;  // canonical
        (*out)[kid] = dec.decoded;
    }
    return !out->empty();
}

QStringList Config::keys() {
    QStringList k;
    for (const auto& kv : setters()) k << kv.first;
    return k;
}

bool Config::set(const QString& key, const QString& value, QString* err) {
    const auto& m = setters();
    auto it = m.find(key);
    if (it == m.end()) { *err = QStringLiteral("unknown option '%1'").arg(key); return false; }
    if (!it->second(*this, value)) {
        *err = QStringLiteral("invalid value for '%1'").arg(key);  // never echo the value (secrets)
        return false;
    }
    return true;
}

bool Config::loadFile(const QString& path, QString* err) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { *err = QStringLiteral("cannot open config file %1").arg(path); return false; }
    if (f.size() > 1024 * 1024) { *err = QStringLiteral("config file too large"); return false; }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        *err = QStringLiteral("config file is not a JSON object: %1").arg(pe.errorString());
        return false;
    }
    const QJsonObject o = doc.object();
    for (auto it = o.begin(); it != o.end(); ++it) {
        QString v;
        const QJsonValue jv = it.value();
        if (jv.isString()) v = jv.toString();
        else if (jv.isBool()) v = jv.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        else if (jv.isDouble()) v = QString::number(jv.toDouble(), 'g', 17);
        else { *err = QStringLiteral("invalid value type for '%1'").arg(it.key()); return false; }
        if (!set(it.key(), v, err)) return false;
    }
    return true;
}

bool Config::load(const QStringList& args, const QProcessEnvironment& env, Config* out, QString* err,
                  bool* helpRequested) {
    Config c;
    if (helpRequested) *helpRequested = false;
    // parse CLI into (key, value) pairs first so --config can be applied before env/CLI.
    QList<QPair<QString, QString>> cli;
    QString configPath = env.value(QStringLiteral("BC_CONFIG"));
    for (int i = 1; i < args.size(); ++i) {
        QString a = args[i];
        if (a == QLatin1String("--help") || a == QLatin1String("-h")) {
            if (helpRequested) *helpRequested = true;
            continue;
        }
        if (!a.startsWith(QLatin1String("--"))) { *err = QStringLiteral("unexpected argument '%1'").arg(a); return false; }
        a = a.mid(2);
        QString key = a, value;
        bool hasValue = false;
        const qsizetype eq = a.indexOf(QLatin1Char('='));
        if (eq >= 0) { key = a.left(eq); value = a.mid(eq + 1); hasValue = true; }
        const bool isFlag = key == QLatin1String("dev") || key == QLatin1String("nest-mock") ||
                            key == QLatin1String("item-reservations") || key == QLatin1String("p2p-verify-lease") ||
                            key == QLatin1String("p2p-register");
        if (!hasValue && !isFlag) {
            if (i + 1 >= args.size()) { *err = QStringLiteral("missing value for --%1").arg(key); return false; }
            value = args[++i];
        }
        if (key == QLatin1String("config")) { configPath = value; continue; }
        cli.append({key, value});
    }
    if (!configPath.isEmpty() && !c.loadFile(configPath, err)) return false;
    for (const QString& k : keys()) {
        const QString en = envName(k);
        if (env.contains(en) && !c.set(k, env.value(en), err)) {
            *err += QStringLiteral(" (from %1)").arg(en);
            return false;
        }
    }
    for (const auto& kv : cli)
        if (!c.set(kv.first, kv.second, err)) return false;
    *out = c;
    return true;
}

QString Config::validate() const {
    if (!dev && (tlsCert.isEmpty() || tlsKey.isEmpty()))
        return QStringLiteral("TLS is required: set tls-cert and tls-key (plain ws:// only with --dev)");
    if (nestMock && !dev) return QStringLiteral("nest-mock is only allowed with --dev");
    // A configured backend means tickets must work: legacy ticketless P2P signaling only with the dev mock.
    if (!p2pRegister && !nestMock) return QStringLiteral("p2p-register=false (ticketless P2P) is only allowed with --nest-mock");
    if (!nestMock && nestToken.size() < 32)
        return QStringLiteral("nest-token (BC_NEST_TOKEN = backend INTERNAL_API_KEY, >= 32 characters) is required");
    if (!nestMock) {   // the internal key is only ever sent over https or to a loopback host
        QString norm, e;
        if (!normalizeNestUrl(nestUrl, &norm, &e)) return QStringLiteral("nest-url: ") + e;
        const QUrl u(norm);
        if (u.scheme() == QLatin1String("http") && !isLoopbackHost(u.host()))
            return QStringLiteral("nest-url must be https:// unless the host is loopback");
    }
    if (presenceIntervalMs != 0 && presenceIntervalMs < 1000)
        return QStringLiteral("presence-interval-ms must be 0 (off) or 1000..20000 (backend lease is 30 s)");
    if (itemReservations) {
        const QString g = reservationGateError(matchMaxSeconds, spoolDir);
        if (!g.isEmpty()) return g;
    }
    if (rateBurst < 1 || rateMsgsPerSec <= 0) return QStringLiteral("invalid rate limit");
    if (opsPort != 0 && opsPort == port && port != 0) return QStringLiteral("ops-port must differ from port");
    return {};
}

QString Config::helpText() {
    QString h = QStringLiteral(
        "blockclash-server [--config file.json] [--key value | --key=value]...\n"
        "Every option can also be given as env BC_<KEY> (e.g. BC_NEST_URL) or in the JSON file.\n"
        "Precedence: defaults < file < environment < command line.\nOptions:\n");
    for (const QString& k : keys()) h += QStringLiteral("  --%1\n").arg(k);
    return h;
}

}  // namespace bcs
