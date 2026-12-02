// BlockClash shared match rules (pure C++17, no Qt). Every party that simulates a match —
// authoritative server, P2P lockstep peers, replay verifier — MUST use these functions so
// garbage targets, garbage hole seeds and item effect seeds are bit-identical.
#pragma once
#include <cstdint>
#include <vector>

namespace blockclash {

// SplitMix64 finalizer.
uint64_t mix64(uint64_t z);

// Hole seed for `lines` sent by player `from` to player `to` when the attack happens while
// simulating frame `frame` (value of Game::frame() before that step).
uint32_t garbageHoleSeed(uint64_t matchSeed, uint64_t frame, int from, int to);

// Effect::seed for an item effect from `user` delivered to `target`, used at frame `frame`
// (applies to InstantGarbage; set for every effect for uniformity).
uint32_t itemEffectSeed(uint64_t matchSeed, uint64_t frame, int user, int target);

enum class GarbageStrategy : uint8_t { Rotate = 0, TargetAttacker = 1, RandomSeeded = 2 };

// Chooses which enemy receives an attacker's garbage (1v1 .. 5v5). Deterministic given
// (strategy, matchSeed, teamOf) and the sequence of calls.
//  - Rotate: per attacker, cycle through enemies in player-index order, skipping those that
//    cannot receive.
//  - TargetAttacker: the player who last attacked the attacker (if still a valid enemy),
//    else Rotate.
//  - RandomSeeded: uniform among valid enemies from a PRNG seeded by matchSeed.
// Callers must call noteAttack(from, to) after every delivered attack.
class GarbageRouter {
public:
    GarbageRouter(GarbageStrategy s, uint64_t matchSeed, std::vector<int> teamOf);
    int pickTarget(int attacker, const std::vector<bool>& canReceive);  // -1 = nobody
    void noteAttack(int from, int to);

private:
    int rotate(int attacker, const std::vector<bool>& canReceive);
    GarbageStrategy strategy_;
    uint64_t rng_;
    std::vector<int> team_;
    std::vector<int> cursor_;
    std::vector<int> lastAttacker_;
};

}  // namespace blockclash
