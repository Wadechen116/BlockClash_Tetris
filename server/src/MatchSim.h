// Pure, deterministic match simulation (no Qt event loop): one blockclash::Game per player,
// garbage routing, combat items (core item API), elimination, winner. Used by MatchRoom (live),
// server replay verification and P2P log verification so all produce identical results.
//
// Ordering contract per frame F (matches docs/PROTOCOL.md): forfeits, then item uses in
// player-index order (effects delivered to targets in player-index order), then step().
#pragma once
#include "GarbageRouter.h"
#include <QString>
#include <blockclash/Game.h>
#include <vector>

namespace bcs {

struct SimEvent {
    enum Kind { Garbage, Eliminated, Effect } kind;
    int from = -1, to = -1, lines = 0;
    blockclash::EffectKind effect = blockclash::EffectKind::None;
    int durationFrames = 0;
    blockclash::ApplyResult apply = blockclash::ApplyResult::Applied;
    uint32_t holeSeed = 0;
    qint64 readyFrame = 0;   // Garbage: receiver step count at which it was queued (see MatchSim::garbageReadyFrame)
};

QString effectKindName(blockclash::EffectKind k);   // protocol strings (gravity_up, ...)
QString itemUseErrorName(blockclash::ItemUseError e);
QString loadoutErrorName(blockclash::LoadoutError e);

using Loadout = std::vector<blockclash::LoadoutEntry>;

// Rules table by version (only versions the server knows; unknown -> nullptr).
const blockclash::ItemRules* itemRulesForVersion(int rulesVersion);

class MatchSim {
public:
    // loadouts: one per player (may be empty / shorter -> no items). rulesVersion 0 = no items.
    MatchSim(uint64_t seed, std::vector<int> teamOf, GarbageStrategy strategy,
             const std::vector<Loadout>& loadouts = {}, int rulesVersion = 0,
             blockclash::Settings settings = {});
    bool valid() const { return error_.isEmpty(); }
    const QString& error() const { return error_; }

    // Item use by `player` from loadout `slot` at the current frame (call before step()).
    // targetPlayer: required for Opponent/Ally rules (-1 = first alive enemy for Opponent);
    // ignored for Self/AllEnemies. Returns Ok or the rejection reason (state unchanged).
    blockclash::ItemUseError useItem(int player, int slot, int targetPlayer, std::vector<SimEvent>* events = nullptr);
    void step(const std::vector<uint16_t>& keys, std::vector<SimEvent>* events = nullptr);
    void forfeit(int player);
    void finishByTimeout();                  // winner = team with highest total score

    qint64 frame() const { return frame_; }
    int players() const { return static_cast<int>(games_.size()); }
    int teamOf(int p) const { return team_[static_cast<size_t>(p)]; }
    bool alive(int p) const;
    bool finished() const { return finished_; }
    int winnerTeam() const { return winner_; }  // -1 = draw / none
    const blockclash::Game& game(int p) const { return games_[static_cast<size_t>(p)]; }
    int itemUsesConsumed(int p) const;
    uint32_t combinedHash() const;
    static uint32_t holeSeed(uint64_t matchSeed, qint64 frame, int from, int to);
    // I-31: step() steps players in index order and routes each attack immediately, so garbage produced in tick
    // `frame` by `from` reaches a receiver that steps later in the tick (to > from) before its step `frame`, and a
    // receiver that already stepped (to < from) only before its step frame+1. Sent as garbage.readyFrame.
    static qint64 garbageReadyFrame(qint64 frame, int from, int to) { return to < from ? frame + 1 : frame; }

private:
    void checkFinished();
    uint64_t seed_;
    std::vector<int> team_;
    std::vector<blockclash::Game> games_;
    std::vector<bool> forfeited_, wasAlive_;
    std::vector<int> usesConsumed_;
    const blockclash::ItemRules* rules_ = nullptr;
    GarbageRouter router_;
    qint64 frame_ = 0;
    bool finished_ = false;
    int winner_ = -1;
    QString error_;
};

}  // namespace bcs
