// Structured JSON-lines logging (one object per line on stderr or a test sink).
#pragma once
#include <QJsonObject>
#include <QString>
#include <functional>

namespace bcs {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

class Log {
public:
    static void setLevel(LogLevel l);
    static LogLevel level();
    static bool parseLevel(const QString& s, LogLevel* out);
    static void write(LogLevel l, const char* event, const QJsonObject& fields = {});
    static void setSink(std::function<void(const QByteArray&)> sink);  // nullptr -> stderr
    static void installQtMessageHandler();                             // route qDebug/qWarning
};

inline void logDebug(const char* e, const QJsonObject& f = {}) { Log::write(LogLevel::Debug, e, f); }
inline void logInfo(const char* e, const QJsonObject& f = {}) { Log::write(LogLevel::Info, e, f); }
inline void logWarn(const char* e, const QJsonObject& f = {}) { Log::write(LogLevel::Warn, e, f); }
inline void logError(const char* e, const QJsonObject& f = {}) { Log::write(LogLevel::Error, e, f); }

}  // namespace bcs
