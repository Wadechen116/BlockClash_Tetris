#include "Presence.h"
#include "Log.h"
#include <QJsonArray>
#include <QPointer>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <map>

namespace bcs {

PresenceReporter::PresenceReporter(INestClient* nest, std::function<PresenceSnapshot()> source, int intervalMs,
                                   int debounceMs, int timeoutMs, QObject* parent)
    : QObject(parent), nest_(nest), source_(std::move(source)), periodic_(new QTimer(this)), debounce_(new QTimer(this)),
      timeoutMs_(std::max(100, timeoutMs)), serverId_(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    periodic_->setInterval(std::max(100, intervalMs));
    debounce_->setSingleShot(true);
    debounce_->setInterval(std::max(0, debounceMs));
    connect(periodic_, &QTimer::timeout, this, &PresenceReporter::reportNow);
    connect(debounce_, &QTimer::timeout, this, &PresenceReporter::reportNow);
}

void PresenceReporter::start() {
    if (stopped_) return;
    periodic_->start();
    reportNow();
}

void PresenceReporter::markDirty() {
    // Not restarted by further changes: a burst of logins reports once, at most debounceMs late.
    if (!stopped_ && !debounce_->isActive()) debounce_->start();
}

QJsonObject PresenceReporter::buildBody(const QString& serverId, qint64 sequence, const PresenceSnapshot& s) {
    std::map<QString, QString> uniq;   // sorted, one row per account (match > queue > lobby)
    auto rank = [](const QString& st) { return st == QLatin1String("match") ? 2 : st == QLatin1String("queue") ? 1 : 0; };
    for (const auto& p : s.players) {
        auto it = uniq.find(p.first);
        if (it == uniq.end()) uniq.emplace(p.first, p.second);
        else if (rank(p.second) > rank(it->second)) it->second = p.second;
    }
    if (uniq.size() > static_cast<size_t>(kMaxPlayers) || s.connections > kMaxConnections) return {};
    QJsonArray players;
    for (const auto& kv : uniq) {
        players.append(QJsonObject{{QStringLiteral("playerId"), kv.first}, {QStringLiteral("state"), kv.second}});
    }
    const qint64 conns = std::max<qint64>(s.connections, players.size());
    return QJsonObject{{QStringLiteral("serverId"), serverId}, {QStringLiteral("sequence"), sequence},
                       {QStringLiteral("connections"), conns}, {QStringLiteral("players"), players}};
}

void PresenceReporter::reportNow() {
    if (stopped_) return;
    if (inFlight_) { again_ = true; return; }   // single flight: coalesce
    debounce_->stop();
    const PresenceSnapshot snap = source_ ? source_() : PresenceSnapshot();
    QJsonObject body = buildBody(serverId_, 0, snap);
    if (body.isEmpty()) {
        // Over capacity: do not send (no sequence consumed). The lease expires and the backend
        // shows this worker as unknown, which is honest; reporting a truncated set is not.
        ++oversized_;
        if (!degraded_)
            logWarn("presence_snapshot_oversized", {{QStringLiteral("players"), static_cast<qint64>(snap.players.size())},
                                                   {QStringLiteral("connections"), snap.connections},
                                                   {QStringLiteral("maxPlayers"), kMaxPlayers},
                                                   {QStringLiteral("maxConnections"), kMaxConnections}});
        degraded_ = true;
        return;
    }
    if (degraded_) { degraded_ = false; logInfo("presence_snapshot_within_limits", {}); }
    if (seq_ >= kMaxSafeSequence - 1) {   // keep sequence a JS safe integer: start a new stream
        serverId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        seq_ = 0;
        retrySame_ = false;
    }
    body.remove(QStringLiteral("sequence"));
    body.remove(QStringLiteral("serverId"));
    if (!(retrySame_ && body == lastContent_) || seq_ == 0) ++seq_;   // new snapshot -> new sequence
    retrySame_ = false;
    lastContent_ = body;
    body.insert(QStringLiteral("serverId"), serverId_);
    body.insert(QStringLiteral("sequence"), seq_);
    send(body);
}

void PresenceReporter::send(const QJsonObject& body) {
    inFlight_ = true;
    ++sent_;
    const quint64 gen = ++gen_;
    QPointer<PresenceReporter> self(this);
    // Watchdog: the HTTP client has its own transfer timeout; this guards any client that never
    // answers, so a hung request can never block later snapshots.
    QTimer::singleShot(timeoutMs_ + 250, this, [this, gen]() {
        if (gen != gen_ || !inFlight_) return;
        onReply(gen, {}, NestResult{false, 0, QStringLiteral("upstream_unavailable"), QStringLiteral("timeout"), {}});
    });
    nest_->presenceHeartbeat(body, [self, gen, body](const NestResult& r) {
        if (self) self->onReply(gen, body, r);
    });
}

void PresenceReporter::onReply(quint64 gen, const QJsonObject& body, const NestResult& r) {
    if (gen != gen_ || !inFlight_) return;   // late reply after watchdog / superseded
    inFlight_ = false;
    const qint64 seq = body.isEmpty() ? seq_ : static_cast<qint64>(body.value(QStringLiteral("sequence")).toDouble());
    const bool ackOk = r.ok && r.body.value(QStringLiteral("serverId")).toString() == serverId_ &&
                       static_cast<qint64>(r.body.value(QStringLiteral("sequence")).toDouble()) == seq;
    if (ackOk) {
        ++acked_;
        lastAck_ = r.body;
        if (failing_ || acked_ == 1)
            logInfo("presence_ok", {{QStringLiteral("sequence"), seq},
                                    {QStringLiteral("players"), body.value(QStringLiteral("players")).toArray().size()}});
        failing_ = false;
    } else {
        ++failures_;
        // 4xx (409 sequence conflict/outdated, 400) is definitive: the next snapshot takes a new
        // sequence. Transport/5xx/timeout is an unknown outcome: retry the same content, same seq.
        retrySame_ = !(r.httpStatus >= 400 && r.httpStatus < 500);
        if (!failing_)
            logWarn("presence_report_failed", {{QStringLiteral("sequence"), seq}, {QStringLiteral("status"), r.httpStatus},
                                               {QStringLiteral("code"), r.upstreamCode}});
        failing_ = true;
    }
    if (again_ && !stopped_) { again_ = false; markDirty(); }
}

void PresenceReporter::stop(bool sendFinalEmpty) {
    if (stopped_) return;
    stopped_ = true;
    periodic_->stop();
    debounce_->stop();
    ++gen_;              // ignore any outstanding reply
    inFlight_ = false;
    if (!sendFinalEmpty) return;
    if (seq_ >= kMaxSafeSequence - 1) { serverId_ = QUuid::createUuid().toString(QUuid::WithoutBraces); seq_ = 0; }
    const QJsonObject body = buildBody(serverId_, ++seq_, PresenceSnapshot());
    ++sent_;
    nest_->presenceHeartbeat(body, [](const NestResult&) {});   // fire and forget; TTL covers loss
}

}  // namespace bcs
