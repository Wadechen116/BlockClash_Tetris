// Durable outbox for match settlements (POST /internal/v1/matches/settle {matchId, results}).
// Each settlement is written to <spoolDir>/<matchId>.json (QSaveFile: temp file, write, flush,
// fsync, atomic rename) before it is sent, and retried with exponential backoff until the backend
// answers 2xx (settlement is idempotent by matchId) or a permanent 4xx.
// A disk failure never drops a result: the settlement stays in memory as "unspooled", writing is
// retried on every pump, delivery still proceeds, and degraded() reports it for /healthz and
// metrics. Nothing is ever reported as durable unless the file commit succeeded.
#pragma once
#include "NestClient.h"
#include <QObject>
#include <QString>
#include <functional>
#include <map>

class QTimer;

namespace bcs {

class SettlementOutbox : public QObject {
    Q_OBJECT
public:
    SettlementOutbox(INestClient* nest, QString spoolDir, QObject* parent = nullptr);
    bool init(QString* err);                     // creates dir, loads pending files
    // Returns true only when the settlement is durably on disk (or no spool is configured: false).
    bool enqueue(const QString& matchId, const QJsonObject& settlement);
    int pending() const { return static_cast<int>(items_.size()); }
    int unspooled() const;                       // pending items that are NOT on disk
    bool degraded() const { return unspooled() > 0; }
    qint64 delivered() const { return delivered_; }
    qint64 failures() const { return failures_; }
    qint64 writeFailures() const { return writeFailures_; }
    void flushNow();                             // retry everything immediately
    // Backend-confirmed outcome (response body {matchId, results:[{playerId,coins,mmrDelta}]}).
    std::function<void(const QString& matchId, const QJsonObject& response)> onSettled;
    std::function<void(const QString& matchId, const QString& code)> onRejected;
    // test hook: force spool writes to fail
    bool failWritesForTest = false;

private:
    struct Item { QJsonObject body; int attempts = 0; qint64 nextMs = 0; bool inFlight = false; bool onDisk = false; };
    void pump();
    void send(const QString& matchId);
    bool writeFile(const QString& matchId, const QJsonObject& body);
    QString pathFor(const QString& matchId) const;
    INestClient* nest_;
    QString dir_;
    std::map<QString, Item> items_;
    QTimer* timer_;
    qint64 delivered_ = 0, failures_ = 0, writeFailures_ = 0;
};

}  // namespace bcs
