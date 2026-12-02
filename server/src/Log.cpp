#include "Log.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QMutex>
#include <atomic>
#include <cstdio>

namespace bcs {
namespace {
std::atomic<int> g_level{static_cast<int>(LogLevel::Info)};
QMutex g_mutex;
std::function<void(const QByteArray&)> g_sink;

const char* levelName(LogLevel l) {
    switch (l) {
    case LogLevel::Debug: return "debug";
    case LogLevel::Info: return "info";
    case LogLevel::Warn: return "warn";
    case LogLevel::Error: return "error";
    }
    return "info";
}

void qtHandler(QtMsgType type, const QMessageLogContext&, const QString& msg) {
    LogLevel l = LogLevel::Info;
    switch (type) {
    case QtDebugMsg: l = LogLevel::Debug; break;
    case QtInfoMsg: l = LogLevel::Info; break;
    case QtWarningMsg: l = LogLevel::Warn; break;
    case QtCriticalMsg:
    case QtFatalMsg: l = LogLevel::Error; break;
    }
    Log::write(l, "qt", {{QStringLiteral("msg"), msg}});
}
}  // namespace

void Log::setLevel(LogLevel l) { g_level.store(static_cast<int>(l)); }
LogLevel Log::level() { return static_cast<LogLevel>(g_level.load()); }

bool Log::parseLevel(const QString& s, LogLevel* out) {
    const QString v = s.trimmed().toLower();
    if (v == QLatin1String("debug")) *out = LogLevel::Debug;
    else if (v == QLatin1String("info")) *out = LogLevel::Info;
    else if (v == QLatin1String("warn") || v == QLatin1String("warning")) *out = LogLevel::Warn;
    else if (v == QLatin1String("error")) *out = LogLevel::Error;
    else return false;
    return true;
}

void Log::write(LogLevel l, const char* event, const QJsonObject& fields) {
    if (static_cast<int>(l) < g_level.load()) return;
    QJsonObject o = fields;
    o.insert(QStringLiteral("ts"),
             QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    o.insert(QStringLiteral("level"), QLatin1String(levelName(l)));
    o.insert(QStringLiteral("event"), QLatin1String(event));
    QByteArray line = QJsonDocument(o).toJson(QJsonDocument::Compact);
    QMutexLocker lock(&g_mutex);
    if (g_sink) {
        g_sink(line);
    } else {
        line.append('\n');
        fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stderr);
        fflush(stderr);
    }
}

void Log::setSink(std::function<void(const QByteArray&)> sink) {
    QMutexLocker lock(&g_mutex);
    g_sink = std::move(sink);
}

void Log::installQtMessageHandler() { qInstallMessageHandler(qtHandler); }

}  // namespace bcs
