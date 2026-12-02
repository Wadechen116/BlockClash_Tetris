// Online item reservations, worker side (backend/ONLINE_RESERVATIONS_V1.md). Gated by
// Config::itemReservations (default off: the legacy /items/consume + /matches/settle path runs).
//
// Lifecycle per match (one entry per matchId, durable record <dir>/<matchId>.json):
//   reserving --reserve 200 (validated)--> reserved --match end--> commit --200--> done
//        |                                    |                      (byte-identical retries;
//        +--failure/unknown--> release        +--abort/shutdown--> release   GET reconcile first)
// * The record is written (QSaveFile + fsync) BEFORE each request it describes, so a crash at
//   any point leaves enough on disk to reconcile: on restart every record is first reconciled with
//   GET /:matchId/reservation, never guessed. A record still "reserving"/"reserved" after a
//   restart has no durable final outcome -> release(worker_restart).
// * Item uses are appended to <dir>/<matchId>.uses.jsonl and fsynced before the effect is applied
//   (appendUse); a failed write rejects the use.
// * A durable commit always wins: release() for a match whose commit is queued is ignored, and a
//   commit is never converted into a release (no speculative release races the commit).
// * Permanent errors (409/400/404/413) end the entry; the record is kept as .rejected for ops.
#pragma once
#include "ItemRulesDoc.h"
#include "NestClient.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <functional>
#include <map>

class QTimer;

namespace bcs {

constexpr int kReservationDeadlineSec = 1800;      // backend: creation + 1800 s, never extended
constexpr int kReservationMaxMatchSec = 900;       // worker limit on reserved games
constexpr int kReservationSettleMarginSec = 600;   // must fit strictly inside the deadline

// Startup gate (ONLINE_RESERVATIONS_V1 "Reserve"): empty when compatible.
QString reservationGateError(int matchMaxSeconds, const QString& spoolDir);

// Reservation slots are rules-document indexes 0..7: a rules document with more than 8 items
// cannot be represented and is refused for reservation-mode matches. Empty when OK.
QString reservationRulesError(const ItemRulesBinding& rules);

bool durableWriteFile(const QString& path, const QByteArray& data);   // temp + flush + fsync + rename
bool durableAppend(const QString& path, const QByteArray& line);      // append + flush + fsync

class ReservationManager : public QObject {
    Q_OBJECT
public:
    enum class Phase { Reserving, Reserved, Commit, Release };
    using ReserveCb = std::function<void(bool ok, const QString& why)>;

    ReservationManager(INestClient* nest, QString dir, QString workerId, int matchMaxSeconds, QObject* parent = nullptr);
    bool init(QString* err);   // creates dir, loads records, starts GET reconciliation
    const QString& workerId() const { return workerId_; }

    // Persists the record, then POST /reserve. cb(true) only for a validated, fresh response
    // (state reserved, same canonical players, expiresAt leaves match + settlement margin).
    // Failures release (start_failed) when anything may be held.
    void reserve(const QJsonObject& request, ReserveCb cb);
    // Durable use journal; false = not durable -> caller must reject the use.
    bool appendUse(const QString& matchId, const QJsonObject& event);
    // Final commit {matchId,results,uses}: serialized + bounds-checked (<= 2 MiB, <= 7920 uses)
    // before enqueueing. False = envelope invalid (caller releases).
    bool commit(const QString& matchId, const QJsonArray& results, const QJsonArray& uses);
    // Release with reason; ignored when a commit is queued for the match.
    void release(const QString& matchId, const QString& reason);

    bool has(const QString& matchId) const { return entries_.count(matchId) > 0; }
    int pending() const { return static_cast<int>(entries_.size()); }
    int unspooled() const;
    bool phaseOf(const QString& matchId, Phase* out) const;
    void flushNow();

    std::function<void(const QString& matchId, const QJsonObject& response)> onSettled;
    std::function<void(const QString& matchId, const QString& code)> onRejected;

    // test hooks
    bool failJournalWritesForTest = false;
    bool failRecordWritesForTest = false;
    int reserveRetries = 2;
    int reserveRetryDelayMs = 300;
    qint64 reserveRetryBudgetMs = 5000;   // max single Retry-After wait before a match start; larger -> start fails
    int baseBackoffMs = 1000;

private:
    struct Entry {
        Phase phase = Phase::Reserving;
        QJsonObject reserveBody;
        QByteArray commitBody;
        QString releaseReason, pendingReleaseReason;
        ReserveCb reserveCb;
        bool needsReconcile = false, inFlight = false, onDisk = false;
        int attempts = 0, reserveAttempts = 0;
        qint64 nextMs = 0;
    };
    void pump();
    void send(const QString& matchId);
    void sendReserve(const QString& matchId);
    void onReserveReply(const QString& matchId, const NestResult& r);
    void onReconciled(const QString& matchId, const NestResult& r);
    void onFinalReply(const QString& matchId, const NestResult& r);
    void startRelease(const QString& matchId, const QString& reason);
    void retryLater(Entry& e, const NestResult& r, bool reconcile);
    void finish(const QString& matchId, bool rejected, const QString& code, const QJsonObject* settled);
    bool writeRecord(const QString& matchId, Entry& e);
    QString recordPath(const QString& matchId) const;
    QString journalPath(const QString& matchId) const;
    INestClient* nest_;
    QString dir_, workerId_;
    int matchMaxSeconds_;
    std::map<QString, Entry> entries_;
    QTimer* timer_;
};

}  // namespace bcs
