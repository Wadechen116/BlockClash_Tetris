#include "Outbox.h"
#include "Common.h"
#include "Log.h"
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

SettlementOutbox::SettlementOutbox(INestClient* nest, QString spoolDir, QObject* parent)
    : QObject(parent), nest_(nest), dir_(std::move(spoolDir)), timer_(new QTimer(this)) {
    timer_->setInterval(500);
    connect(timer_, &QTimer::timeout, this, &SettlementOutbox::pump);
    timer_->start();
}

QString SettlementOutbox::pathFor(const QString& matchId) const { return dir_ + QLatin1Char('/') + matchId + QStringLiteral(".json"); }

int SettlementOutbox::unspooled() const {
    int n = 0;
    for (const auto& kv : items_) n += kv.second.onDisk ? 0 : 1;
    return n;
}

bool SettlementOutbox::init(QString* err) {
    if (dir_.isEmpty()) return true;
    if (!QDir().mkpath(dir_)) { *err = QStringLiteral("cannot create spool dir %1").arg(dir_); return false; }
    static const QRegularExpression re(QStringLiteral("^m_[0-9a-f]{32}\\.json$"));
    for (const QString& f : QDir(dir_).entryList(QDir::Files)) {
        if (!re.match(f).hasMatch()) continue;
        QFile file(dir_ + QLatin1Char('/') + f);
        if (!file.open(QIODevice::ReadOnly)) { logError("outbox_unreadable", {{QStringLiteral("file"), f}}); continue; }
        const QJsonDocument d = QJsonDocument::fromJson(file.readAll());
        const QJsonObject o = d.object();
        if (!d.isObject() || !o.value(QStringLiteral("results")).isArray()) {   // incl. pre-contract spool files
            logError("outbox_corrupt", {{QStringLiteral("file"), f}});
            continue;
        }
        Item& it = items_[f.chopped(5)];
        it.body = o;
        it.onDisk = true;
    }
    if (!items_.empty()) logInfo("outbox_loaded", {{QStringLiteral("pending"), pending()}});
    return true;
}

bool SettlementOutbox::writeFile(const QString& matchId, const QJsonObject& s) {
    if (dir_.isEmpty() || failWritesForTest) return false;
    QSaveFile f(pathFor(matchId));
    if (!f.open(QIODevice::WriteOnly)) return false;
    const QByteArray data = QJsonDocument(s).toJson(QJsonDocument::Compact);
    if (f.write(data) != data.size() || !f.flush()) { f.cancelWriting(); return false; }
#ifdef Q_OS_WIN
    if (_commit(f.handle()) != 0) { f.cancelWriting(); return false; }
#else
    if (::fsync(f.handle()) != 0) { f.cancelWriting(); return false; }
#endif
    return f.commit();
}

bool SettlementOutbox::enqueue(const QString& matchId, const QJsonObject& s) {
    Item& it = items_[matchId];   // in memory first: a write failure must never lose the result
    it.body = s;
    it.onDisk = writeFile(matchId, s);
    if (!it.onDisk) {
        ++writeFailures_;
        logError("outbox_write_failed", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("durable"), false}});
    }
    const bool durable = it.onDisk;
    send(matchId);
    return durable;
}

void SettlementOutbox::flushNow() {
    for (auto& kv : items_) kv.second.nextMs = 0;
    pump();
}

void SettlementOutbox::pump() {
    const qint64 now = nowMs();
    QStringList due;
    for (auto& kv : items_) {
        if (!kv.second.onDisk && !kv.second.inFlight) {
            kv.second.onDisk = writeFile(kv.first, kv.second.body);   // keep retrying the spool
            if (kv.second.onDisk) logInfo("outbox_spooled_late", {{QStringLiteral("matchId"), kv.first}});
        }
        if (!kv.second.inFlight && kv.second.nextMs <= now) due << kv.first;
    }
    for (const QString& id : due) send(id);
}

void SettlementOutbox::send(const QString& matchId) {
    auto it = items_.find(matchId);
    if (it == items_.end() || it->second.inFlight) return;
    it->second.inFlight = true;
    QPointer<SettlementOutbox> self(this);
    nest_->settleMatch(it->second.body, [self, matchId](const NestResult& r) {
        if (!self) return;
        auto i = self->items_.find(matchId);
        if (i == self->items_.end()) return;
        i->second.inFlight = false;
        // 2xx = settled; 4xx other than 408/429 = permanent rejection (kept on disk as .rejected for ops)
        const bool permanent = !r.ok && r.httpStatus >= 400 && r.httpStatus < 500 && r.httpStatus != 408 && r.httpStatus != 429;
        if (r.ok || permanent) {
            const bool onDisk = i->second.onDisk;
            if (!self->dir_.isEmpty() && onDisk) {
                const QString p = self->pathFor(matchId);
                if (permanent) QFile::rename(p, p + QStringLiteral(".rejected"));
                else QFile::remove(p);
            }
            self->items_.erase(i);
            if (permanent) {
                logError("settlement_rejected", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("status"), r.httpStatus},
                                                 {QStringLiteral("code"), r.upstreamCode}});
                if (self->onRejected) self->onRejected(matchId, r.upstreamCode);
            } else {
                ++self->delivered_;
                if (self->onSettled) self->onSettled(matchId, r.body);
            }
            return;
        }
        ++self->failures_;
        ++i->second.attempts;
        const qint64 backoff = std::min<qint64>(60000, 1000LL << std::min(i->second.attempts, 6));
        i->second.nextMs = nowMs() + backoff;
        logWarn("settlement_retry", {{QStringLiteral("matchId"), matchId}, {QStringLiteral("attempts"), i->second.attempts},
                                     {QStringLiteral("backoffMs"), backoff}});
    });
}

}  // namespace bcs
