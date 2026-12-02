#include "MatchSim.h"
#include "Common.h"
#include <map>
#include <set>

namespace bcs {
using namespace blockclash;

QString effectKindName(EffectKind k) {
    switch (k) {
    case EffectKind::GravityUp: return QStringLiteral("gravity_up");
    case EffectKind::GravityDown: return QStringLiteral("gravity_down");
    case EffectKind::PreviewHide: return QStringLiteral("preview_hide");
    case EffectKind::GarbageShield: return QStringLiteral("garbage_shield");
    case EffectKind::InstantGarbage: return QStringLiteral("instant_garbage");
    case EffectKind::HoldLock: return QStringLiteral("hold_lock");
    case EffectKind::BoardShake: return QStringLiteral("board_shake");
    case EffectKind::None: break;
    }
    return QStringLiteral("none");
}

QString itemUseErrorName(ItemUseError e) {
    switch (e) {
    case ItemUseError::Ok: return QStringLiteral("ok");
    case ItemUseError::NoSuchSlot: return QStringLiteral("no_such_slot");
    case ItemUseError::NoUsesLeft: return QStringLiteral("no_uses_left");
    case ItemUseError::OnCooldown: return QStringLiteral("cooldown");
    case ItemUseError::NotAlive: return QStringLiteral("not_alive");
    case ItemUseError::StaleFrame: return QStringLiteral("stale_frame");
    case ItemUseError::TargetInvalid: return QStringLiteral("bad_target");
    case ItemUseError::BadFrame: return QStringLiteral("bad_frame");
    }
    return QStringLiteral("rejected");
}

QString loadoutErrorName(LoadoutError e) {
    switch (e) {
    case LoadoutError::Ok: return QStringLiteral("ok");
    case LoadoutError::AlreadyStarted: return QStringLiteral("already_started");
    case LoadoutError::BadSlot: return QStringLiteral("bad_slot");
    case LoadoutError::DuplicateSlot: return QStringLiteral("duplicate_slot");
    case LoadoutError::UnknownItem: return QStringLiteral("unknown_item");
    case LoadoutError::BadUses: return QStringLiteral("bad_uses");
    case LoadoutError::BadItemDef: return QStringLiteral("bad_item_def");
    }
    return QStringLiteral("bad_loadout");
}

const ItemRules* itemRulesForVersion(int v) {
    // coreRulesVersion 1 as published by the backend rules document "bc-rules-1"
    // (backend/src/item-rules.ts): only item ids 1..3 exist there. Ids 4..7 of the core default
    // table have no SKU/rules entry, so the server never accepts them.
    static const ItemRules v1 = [] {
        ItemRules r = ItemRules::defaults();
        std::vector<ItemDef> keep;
        for (const auto& d : r.items)
            if (d.id >= 1 && d.id <= 3) keep.push_back(d);
        r.items = keep;
        return r;
    }();
    if (v == v1.rulesVersion) return &v1;
    return nullptr;
}

MatchSim::MatchSim(uint64_t seed, std::vector<int> teamOf, GarbageStrategy strategy, const std::vector<Loadout>& loadouts,
                   int rulesVersion, Settings settings)
    : seed_(seed), team_(teamOf), forfeited_(teamOf.size(), false), wasAlive_(teamOf.size(), true),
      usesConsumed_(teamOf.size(), 0), router_(strategy, seed, teamOf) {
    games_.reserve(team_.size());
    // Every player gets the same piece sequence (fairness): same seed for all games.
    for (size_t i = 0; i < team_.size(); ++i) games_.emplace_back(seed, settings);
    if (loadouts.size() > team_.size()) error_ = QStringLiteral("too_many_loadouts");
    if (rulesVersion != 0) {
        rules_ = itemRulesForVersion(rulesVersion);
        if (!rules_) error_ = QStringLiteral("unknown_rules_version");
    } else {
        for (const auto& l : loadouts)
            if (!l.empty()) error_ = QStringLiteral("loadout_without_rules");
    }
    if (rules_ && error_.isEmpty()) {
        for (size_t i = 0; i < team_.size(); ++i) {
            const LoadoutError e = games_[i].setLoadout(i < loadouts.size() ? loadouts[i] : Loadout{}, *rules_);
            if (e != LoadoutError::Ok) { error_ = loadoutErrorName(e); break; }
        }
    }
    checkFinished();
}

bool MatchSim::alive(int p) const {
    return !forfeited_[static_cast<size_t>(p)] && games_[static_cast<size_t>(p)].alive();
}

int MatchSim::itemUsesConsumed(int p) const { return usesConsumed_[static_cast<size_t>(p)]; }

uint32_t MatchSim::holeSeed(uint64_t matchSeed, qint64 frame, int from, int to) {
    return garbageHoleSeed(matchSeed, static_cast<uint64_t>(frame), from, to);
}

void MatchSim::forfeit(int p) {
    if (finished_) return;
    forfeited_[static_cast<size_t>(p)] = true;
    checkFinished();
}

ItemUseError MatchSim::useItem(int player, int slot, int targetPlayer, std::vector<SimEvent>* ev) {
    if (finished_ || player < 0 || player >= players()) return ItemUseError::NotAlive;
    if (!rules_) return ItemUseError::NoSuchSlot;
    if (!alive(player)) return ItemUseError::NotAlive;
    const ItemState st = games_[static_cast<size_t>(player)].itemState(slot);
    if (!st.valid) return ItemUseError::NoSuchSlot;
    const ItemDef* def = rules_->find(st.itemId);
    if (!def) return ItemUseError::NoSuchSlot;
    // resolve targets (caller side of the core contract)
    std::vector<int> targets;
    TargetRelation rel = TargetRelation::Self;
    const int myTeam = teamOf(player);
    auto validPlayer = [&](int t) { return t >= 0 && t < players() && alive(t); };
    switch (def->target) {
    case TargetRule::Self:
        targets.push_back(player);
        rel = TargetRelation::Self;
        break;
    case TargetRule::Opponent:
        rel = TargetRelation::Enemy;
        if (targetPlayer < 0) {
            for (int i = 0; i < players() && targetPlayer < 0; ++i)
                if (teamOf(i) != myTeam && alive(i)) targetPlayer = i;
        }
        if (!validPlayer(targetPlayer) || teamOf(targetPlayer) == myTeam) return ItemUseError::TargetInvalid;
        targets.push_back(targetPlayer);
        break;
    case TargetRule::AllEnemies:
        rel = TargetRelation::Enemy;
        for (int i = 0; i < players(); ++i)
            if (teamOf(i) != myTeam && alive(i)) targets.push_back(i);
        if (targets.empty()) return ItemUseError::TargetInvalid;
        break;
    case TargetRule::Ally:
        rel = TargetRelation::Ally;
        if (!validPlayer(targetPlayer) || targetPlayer == player || teamOf(targetPlayer) != myTeam)
            return ItemUseError::TargetInvalid;
        targets.push_back(targetPlayer);
        break;
    }
    const ItemUseResult r = games_[static_cast<size_t>(player)].tryUseItem(slot, static_cast<uint64_t>(frame_), rel);
    if (!r.ok()) return r.error;
    ++usesConsumed_[static_cast<size_t>(player)];
    for (int t : targets) {  // player-index order
        Effect e = r.effect;
        e.seed = itemEffectSeed(seed_, static_cast<uint64_t>(frame_), player, t);
        const ApplyResult a = games_[static_cast<size_t>(t)].applyEffect(e);
        if (ev) {
            SimEvent se{SimEvent::Effect, player, t, e.kind == EffectKind::InstantGarbage ? e.magnitude : 0,
                        e.kind, e.durationFrames, a, e.seed, 0};
            ev->push_back(se);
        }
    }
    return ItemUseError::Ok;
}

void MatchSim::step(const std::vector<uint16_t>& keys, std::vector<SimEvent>* ev) {
    if (finished_) return;
    const int n = players();
    std::vector<bool> canReceive(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) canReceive[static_cast<size_t>(i)] = alive(i);
    for (int i = 0; i < n; ++i) {
        if (!alive(i)) continue;
        Game& g = games_[static_cast<size_t>(i)];
        const uint16_t k = i < static_cast<int>(keys.size()) ? keys[static_cast<size_t>(i)] : 0;
        if (g.step(k)) {
            const int attack = g.lastClear().attack;
            if (attack > 0) {
                const int t = router_.pickTarget(i, canReceive);
                if (t >= 0) {
                    const uint32_t hs = holeSeed(seed_, frame_, i, t);
                    games_[static_cast<size_t>(t)].receiveGarbage(attack, hs);
                    router_.noteAttack(i, t);
                    if (ev) {
                        SimEvent se{SimEvent::Garbage, i, t, attack, EffectKind::None, 0, ApplyResult::Applied, hs,
                                    garbageReadyFrame(frame_, i, t)};
                        ev->push_back(se);
                    }
                }
            }
        }
    }
    for (int i = 0; i < n; ++i) {
        if (wasAlive_[static_cast<size_t>(i)] && !alive(i)) {
            wasAlive_[static_cast<size_t>(i)] = false;
            if (ev) {
                SimEvent se{SimEvent::Eliminated, i, -1, 0, EffectKind::None, 0, ApplyResult::Applied, 0, 0};
                ev->push_back(se);
            }
        }
    }
    ++frame_;
    checkFinished();
}

void MatchSim::checkFinished() {
    if (finished_) return;
    std::set<int> aliveTeams;
    for (int i = 0; i < players(); ++i)
        if (alive(i)) aliveTeams.insert(teamOf(i));
    if (aliveTeams.size() <= 1) {
        finished_ = true;
        winner_ = aliveTeams.empty() ? -1 : *aliveTeams.begin();
    }
}

void MatchSim::finishByTimeout() {
    if (finished_) return;
    std::map<int, uint64_t> total;
    for (int i = 0; i < players(); ++i)
        if (!forfeited_[static_cast<size_t>(i)]) total[teamOf(i)] += games_[static_cast<size_t>(i)].score();
    int best = -1;
    uint64_t bestScore = 0;
    bool tie = false;
    for (const auto& kv : total) {
        if (best < 0 || kv.second > bestScore) { best = kv.first; bestScore = kv.second; tie = false; }
        else if (kv.second == bestScore) tie = true;
    }
    finished_ = true;
    winner_ = tie ? -1 : best;
}

uint32_t MatchSim::combinedHash() const {
    uint64_t h = blockclash::mix64(seed_ ^ static_cast<uint64_t>(frame_));
    for (int i = 0; i < players(); ++i)
        h = blockclash::mix64(h ^ games_[static_cast<size_t>(i)].stateHash() ^ (forfeited_[static_cast<size_t>(i)] ? 0x100000000ull : 0));
    return static_cast<uint32_t>(h ^ (h >> 32));
}

}  // namespace bcs
