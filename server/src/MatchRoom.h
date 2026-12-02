// Authoritative match room: 60 tick/s fixed-step loop (absolute per-room deadlines driven by one
// shared 1 ms PreciseTimer + catch-up cap), per-player input validation, garbage routing, items, snapshots every 3 ticks,
// disconnect grace (reconnect resumes; timeout forfeits), replay recording.
#pragma once
#include "Glicko2.h"
#include "InputBuffer.h"
#include "MatchSim.h"
#include "Metrics.h"
#include "NestClient.h"
#include "RateLimiter.h"
#include "Replay.h"
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <functional>
#include <map>
#include <memory>
#include <vector>


namespace bcs {

class RoomDriver;

struct RoomPlayer {
    QString accountId, name;
    int team = 0, slot = 0;
    Glicko2Rating rating;
};

struct RoomConfig {
    int reconnectGraceMs = 15000;
    qint64 maxFrames = 900LL * 60;
    int inputWindowFrames = 120;
    int maxInputsPerSec = 90;
    int maxCatchUpTicks = 5;
    int snapEvery = 3;
    int maxItemIntentsPerSec = 4;
    GarbageStrategy strategy = GarbageStrategy::Rotate;
    int rulesVersion = 0;               // core rules version; 0 = no items in this match
    QString rulesDocVersion;            // backend rules document version ("bc-rules-1") for consume
    std::vector<Loadout> loadouts;      // per player (index order), from the player's inventory
    std::vector<std::map<int, QString>> slotSkus;   // per player: loadout slot -> SKU
    // Debits one item via POST /internal/v1/items/consume. Required when rulesVersion != 0.
    std::function<void(const ItemConsumeRequest&, NestCallback)> consume;
    // Reservation mode (backend/ONLINE_RESERVATIONS_V1.md): set instead of `consume`. Items are
    // already held by the reservation; each use event {useId,playerId,slot,frame,targetId} must be
    // durably journaled (true) before its effect is applied; false rejects the use.
    std::function<bool(const QJsonObject& event)> journalUse;
    int consumeRetries = 3;
    int consumeRetryDelayMs = 500;
};

struct MatchOutcome {
    QString matchId, mode;
    int teamSize = 1;
    quint64 seed = 0;
    std::vector<RoomPlayer> players;
    std::vector<bool> forfeited;
    int winnerTeam = -1;
    qint64 frames = 0;
    bool aborted = false, timeout = false;
    QByteArray replay;
    uint32_t hash = 0;
    std::vector<int> itemUsesConsumed;
    std::vector<std::vector<std::pair<int, int>>> slotUses;  // per player: (slot, uses consumed)
    int rulesVersion = 0;
    std::vector<Loadout> loadouts;
    qint64 startedMs = 0, endedMs = 0;
    QJsonArray useEvents;   // reservation mode: applied use events in apply order (nondecreasing frame)
};

class MatchRoom : public QObject {
    Q_OBJECT
public:
    using SendFn = std::function<void(const QString& accountId, const QByteArray& msg)>;
    using DoneFn = std::function<void(const MatchOutcome&)>;

    MatchRoom(QString matchId, QString mode, int teamSize, quint64 seed, std::vector<RoomPlayer> players,
              RoomConfig cfg, Metrics* metrics, SendFn send, DoneFn done, QObject* parent = nullptr);
    ~MatchRoom() override;

    void start();
    const QString& id() const { return id_; }
    qint64 frame() const { return sim_.frame(); }
    qint64 ticksDone() const { return ticksDone_; }
    qint64 slippedTicks() const { return slippedTicks_; }
    qint64 clockNs() const { return clock_.isValid() ? clock_.nsecsElapsed() : 0; }
    bool finished() const { return finished_; }
    int indexOf(const QString& accountId) const;
    QJsonObject matchFoundFor(const QString& accountId, bool resume) const;

    InputBuffer::Result submitInput(const QString& accountId, qint64 frame, qint64 keys);
    void setConnected(const QString& accountId, bool connected);
    void forfeit(const QString& accountId);
    void abort();  // shutdown timeout / fatal: ends as aborted (no rating, no rewards)

    // Item intent: pre-checks (items enabled, frame window, slot range, target id, intent rate)
    // and queues it for frame max(frame, next frame). The core decides legality at that tick
    // (uses, cooldown, alive, target rule); a rejection there is sent to the client as an error.
    // Returns an empty string or an error code.
    QString queueItemUse(const QString& accountId, qint64 frame, int slot, const QString& targetId);

    // test support
    MatchSim& sim() { return sim_; }
    int appliedUses() const;
    int itemUseCount(const QString& useId) const;   // 1 if applied, else 0
    void tickForTest(int n) { for (int i = 0; i < n && !finished_; ++i) tickOnce(); }

private:
    friend class RoomDriver;
    void onTimer();
    void tickOnce();
    void broadcast(const QByteArray& msg);
    QByteArray snapshot() const;
    void end(bool aborted, bool timeout);
    void forfeitIndex(int idx);

    QString id_, mode_;
    int teamSize_;
    quint64 seed_;
    std::vector<RoomPlayer> players_;
    RoomConfig cfg_;
    Metrics* metrics_;
    SendFn send_;
    DoneFn done_;
    MatchSim sim_;
    ReplayRecorder replay_;
    std::vector<InputBuffer> inputs_;
    std::vector<bool> connected_, forfeited_;
    std::vector<qint64> disconnectedAt_;
    struct PendingUse { qint64 frame; int player, slot, target; QString useId; };
    // Every item use is bound to (player, slot, sku, target) under a unique useId before the
    // backend is asked to debit it. A success callback is applied at most once per useId: a
    // replayed / duplicated success for an already applied or failed useId is ignored.
    enum class UseState { Consuming, Queued, Applied, Failed };
    struct UseBinding { int player, slot, target; QString sku; UseState state; int attempts = 0; };
    std::map<QString, UseBinding> uses_;
    std::map<std::pair<int, int>, QString> slotInFlight_;   // (player, slot) -> useId being consumed
    qint64 useSeq_ = 0;
    void startConsume(const QString& useId);
    void onConsumed(const QString& useId, const NestResult& r);
    void sendItemError(int player, int slot, const QString& why);
    std::vector<PendingUse> pendingUses_;
    QJsonArray useEvents_;   // reservation mode journal mirror
    std::vector<TokenBucket> itemBuckets_;
    QElapsedTimer clock_;
    qint64 ticksDone_ = 0, slippedTicks_ = 0;
    bool finished_ = false;
    qint64 startedMs_ = 0;
};

}  // namespace bcs
