#include "MatchRoom.h"
#include "Common.h"
#include "Log.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <QUuid>
#include <algorithm>

namespace bcs {
namespace {
std::vector<int> teamsOf(const std::vector<RoomPlayer>& ps) {
    std::vector<int> t;
    for (const auto& p : ps) t.push_back(p.team);
    return t;
}
QByteArray toBytes(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }
}  // namespace


// One process-wide (per thread) PreciseTimer drives every room (I-9). Each room keeps its own
// absolute deadlines (tick k due at k/60 s on its own clock), so the shared 1 ms wake-up only
// decides how soon a due tick is noticed, never how many ticks a match gets. One repeating
// timer replaces one 4 ms timer per room: 100 matches cost 1000 wake-ups/s instead of 25 000,
// and the timer is never re-registered (re-arming a Windows timer per tick measured worse).
class RoomDriver : public QObject {
public:
    static RoomDriver& instance() {
        static thread_local RoomDriver d;
        return d;
    }
    void add(MatchRoom* r) {
        if (std::find(rooms_.begin(), rooms_.end(), r) == rooms_.end()) rooms_.push_back(r);
        if (!timer_.isActive()) timer_.start();
    }
    void remove(MatchRoom* r) {
        rooms_.erase(std::remove(rooms_.begin(), rooms_.end(), r), rooms_.end());
        if (rooms_.empty()) timer_.stop();
    }
private:
    RoomDriver() {
        timer_.setTimerType(Qt::PreciseTimer);
        timer_.setInterval(1);
        connect(&timer_, &QTimer::timeout, this, [this]() {
            // a room may finish (and be removed or deleted) while we iterate: walk a copy and
            // skip rooms no longer registered
            const std::vector<MatchRoom*> snap = rooms_;
            for (MatchRoom* r : snap)
                if (std::find(rooms_.begin(), rooms_.end(), r) != rooms_.end()) r->onTimer();
        });
    }
    QTimer timer_;
    std::vector<MatchRoom*> rooms_;
};

MatchRoom::MatchRoom(QString matchId, QString mode, int teamSize, quint64 seed, std::vector<RoomPlayer> players,
                     RoomConfig cfg, Metrics* metrics, SendFn send, DoneFn done, QObject* parent)
    : QObject(parent), id_(std::move(matchId)), mode_(std::move(mode)), teamSize_(teamSize), seed_(seed),
      players_(std::move(players)), cfg_(cfg), metrics_(metrics), send_(std::move(send)), done_(std::move(done)),
      sim_(seed, teamsOf(players_), cfg.strategy, cfg.loadouts, cfg.rulesVersion),
      replay_(seed, teamsOf(players_), cfg.strategy, cfg.loadouts, cfg.rulesVersion),
      inputs_(players_.size()), connected_(players_.size(), true), forfeited_(players_.size(), false),
      disconnectedAt_(players_.size(), 0), itemBuckets_(players_.size()) {
    for (auto& ib : inputs_) ib.configure(cfg_.inputWindowFrames, cfg_.maxInputsPerSec);
    for (auto& b : itemBuckets_) b.configure(cfg_.maxItemIntentsPerSec, cfg_.maxItemIntentsPerSec);
    if (!sim_.valid()) logError("match_bad_loadout", {{QStringLiteral("matchId"), id_}, {QStringLiteral("error"), sim_.error()}});
}

MatchRoom::~MatchRoom() { RoomDriver::instance().remove(this); }

void MatchRoom::start() {
    startedMs_ = nowMs();
    clock_.start();
    RoomDriver::instance().add(this);
}

int MatchRoom::indexOf(const QString& acc) const {
    for (size_t i = 0; i < players_.size(); ++i)
        if (players_[i].accountId == acc) return static_cast<int>(i);
    return -1;
}

QJsonObject MatchRoom::matchFoundFor(const QString& acc, bool resume) const {
    QJsonArray ps;
    for (const auto& p : players_)
        ps.append(QJsonObject{{QStringLiteral("playerId"), p.accountId}, {QStringLiteral("name"), p.name},
                              {QStringLiteral("team"), p.team}, {QStringLiteral("slot"), p.slot}});
    const int i = indexOf(acc);
    QJsonObject you;
    if (i >= 0)
        you = QJsonObject{{QStringLiteral("playerId"), acc}, {QStringLiteral("team"), players_[static_cast<size_t>(i)].team},
                          {QStringLiteral("slot"), players_[static_cast<size_t>(i)].slot}};
    QJsonObject o{{QStringLiteral("t"), QStringLiteral("match_found")}, {QStringLiteral("matchId"), id_},
                  {QStringLiteral("mode"), mode_}, {QStringLiteral("seed"), QString::number(seed_)},
                  {QStringLiteral("teamSize"), teamSize_}, {QStringLiteral("you"), you}, {QStringLiteral("players"), ps},
                  {QStringLiteral("tickRate"), blockclash::kTicksPerSecond}, {QStringLiteral("frame"), sim_.frame()}};
    if (resume) o.insert(QStringLiteral("resume"), true);
    o.insert(QStringLiteral("rulesVersion"), cfg_.rulesVersion);
    if (!cfg_.rulesDocVersion.isEmpty()) o.insert(QStringLiteral("rulesDocVersion"), cfg_.rulesDocVersion);
    QJsonArray items;
    if (i >= 0 && static_cast<size_t>(i) < cfg_.loadouts.size())
        for (const auto& e : cfg_.loadouts[static_cast<size_t>(i)]) {
            const auto st = sim_.game(i).itemState(e.slot);
            const auto& skus = static_cast<size_t>(i) < cfg_.slotSkus.size() ? cfg_.slotSkus[static_cast<size_t>(i)] : std::map<int, QString>();
            const auto sk = skus.find(e.slot);
            items.append(QJsonObject{{QStringLiteral("slot"), e.slot}, {QStringLiteral("itemId"), e.itemId},
                                     {QStringLiteral("sku"), sk == skus.end() ? QString() : sk->second},
                                     {QStringLiteral("uses"), st.valid ? st.usesLeft : e.uses},
                                     {QStringLiteral("cooldown"), st.valid ? st.cooldownRemaining : 0}});
        }
    o.insert(QStringLiteral("items"), items);
    return o;
}

void MatchRoom::broadcast(const QByteArray& msg) {
    for (size_t i = 0; i < players_.size(); ++i)
        if (connected_[i]) send_(players_[i].accountId, msg);
}

InputBuffer::Result MatchRoom::submitInput(const QString& acc, qint64 frame, qint64 keys) {
    const int i = indexOf(acc);
    if (i < 0 || finished_ || forfeited_[static_cast<size_t>(i)]) return InputBuffer::Result::RejectRewrite;
    const auto r = inputs_[static_cast<size_t>(i)].submit(frame, keys, sim_.frame(), nowMs());
    if (metrics_) {
        if (r == InputBuffer::Result::AcceptedLate) ++metrics_->inputsLate;
        else if (r != InputBuffer::Result::Accepted) ++metrics_->inputsRejected;
    }
    return r;
}

void MatchRoom::setConnected(const QString& acc, bool c) {
    const int i = indexOf(acc);
    if (i < 0 || finished_) return;
    const size_t k = static_cast<size_t>(i);
    connected_[k] = c;
    if (!c) {
        disconnectedAt_[k] = nowMs();
        inputs_[k].clearHeld();  // a dropped client must not keep keys held
    } else {
        disconnectedAt_[k] = 0;
    }
    logInfo(c ? "match_player_reconnected" : "match_player_disconnected",
            {{QStringLiteral("matchId"), id_}, {QStringLiteral("accountId"), acc}, {QStringLiteral("frame"), sim_.frame()}});
}

void MatchRoom::forfeitIndex(int idx) {
    const size_t k = static_cast<size_t>(idx);
    if (forfeited_[k] || finished_) return;
    forfeited_[k] = true;
    replay_.recordForfeit(sim_.frame(), idx);
    sim_.forfeit(idx);
}

void MatchRoom::forfeit(const QString& acc) {
    const int i = indexOf(acc);
    if (i < 0 || finished_) return;
    forfeitIndex(i);
    if (sim_.finished()) end(false, false);
}

QString MatchRoom::queueItemUse(const QString& acc, qint64 frame, int slot, const QString& targetId) {
    if (cfg_.rulesVersion == 0 || (!cfg_.consume && !cfg_.journalUse)) return QStringLiteral("items_disabled");
    const int i = indexOf(acc);
    if (i < 0 || finished_) return QStringLiteral("not_in_match");
    if (!sim_.alive(i)) return QStringLiteral("not_alive");
    if (slot < 0 || slot > 15) return QStringLiteral("no_such_slot");
    if (frame > sim_.frame() + cfg_.inputWindowFrames) return QStringLiteral("stale_frame");
    const size_t k = static_cast<size_t>(i);
    const auto skuIt = k < cfg_.slotSkus.size() ? cfg_.slotSkus[k].find(slot) : std::map<int, QString>::const_iterator();
    if (k >= cfg_.slotSkus.size() || skuIt == cfg_.slotSkus[k].end()) return QStringLiteral("no_such_slot");
    if (slotInFlight_.count({i, slot})) return QStringLiteral("item_pending");
    int target = -1;
    if (!targetId.isEmpty()) {
        target = indexOf(targetId);
        if (target < 0) return QStringLiteral("bad_target");
    }
    // Resolve the concrete target exactly as MatchSim would, so the backend debit is bound to it.
    const blockclash::ItemRules* rules = itemRulesForVersion(cfg_.rulesVersion);
    const auto st = sim_.game(i).itemState(slot);
    const blockclash::ItemDef* def = rules && st.valid ? rules->find(st.itemId) : nullptr;
    if (!def) return QStringLiteral("no_such_slot");
    if (def->target == blockclash::TargetRule::Self) {
        target = i;
    } else if (target < 0) {
        for (int p = 0; p < sim_.players(); ++p)
            if (sim_.teamOf(p) != sim_.teamOf(i) && sim_.alive(p)) { target = p; break; }
        if (target < 0) return QStringLiteral("bad_target");
    }
    // Validate the whole use (uses, cooldown, alive, target rule) on a copy before any debit.
    {
        MatchSim probe = sim_;
        const auto e = probe.useItem(i, slot, target, nullptr);
        if (e != blockclash::ItemUseError::Ok) return itemUseErrorName(e);
    }
    if (!itemBuckets_[k].take(nowMs())) return QStringLiteral("rate_limited");
    if (cfg_.journalUse) {   // reservation mode: no per-use backend debit, never the legacy consume route
        const QString useId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        uses_[useId] = UseBinding{i, slot, target, skuIt->second, UseState::Queued, 0};
        slotInFlight_[{i, slot}] = useId;
        pendingUses_.push_back({sim_.frame(), i, slot, target, useId});
        return {};
    }
    const QString useId = QStringLiteral("%1.p%2.s%3.n%4").arg(id_).arg(i).arg(slot).arg(++useSeq_);
    uses_[useId] = UseBinding{i, slot, target, skuIt->second, UseState::Consuming, 0};
    slotInFlight_[{i, slot}] = useId;
    startConsume(useId);
    return {};
}

void MatchRoom::startConsume(const QString& useId) {
    auto it = uses_.find(useId);
    if (it == uses_.end()) return;
    UseBinding& b = it->second;
    ++b.attempts;
    ItemConsumeRequest rq;
    rq.playerId = players_[static_cast<size_t>(b.player)].accountId;
    rq.sku = b.sku;
    rq.useId = useId;
    rq.matchId = id_;
    rq.targetId = players_[static_cast<size_t>(b.target)].accountId;
    rq.rulesVersion = cfg_.rulesDocVersion;
    QPointer<MatchRoom> self(this);
    cfg_.consume(rq, [self, useId](const NestResult& r) {
        if (self) self->onConsumed(useId, r);
    });
}

void MatchRoom::sendItemError(int player, int slot, const QString& why) {
    if (!connected_[static_cast<size_t>(player)]) return;
    send_(players_[static_cast<size_t>(player)].accountId,
          toBytes({{QStringLiteral("t"), QStringLiteral("error")}, {QStringLiteral("code"), QStringLiteral("item_rejected")},
                   {QStringLiteral("msg"), why}, {QStringLiteral("matchId"), id_},
                   {QStringLiteral("slot"), slot}, {QStringLiteral("frame"), sim_.frame()}}));
}

void MatchRoom::onConsumed(const QString& useId, const NestResult& r) {
    auto it = uses_.find(useId);
    if (it == uses_.end()) return;
    UseBinding& b = it->second;
    if (b.state != UseState::Consuming) {   // replayed / duplicated reply: never re-apply
        logWarn("item_consume_duplicate_reply", {{QStringLiteral("matchId"), id_}, {QStringLiteral("useId"), useId}});
        return;
    }
    if (finished_) {
        b.state = UseState::Failed;
        slotInFlight_.erase({b.player, b.slot});
        if (r.ok) logWarn("item_consumed_after_match_end", {{QStringLiteral("matchId"), id_}, {QStringLiteral("useId"), useId}});
        return;
    }
    if (!r.ok && r.error == QLatin1String("upstream_unavailable") && b.attempts <= cfg_.consumeRetries) {
        QPointer<MatchRoom> self(this);   // same useId: the backend replays a prior success idempotently
        QTimer::singleShot(cfg_.consumeRetryDelayMs, this, [self, useId]() { if (self) self->startConsume(useId); });
        return;
    }
    const bool bodyMatches = r.body.value(QStringLiteral("useId")).toString() == useId &&
                             r.body.value(QStringLiteral("sku")).toString() == b.sku;
    if (!r.ok || !bodyMatches) {
        b.state = UseState::Failed;
        slotInFlight_.erase({b.player, b.slot});
        logWarn("item_consume_failed", {{QStringLiteral("matchId"), id_}, {QStringLiteral("useId"), useId},
                                        {QStringLiteral("code"), r.ok ? QStringLiteral("bad_response") : r.upstreamCode}});
        sendItemError(b.player, b.slot, r.ok ? QStringLiteral("item_unavailable")
                                             : r.error == QLatin1String("not_owned") ? QStringLiteral("no_uses_left")
                                                                                     : QStringLiteral("item_unavailable"));
        return;
    }
    b.state = UseState::Queued;
    pendingUses_.push_back({sim_.frame(), b.player, b.slot, b.target, useId});
}

int MatchRoom::appliedUses() const {
    int n = 0;
    for (const auto& kv : uses_) n += kv.second.state == UseState::Applied ? 1 : 0;
    return n;
}
int MatchRoom::itemUseCount(const QString& useId) const {
    auto it = uses_.find(useId);
    return it != uses_.end() && it->second.state == UseState::Applied ? 1 : 0;
}

void MatchRoom::onTimer() {
    if (finished_) return;
    const qint64 ns = clock_.nsecsElapsed();
    const qint64 due = ns * blockclash::kTicksPerSecond / 1000000000LL - slippedTicks_;
    qint64 behind = due - ticksDone_;
    if (behind <= 0) return;
    if (behind > cfg_.maxCatchUpTicks) {
        // Too far behind (host stall): run a bounded burst and slip the schedule rather than
        // spiralling; clients see a short slowdown instead of a fast-forward.
        const qint64 slip = behind - cfg_.maxCatchUpTicks;
        slippedTicks_ += slip;
        if (metrics_) metrics_->tickSlips += static_cast<quint64>(slip);
        behind = cfg_.maxCatchUpTicks;
    }
    for (qint64 k = 0; k < behind && !finished_; ++k) {
        // tick k (0-based) becomes due at (k+1)/60 s on the room clock
        const qint64 scheduledNs = (ticksDone_ + 1 + slippedTicks_) * 1000000000LL / blockclash::kTicksPerSecond;
        QElapsedTimer t;
        t.start();
        tickOnce();
        if (metrics_) {
            metrics_->tickSeconds.observe(t.nsecsElapsed() / 1e9);
            metrics_->tickLagSeconds.observe(std::max<qint64>(0, clock_.nsecsElapsed() - scheduledNs) / 1e9);
        }
    }
}

void MatchRoom::tickOnce() {
    if (finished_) return;
    const qint64 f = sim_.frame();
    const qint64 now = nowMs();
    for (size_t i = 0; i < players_.size(); ++i) {
        if (!connected_[i] && !forfeited_[i] && disconnectedAt_[i] > 0 && now - disconnectedAt_[i] >= cfg_.reconnectGraceMs) {
            logInfo("match_reconnect_timeout", {{QStringLiteral("matchId"), id_}, {QStringLiteral("accountId"), players_[i].accountId}});
            forfeitIndex(static_cast<int>(i));
        }
    }
    if (sim_.finished()) { end(false, false); return; }
    std::vector<SimEvent> ev;
    if (!pendingUses_.empty()) {
        std::vector<PendingUse> due;
        for (auto it = pendingUses_.begin(); it != pendingUses_.end();) {
            if (it->frame <= f) { due.push_back(*it); it = pendingUses_.erase(it); }
            else ++it;
        }
        std::stable_sort(due.begin(), due.end(), [](const PendingUse& a, const PendingUse& b) { return a.player < b.player; });
        for (const PendingUse& u : due) {
            auto b = uses_.find(u.useId);
            if (b == uses_.end() || b->second.state != UseState::Queued) continue;   // applied at most once
            slotInFlight_.erase({u.player, u.slot});   // the slot is free again once the use is decided
            if (cfg_.journalUse) {
                // Legal now? (probe on a copy) -> durable journal -> apply. A use is never applied
                // without its event on disk, and never journaled unless it will apply.
                MatchSim probe = sim_;
                const auto pe = probe.useItem(u.player, u.slot, u.target, nullptr);
                QString why;
                if (pe != blockclash::ItemUseError::Ok) why = itemUseErrorName(pe);
                else if (useEvents_.size() >= kCommitMaxUses || f > kCommitMaxFrame) why = QStringLiteral("item_unavailable");
                const QJsonObject rec{{QStringLiteral("useId"), u.useId}, {QStringLiteral("playerId"), players_[static_cast<size_t>(u.player)].accountId},
                               {QStringLiteral("slot"), u.slot}, {QStringLiteral("frame"), f},
                               {QStringLiteral("targetId"), players_[static_cast<size_t>(u.target)].accountId}};
                if (why.isEmpty() && !cfg_.journalUse(rec)) {
                    why = QStringLiteral("item_unavailable");
                    logError("item_use_journal_failed", {{QStringLiteral("matchId"), id_}, {QStringLiteral("useId"), u.useId}});
                }
                if (!why.isEmpty()) {
                    b->second.state = UseState::Failed;
                    sendItemError(u.player, u.slot, why);
                    continue;
                }
                const auto e = sim_.useItem(u.player, u.slot, u.target, &ev);
                b->second.state = UseState::Applied;   // exactly once per useId
                useEvents_.append(rec);
                replay_.recordItem(f, u.player, u.slot, u.target);
                if (e != blockclash::ItemUseError::Ok)   // impossible after the probe; journaled event stays authoritative
                    logError("item_use_probe_mismatch", {{QStringLiteral("matchId"), id_}, {QStringLiteral("useId"), u.useId}});
                continue;
            }
            const auto e = sim_.useItem(u.player, u.slot, u.target, &ev);
            if (e == blockclash::ItemUseError::Ok) {
                b->second.state = UseState::Applied;
                replay_.recordItem(f, u.player, u.slot, u.target);  // only accepted uses are logged
            } else {
                // Debited by the backend but no longer legal (e.g. the user died meanwhile). The
                // ordinary online contract is an immediate debit without refund (backend/README.md).
                b->second.state = UseState::Failed;
                logWarn("item_debited_not_applied", {{QStringLiteral("matchId"), id_}, {QStringLiteral("useId"), u.useId},
                                                     {QStringLiteral("error"), itemUseErrorName(e)}});
                sendItemError(u.player, u.slot, itemUseErrorName(e));
            }
        }
    }
    std::vector<uint16_t> keys(players_.size());
    for (size_t i = 0; i < players_.size(); ++i) keys[i] = inputs_[i].keysFor(f);
    replay_.recordKeys(f, keys);
    sim_.step(keys, &ev);
    ++ticksDone_;
    if (metrics_) ++metrics_->ticks;
    for (const auto& e : ev) {
        if (e.kind == SimEvent::Garbage) {
            broadcast(toBytes({{QStringLiteral("t"), QStringLiteral("garbage")}, {QStringLiteral("matchId"), id_},
                               {QStringLiteral("from"), players_[static_cast<size_t>(e.from)].accountId},
                               {QStringLiteral("to"), players_[static_cast<size_t>(e.to)].accountId},
                               {QStringLiteral("lines"), e.lines}, {QStringLiteral("frame"), f},
                               {QStringLiteral("holeSeed"), static_cast<qint64>(e.holeSeed)},
                               {QStringLiteral("readyFrame"), e.readyFrame}}));   // I-31
        } else if (e.kind == SimEvent::Effect) {
            broadcast(toBytes({{QStringLiteral("t"), QStringLiteral("effect")}, {QStringLiteral("matchId"), id_},
                               {QStringLiteral("frame"), f}, {QStringLiteral("kind"), effectKindName(e.effect)},
                               {QStringLiteral("from"), players_[static_cast<size_t>(e.from)].accountId},
                               {QStringLiteral("to"), players_[static_cast<size_t>(e.to)].accountId},
                               {QStringLiteral("durationFrames"), e.durationFrames}, {QStringLiteral("lines"), e.lines},
                               {QStringLiteral("rejected"), e.apply == blockclash::ApplyResult::Rejected}}));
        }
    }
    if (sim_.frame() % cfg_.snapEvery == 0 || sim_.finished()) broadcast(snapshot());
    if (sim_.finished()) { end(false, false); return; }
    if (sim_.frame() >= cfg_.maxFrames) {
        sim_.finishByTimeout();
        end(false, true);
    }
}

QByteArray MatchRoom::snapshot() const {
    QJsonArray ps;
    for (int i = 0; i < sim_.players(); ++i) {
        const blockclash::Game& g = sim_.game(i);
        const auto& b = g.board();
        const QByteArray vis(reinterpret_cast<const char*>(b.data()), blockclash::kCols * blockclash::kRows);
        QJsonArray next;
        for (auto p : g.preview(5)) next.append(static_cast<int>(p));
        const auto& a = g.active();
        ps.append(QJsonObject{{QStringLiteral("playerId"), players_[static_cast<size_t>(i)].accountId},
                              {QStringLiteral("board"), QString::fromLatin1(vis.toBase64())},
                              {QStringLiteral("piece"), static_cast<int>(a.type)},
                              {QStringLiteral("px"), a.x}, {QStringLiteral("py"), a.y}, {QStringLiteral("pr"), a.rotation},
                              {QStringLiteral("hold"), static_cast<int>(g.hold())}, {QStringLiteral("next"), next},
                              {QStringLiteral("score"), static_cast<qint64>(g.score())}, {QStringLiteral("lines"), g.lines()},
                              {QStringLiteral("pendingGarbage"), g.pendingGarbage()}, {QStringLiteral("alive"), sim_.alive(i)},
                              {QStringLiteral("connected"), static_cast<bool>(connected_[static_cast<size_t>(i)])},
                              {QStringLiteral("shield"), g.shieldRemaining()},
                              {QStringLiteral("previewHidden"), g.previewHidden()},
                              {QStringLiteral("holdLocked"), g.holdLocked()},
                              {QStringLiteral("boardShake"), g.boardShake()}});
    }
    return toBytes({{QStringLiteral("t"), QStringLiteral("snap")}, {QStringLiteral("matchId"), id_},
                    {QStringLiteral("frame"), sim_.frame()}, {QStringLiteral("players"), ps}});
}

void MatchRoom::abort() {
    if (finished_) return;
    end(true, false);
}

void MatchRoom::end(bool aborted, bool timeout) {
    if (finished_) return;
    finished_ = true;
    RoomDriver::instance().remove(this);
    MatchOutcome o;
    o.matchId = id_;
    o.mode = mode_;
    o.teamSize = teamSize_;
    o.seed = seed_;
    o.players = players_;
    o.forfeited = forfeited_;
    o.winnerTeam = aborted ? -1 : sim_.winnerTeam();
    o.frames = sim_.frame();
    o.aborted = aborted;
    o.timeout = timeout;
    o.hash = sim_.combinedHash();
    if (!aborted) o.replay = replay_.finish(o.frames, timeout, o.winnerTeam, o.hash);
    o.rulesVersion = cfg_.rulesVersion;
    o.loadouts = cfg_.loadouts;
    for (int i = 0; i < sim_.players(); ++i) {
        o.itemUsesConsumed.push_back(sim_.itemUsesConsumed(i));
        std::vector<std::pair<int, int>> su;
        if (static_cast<size_t>(i) < cfg_.loadouts.size())
            for (const auto& e : cfg_.loadouts[static_cast<size_t>(i)]) {
                const auto st = sim_.game(i).itemState(e.slot);
                if (st.valid && e.uses - st.usesLeft > 0) su.emplace_back(e.slot, e.uses - st.usesLeft);
            }
        o.slotUses.push_back(su);
    }
    o.useEvents = useEvents_;
    o.startedMs = startedMs_;
    o.endedMs = nowMs();
    logInfo("match_end", {{QStringLiteral("matchId"), id_}, {QStringLiteral("winnerTeam"), o.winnerTeam},
                          {QStringLiteral("frames"), o.frames}, {QStringLiteral("aborted"), aborted},
                          {QStringLiteral("timeout"), timeout}});
    if (done_) done_(o);
}

}  // namespace bcs
