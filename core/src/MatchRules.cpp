#include "blockclash/MatchRules.h"

namespace blockclash {

uint64_t mix64(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

uint32_t garbageHoleSeed(uint64_t matchSeed, uint64_t frame, int from, int to) {
    return static_cast<uint32_t>(mix64(matchSeed ^ mix64(frame) ^ (static_cast<uint64_t>(from) << 40) ^
                                       (static_cast<uint64_t>(to) << 48)));
}

uint32_t itemEffectSeed(uint64_t matchSeed, uint64_t frame, int user, int target) {
    return garbageHoleSeed(matchSeed ^ 0x4954454D00000000ull, frame, user, target);  // "ITEM" domain
}

GarbageRouter::GarbageRouter(GarbageStrategy s, uint64_t seed, std::vector<int> teamOf)
    : strategy_(s), rng_(mix64(seed ^ 0x6761726261676521ull)), team_(std::move(teamOf)),
      cursor_(team_.size(), -1), lastAttacker_(team_.size(), -1) {}

void GarbageRouter::noteAttack(int from, int to) {
    if (to >= 0 && static_cast<size_t>(to) < lastAttacker_.size()) lastAttacker_[static_cast<size_t>(to)] = from;
}

int GarbageRouter::rotate(int attacker, const std::vector<bool>& ok) {
    const int n = static_cast<int>(team_.size());
    const int start = cursor_[static_cast<size_t>(attacker)];
    for (int step = 1; step <= n; ++step) {
        const int c = (start + step + n) % n;
        if (team_[static_cast<size_t>(c)] != team_[static_cast<size_t>(attacker)] && ok[static_cast<size_t>(c)]) {
            cursor_[static_cast<size_t>(attacker)] = c;
            return c;
        }
    }
    return -1;
}

int GarbageRouter::pickTarget(int attacker, const std::vector<bool>& ok) {
    if (attacker < 0 || static_cast<size_t>(attacker) >= team_.size() || ok.size() < team_.size()) return -1;
    const size_t a = static_cast<size_t>(attacker);
    switch (strategy_) {
    case GarbageStrategy::Rotate:
        return rotate(attacker, ok);
    case GarbageStrategy::TargetAttacker: {
        const int la = lastAttacker_[a];
        if (la >= 0 && ok[static_cast<size_t>(la)] && team_[static_cast<size_t>(la)] != team_[a]) return la;
        return rotate(attacker, ok);
    }
    case GarbageStrategy::RandomSeeded: {
        std::vector<int> c;
        for (size_t i = 0; i < team_.size(); ++i)
            if (team_[i] != team_[a] && ok[i]) c.push_back(static_cast<int>(i));
        if (c.empty()) return -1;
        rng_ = mix64(rng_);
        return c[static_cast<size_t>(rng_ % c.size())];
    }
    }
    return -1;
}

}  // namespace blockclash
