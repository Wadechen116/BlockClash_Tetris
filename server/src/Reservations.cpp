#include "Reservations.h"
#include "Common.h"
#include "Log.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <algorithm>
#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

namespace bcs {

namespace {
bool syncHandle(int fd) {
#ifdef Q_OS_WIN
    return _commit(fd) == 0;
#else
    return ::fsync(fd) == 0;
#endif
}
const char* phaseName(ReservationManager::Phase p) {
    switch (p) {
    case ReservationManager::Phase::Reserving: return "reserving";
    case ReservationManager::Phase::Reserved: return "reserved";
    case ReservationManager::Phase::Commit: return "commit";
    case ReservationManager::Phase::Release: return "release";
    }
    return "?";
}
bool transient(const NestResult& r) { return r.httpStatus == 0 || r.httpStatus >= 500 || r.httpStatus == 429 || r.httpStatus == 408; }
// Canonical players for comparison with the reserve echo: item slots sorted, player order kept.
QJsonArray canonicalPlayers(const QJsonArray& players) {
    QJsonArray out;
    for (const auto& pv : players) {
        QJsonObject p = pv.toObject();
        std::vector<QJsonObject> items;
        for (const auto& iv : p.value(QStringLiteral("items")).toArray()) items.push_back(iv.toObject());
        std::sort(items.begin(), items.end(), [](const QJsonObject& a, const QJsonObject& b) {
            return a.value(QStringLiteral("slot")).toInteger() < b.value(QStringLiteral("slot")).toInteger();
        });
        QJsonArray sorted;
        for (const auto& i : items) sorted.append(i);
        p.insert(QStringLiteral("items"), sorted);
        out.append(p);
    }
    return out;
}
}  // namespace

QString reservationGateError(int matchMaxSeconds, const QString& spoolDir) {
    if (matchMaxSeconds > kReservationMaxMatchSec)
        return QStringLiteral("item-reservations requires match-max-seconds <= %1 (got %2)").arg(kReservationMaxMatchSec).arg(matchMaxSeconds);
    if (matchMaxSeconds + kReservationSettleMarginSec >= kReservationDeadlineSec)
        return QStringLiteral("item-reservations: match-max-seconds + %1 s settlement margin must be < %2 s reservation deadline")
            .arg(kReservationSettleMarginSec).arg(kReservationDeadlineSec);
    if (spoolDir.trimmed().isEmpty()) return QStringLiteral("item-reservations requires spool-dir (durable use journal + commit outbox)");
    return {};
}

QString reservationRulesError(const ItemRulesBinding& rules) {
    if (rules.items.size() > 8) return QStringLiteral("rules document has %1 items; reservation slots are 0..7").arg(rules.items.size());
    return {};
}

bool durableWriteFile(const QString& path, const QByteArray& data) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    if (f.write(data) != data.size() || !f.flush() || !syncHandle(f.handle())) { f.cancelWriting(); return false; }
    return f.commit();
}

bool durableAppend(const QString& path, const QByteArray& line) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) return false;
    return f.write(line) == line.size() && f.flush() && syncHandle(f.handle());
}

ReservationManager::ReservationManager(INestClient* nest, QString dir, QString workerId, int matchMaxSeconds, QObject* parent)
    : QObject(parent), nest_(nest), dir_(std::move(dir)), workerId_(std::move(workerId)), matchMaxSeconds_(matchMaxSeconds),
      timer_(new QTimer(this)) {
    timer_->setInterval(250);
    connect(timer_, &QTimer::timeout, this, &ReservationManager::pump);
    timer_->start();
}

QString ReservationManager::recordPath(const QString& id) const { return dir_ + QLatin1Char('/') + id + QStringLiteral(".json"); }
QString ReservationManager::journalPath(const QString& id) const { return dir_ + QLatin1Char('/') + id + QStringLiteral(".uses.jsonl"); }

int ReservationManager::unspooled() const {
    int n = 0;
    for (const auto& kv : entries_) n += kv.second.onDisk ? 0 : 1;
    return n;
}

bool ReservationManager::phaseOf(const QString& id, Phase* out) const {
    auto it = entries_.find(id);
    if (it == entries_.end()) return false;
    *out = it->second.phase;
    return true;
}

bool ReservationManager::writeRecord(const QString& id, Entry& e) {
    const QJsonObject rec{{QStringLiteral("v"), 1}, {QStringLiteral("matchId"), id},
                          {QStringLiteral("phase"), QLatin1String(phaseName(e.phase))},
                          {QStringLiteral("reserve"), e.reserveBody},
                          {QStringLiteral("commit"), QString::fromUtf8(e.commitBody)},
                          {QStringLiteral("releaseReason"), e.releaseReason}};
    e.onDisk = !failRecordWritesForTest && durableWriteFile(recordPath(id), QJsonDocument(rec).toJson(QJsonDocument::Compact));
    if (!e.onDisk)
        logError("reservation_record_write_failed", {{QStringLiteral("matchId"), id}, {QStringLiteral("phase"), QLatin1String(phaseName(e.phase))}});
    return e.onDisk;
}

bool ReservationManager::init(QString* err) {
    if (!QDir().mkpath(dir_)) { *err = QStringLiteral("cannot create reservation dir %1").arg(dir_); return false; }
    static const QRegularExpression re(QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\.json$"));
    for (const QString& f : QDir(dir_).entryList(QDir::Files)) {
        if (!re.match(f).hasMatch()) continue;
        QFile file(dir_ + QLatin1Char('/') + f);
        if (!file.open(QIODevice::ReadOnly)) { logError("reservation_record_unreadable", {{QStringLiteral("file"), f}}); continue; }
        const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        const QString id = f.chopped(5);
        const QString phase = o.value(QStringLiteral("phase")).toString();
        if (o.value(QStringLiteral("matchId")).toString() != id || o.value(QStringLiteral("v")).toInt() != 1) {
            logError("reservation_record_corrupt", {{QStringLiteral("file"), f}});
            continue;
        }
        Entry e;
        e.onDisk = true;
        e.needsReconcile = true;   // never guess: GET the authoritative state first
        e.reserveBody = o.value(QStringLiteral("reserve")).toObject();
        if (phase == QLatin1String("commit")) {
            e.phase = Phase::Commit;
            e.commitBody = o.value(QStringLiteral("commit")).toString().toUtf8();   // the exact bytes sent before
        } else if (phase == QLatin1String("release")) {
            e.phase = Phase::Release;
            e.releaseReason = o.value(QStringLiteral("releaseReason")).toString();
        } else {   // reserving / reserved: the match died without a durable final outcome
            e.phase = Phase::Release;
            e.releaseReason = QStringLiteral("worker_restart");
            writeRecord(id, e);
        }
        logInfo("reservation_recovered", {{QStringLiteral("matchId"), id}, {QStringLiteral("phase"), phase},
                                          {QStringLiteral("action"), QLatin1String(phaseName(e.phase))}});
        entries_[id] = e;
    }
    QTimer::singleShot(0, this, &ReservationManager::flushNow);
    return true;
}

void ReservationManager::reserve(const QJsonObject& request, ReserveCb cb) {
    const QString id = request.value(QStringLiteral("matchId")).toString();
    if (entries_.count(id)) { cb(false, QStringLiteral("duplicate_match")); return; }
    Entry& e = entries_[id];
    e.phase = Phase::Reserving;
    e.reserveBody = request;
    e.reserveCb = std::move(cb);
    if (!writeRecord(id, e)) {   // nothing sent yet: nothing can be held
        ReserveCb c = std::move(e.reserveCb);
        entries_.erase(id);
        c(false, QStringLiteral("spool_unwritable"));
        return;
    }
    sendReserve(id);
}

void ReservationManager::sendReserve(const QString& id) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    it->second.inFlight = true;
    ++it->second.reserveAttempts;
    QPointer<ReservationManager> self(this);
    nest_->reserveMatch(it->second.reserveBody, [self, id](const NestResult& r) { if (self) self->onReserveReply(id, r); });
}

void ReservationManager::onReserveReply(const QString& id, const NestResult& r) {
    auto it = entries_.find(id);
    if (it == entries_.end() || it->second.phase != Phase::Reserving) return;
    Entry& e = it->second;
    e.inFlight = false;
    auto failWithRelease = [&](const QString& why) {
        ReserveCb c = std::move(e.reserveCb);
        startRelease(id, QStringLiteral("start_failed"));
        if (c) c(false, why);
    };
    if (r.ok) {
        const QJsonObject b = r.body;
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        const QJsonValue exp = b.value(QStringLiteral("expiresAt"));
        const bool shapeOk = b.value(QStringLiteral("matchId")).toString() == id && b.value(QStringLiteral("state")).toString() == QLatin1String("reserved") &&
                             exp.isDouble() && b.value(QStringLiteral("rules")).isObject() &&
                             b.value(QStringLiteral("players")).toArray() == canonicalPlayers(e.reserveBody.value(QStringLiteral("players")).toArray());
        // an old (replayed) reserve response never authorizes a new game: the remaining window
        // must still hold a full match plus the settlement margin
        const bool fresh = shapeOk && now + matchMaxSeconds_ + kReservationSettleMarginSec < exp.toInteger();
        if (!shapeOk || !fresh) {
            logError("reservation_reserve_unusable", {{QStringLiteral("matchId"), id}, {QStringLiteral("shapeOk"), shapeOk}});
            failWithRelease(shapeOk ? QStringLiteral("reservation_stale") : QStringLiteral("reservation_invalid"));
            return;
        }
        if (!e.pendingReleaseReason.isEmpty()) {   // aborted while the reserve was in flight
            ReserveCb c = std::move(e.reserveCb);
            startRelease(id, e.pendingReleaseReason);
            if (c) c(false, QStringLiteral("aborted"));
            return;
        }
        e.phase = Phase::Reserved;
        if (!writeRecord(id, e)) { failWithRelease(QStringLiteral("spool_unwritable")); return; }
        ReserveCb c = std::move(e.reserveCb);
        if (c) c(true, {});
        return;
    }
    if (r.httpStatus == 503 && r.upstreamCode == QLatin1String("reservations_disabled")) {
        // definitive: admission is off, nothing was created; never downgrade to /items/consume
        logWarn("reservation_refused", {{QStringLiteral("matchId"), id}, {QStringLiteral("status"), r.httpStatus},
                                        {QStringLiteral("code"), r.upstreamCode}});
        ReserveCb c = std::move(e.reserveCb);
        finish(id, false, r.upstreamCode, nullptr);
        if (c) c(false, r.upstreamCode);
        return;
    }
    if (transient(r)) {   // unknown outcome: retry the SAME request; give up -> release (404 = nothing held)
        // Never resend before Retry-After (Codex msg 079). A hint longer than the pre-start budget
        // fails the start (release start_failed) instead of being shortened.
        const qint64 hintMs = r.retryAfterSec > 0 ? qint64(r.retryAfterSec) * 1000LL : 0;
        if (e.reserveAttempts <= reserveRetries && e.pendingReleaseReason.isEmpty() && hintMs <= reserveRetryBudgetMs) {
            QPointer<ReservationManager> self(this);
            const int delay = static_cast<int>(std::max<qint64>(reserveRetryDelayMs, hintMs));
            QTimer::singleShot(delay, this, [self, id]() { if (self) self->sendReserve(id); });
            return;
        }
        failWithRelease(QStringLiteral("reservation_unavailable"));
        return;
    }
    // definitive rejection (inventory_insufficient, item_unavailable, invalid_request,
    // idempotency_conflict): nothing of ours is held, so nothing is released.
    logWarn("reservation_refused", {{QStringLiteral("matchId"), id}, {QStringLiteral("status"), r.httpStatus},
                                    {QStringLiteral("code"), r.upstreamCode}});
    ReserveCb c = std::move(e.reserveCb);
    finish(id, false, r.upstreamCode, nullptr);
    if (c) c(false, r.upstreamCode.isEmpty() ? QStringLiteral("reservation_refused") : r.upstreamCode);
}

bool ReservationManager::appendUse(const QString& id, const QJsonObject& event) {
    auto it = entries_.find(id);
    if (it == entries_.end() || it->second.phase != Phase::Reserved || failJournalWritesForTest) return false;
    return durableAppend(journalPath(id), QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n');
}

bool ReservationManager::commit(const QString& id, const QJsonArray& results, const QJsonArray& uses) {
    auto it = entries_.find(id);
    if (it == entries_.end() || it->second.phase != Phase::Reserved) return false;
    const QJsonObject body{{QStringLiteral("matchId"), id}, {QStringLiteral("results"), results}, {QStringLiteral("uses"), uses}};
    const QByteArray bytes = QJsonDocument(body).toJson(QJsonDocument::Compact);
    if (uses.size() > kCommitMaxUses || bytes.size() > kCommitMaxBodyBytes) {
        logError("reservation_commit_too_large", {{QStringLiteral("matchId"), id}, {QStringLiteral("uses"), uses.size()},
                                                  {QStringLiteral("bytes"), bytes.size()}});
        return false;
    }
    Entry& e = it->second;
    e.phase = Phase::Commit;
    e.commitBody = bytes;
    e.attempts = 0;
    e.nextMs = 0;
    writeRecord(id, e);   // not durable -> held in memory, unspooled() reports it; delivery proceeds
    send(id);
    return true;
}

void ReservationManager::release(const QString& id, const QString& reason) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    Entry& e = it->second;
    switch (e.phase) {
    case Phase::Commit:   // the durable final commit always wins
        logWarn("reservation_release_ignored_commit_pending", {{QStringLiteral("matchId"), id}, {QStringLiteral("reason"), reason}});
        return;
    case Phase::Release: return;
    case Phase::Reserving: e.pendingReleaseReason = reason; return;
    case Phase::Reserved: startRelease(id, reason); return;
    }
}

void ReservationManager::startRelease(const QString& id, const QString& reason) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    Entry& e = it->second;
    e.phase = Phase::Release;
    e.releaseReason = reason;
    e.attempts = 0;
    e.nextMs = 0;
    e.reserveCb = nullptr;
    writeRecord(id, e);
    send(id);
}

void ReservationManager::flushNow() {
    for (auto& kv : entries_) kv.second.nextMs = 0;
    pump();
}

void ReservationManager::pump() {
    const qint64 now = nowMs();
    QStringList due;
    for (int pass = 0; pass < 2; ++pass)   // commits first: they always take priority
        for (auto& kv : entries_) {
            Entry& e = kv.second;
            const bool want = pass == 0 ? e.phase == Phase::Commit : e.phase == Phase::Release;
            if (!want || e.inFlight || e.nextMs > now) continue;
            if (!e.onDisk) writeRecord(kv.first, e);   // keep retrying the spool
            due << kv.first;
        }
    for (const QString& id : due) send(id);
}

void ReservationManager::send(const QString& id) {
    auto it = entries_.find(id);
    if (it == entries_.end() || it->second.inFlight) return;
    Entry& e = it->second;
    if (e.phase != Phase::Commit && e.phase != Phase::Release) return;
    e.inFlight = true;
    QPointer<ReservationManager> self(this);
    if (e.needsReconcile) {
        nest_->getReservation(id, [self, id](const NestResult& r) { if (self) self->onReconciled(id, r); });
        return;
    }
    if (e.phase == Phase::Commit)
        nest_->commitMatch(e.commitBody, [self, id](const NestResult& r) { if (self) self->onFinalReply(id, r); });
    else
        nest_->releaseMatch(QJsonObject{{QStringLiteral("matchId"), id}, {QStringLiteral("reason"), e.releaseReason}},
                            [self, id](const NestResult& r) { if (self) self->onFinalReply(id, r); });
}

void ReservationManager::retryLater(Entry& e, const NestResult& r, bool reconcile) {
    ++e.attempts;
    e.needsReconcile = e.needsReconcile || reconcile;
    qint64 backoff = std::min<qint64>(60000, static_cast<qint64>(baseBackoffMs) << std::min(e.attempts - 1, 6));
    // Never resend before Retry-After (Codex msg 079); the record stays durably pending meanwhile.
    if (r.retryAfterSec > 0) backoff = std::max<qint64>(backoff, qint64(r.retryAfterSec) * 1000LL);
    e.nextMs = nowMs() + backoff;
}

void ReservationManager::onReconciled(const QString& id, const NestResult& r) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    Entry& e = it->second;
    e.inFlight = false;
    const bool isCommit = e.phase == Phase::Commit;
    if (r.ok) {
        const QString state = r.body.value(QStringLiteral("state")).toString();
        const QJsonObject terminal = r.body.value(QStringLiteral("terminal")).toObject();
        logInfo("reservation_reconciled", {{QStringLiteral("matchId"), id}, {QStringLiteral("state"), state},
                                           {QStringLiteral("phase"), QLatin1String(phaseName(e.phase))}});
        if (state == QLatin1String("reserved")) { e.needsReconcile = false; send(id); return; }
        if (state == QLatin1String("settled")) { finish(id, false, {}, isCommit ? &terminal : nullptr); return; }
        if (state == QLatin1String("released") || state == QLatin1String("expired")) {
            finish(id, isCommit, isCommit ? QStringLiteral("reservation_") + state : QString(), nullptr);   // a commit lost to release/expiry
            return;
        }
        retryLater(e, r, true);
        return;
    }
    if (r.httpStatus == 404 && r.upstreamCode == QLatin1String("reservation_not_found")) {
        finish(id, isCommit, isCommit ? r.upstreamCode : QString(), nullptr);   // nothing was ever held
        return;
    }
    if (transient(r)) { retryLater(e, r, true); return; }
    finish(id, true, r.upstreamCode, nullptr);
}

void ReservationManager::onFinalReply(const QString& id, const NestResult& r) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    Entry& e = it->second;
    e.inFlight = false;
    const QString state = r.body.value(QStringLiteral("state")).toString();
    if (e.phase == Phase::Commit) {
        if (r.ok && state == QLatin1String("settled") && r.body.value(QStringLiteral("matchId")).toString() == id) {
            finish(id, false, {}, &r.body);
            return;
        }
        if (r.ok || transient(r)) {   // unexpected body or unknown outcome: reconcile, then retry the same bytes
            logWarn("reservation_commit_retry", {{QStringLiteral("matchId"), id}, {QStringLiteral("status"), r.httpStatus},
                                                 {QStringLiteral("attempts"), e.attempts + 1}});
            // transaction_busy = confirmed rollback; any other 5xx/transport outcome is unknown -> GET first
            retryLater(e, r, r.ok || r.httpStatus == 0 || (r.httpStatus >= 500 && r.upstreamCode != QLatin1String("transaction_busy")));
            return;
        }
        finish(id, true, r.upstreamCode, nullptr);   // 409 expired/closed/conflict, 400, 404, 413: permanent
        return;
    }
    // release
    if (r.ok && (state == QLatin1String("released") || state == QLatin1String("expired"))) { finish(id, false, {}, nullptr); return; }
    if (r.httpStatus == 409 && r.upstreamCode == QLatin1String("reservation_closed")) { finish(id, false, {}, nullptr); return; }
    if (r.httpStatus == 404) { finish(id, false, {}, nullptr); return; }
    if (r.ok || transient(r)) { retryLater(e, r, r.ok || r.httpStatus == 0); return; }
    finish(id, true, r.upstreamCode, nullptr);
}

void ReservationManager::finish(const QString& id, bool rejected, const QString& code, const QJsonObject* settled) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    const bool wasCommit = it->second.phase == Phase::Commit;
    const QString rec = recordPath(id), jr = journalPath(id);
    if (rejected) {
        QFile::remove(rec + QStringLiteral(".rejected"));
        QFile::rename(rec, rec + QStringLiteral(".rejected"));   // kept for diagnostics, never retried
        if (QFile::exists(jr)) { QFile::remove(jr + QStringLiteral(".rejected")); QFile::rename(jr, jr + QStringLiteral(".rejected")); }
        logError("reservation_rejected", {{QStringLiteral("matchId"), id}, {QStringLiteral("code"), code},
                                          {QStringLiteral("phase"), QLatin1String(phaseName(it->second.phase))}});
    } else {
        QFile::remove(rec);
        QFile::remove(jr);
    }
    entries_.erase(it);
    if (settled && onSettled) onSettled(id, *settled);
    else if (rejected && wasCommit && onRejected) onRejected(id, code);
}

}  // namespace bcs
