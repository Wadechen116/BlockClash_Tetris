// Live-presence producer: periodically reports this worker's authenticated, actually-connected
// players to the business backend (POST /internal/v1/presence/heartbeat; contract in
// server/docs/NEST_CONTRACT.md). The backend keeps a 30 s lease per serverId, so a crashed
// worker simply expires; graceful shutdown may post one final empty snapshot (never awaited).
//
// Rules implemented here (shared memory 043):
//  * serverId: random v4 UUID per process; sequence: +1 for every NEW snapshot, the same
//    sequence only when retrying the identical snapshot after an unknown outcome.
//  * At most one report in flight; a watchdog frees the slot after timeoutMs (late replies are
//    ignored), so requests never pile up. Changes arriving meanwhile coalesce into one follow-up.
//  * Periodic report every intervalMs (default 5 s) + debounced report after state changes
//    (markDirty); never per game tick.
//  * Never logs the bearer key or the player list (only sequence / counts / status codes).
#pragma once
#include "NestClient.h"
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <functional>
#include <utility>
#include <vector>

class QTimer;

namespace bcs {

struct PresenceSnapshot {
    int connections = 0;                                   // raw sockets (authenticated or not)
    std::vector<std::pair<QString, QString>> players;      // {playerId, "lobby"|"queue"|"match"}
};

class PresenceReporter : public QObject {
    Q_OBJECT
public:
    static constexpr int kMaxPlayers = 10000;
    static constexpr int kMaxConnections = 100000;

    PresenceReporter(INestClient* nest, std::function<PresenceSnapshot()> source, int intervalMs, int debounceMs,
                     int timeoutMs, QObject* parent = nullptr);
    void start();                       // first report immediately, then every intervalMs
    void markDirty();                   // something changed: report within debounceMs
    void reportNow();                   // test hook / internal: report (or coalesce if one is in flight)
    // Stops all timers. With sendFinalEmpty a last empty snapshot (new sequence) is posted and
    // not awaited. Idempotent.
    void stop(bool sendFinalEmpty);

    const QString& serverId() const { return serverId_; }
    qint64 sequence() const { return seq_; }
    bool inFlight() const { return inFlight_; }
    int acked() const { return acked_; }
    int failures() const { return failures_; }
    int sent() const { return sent_; }
    const QJsonObject& lastAck() const { return lastAck_; }
    // True while the live snapshot exceeds the contract limits: nothing is reported (the backend
    // lease expires -> "unknown") instead of a silently truncated, under-counted snapshot.
    bool degraded() const { return degraded_; }
    int oversizedSkips() const { return oversized_; }
    // Test hook: pretend the sequence is about to reach the JS safe-integer limit.
    void setSequenceForTest(qint64 seq) { seq_ = seq; }
    static constexpr qint64 kMaxSafeSequence = 9007199254740991LL;   // Number.MAX_SAFE_INTEGER

    // Builds the wire body from a snapshot: dedups players, sorts by id, connections >= players.
    // Fail-closed: returns an EMPTY object when the snapshot exceeds the contract limits
    // (unique players > 10000 or connections > 100000); it never truncates.
    static QJsonObject buildBody(const QString& serverId, qint64 sequence, const PresenceSnapshot& s);

private:
    void send(const QJsonObject& body);
    void onReply(quint64 gen, const QJsonObject& body, const NestResult& r);

    INestClient* nest_;
    std::function<PresenceSnapshot()> source_;
    QTimer* periodic_;
    QTimer* debounce_;
    int timeoutMs_;
    QString serverId_;
    qint64 seq_ = 0;
    QJsonObject lastContent_;           // body of the last sent snapshot without sequence/serverId
    bool retrySame_ = false;            // last outcome unknown: identical content reuses seq_
    bool inFlight_ = false, again_ = false, stopped_ = false, failing_ = false, degraded_ = false;
    quint64 gen_ = 0;
    int acked_ = 0, failures_ = 0, sent_ = 0, oversized_ = 0;
    QJsonObject lastAck_;
};

}  // namespace bcs
