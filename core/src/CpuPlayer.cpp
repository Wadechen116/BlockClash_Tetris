// CPU opponent. Every candidate placement is found by simulating the exact key sequence the CPU
// will emit on a copy of the game, so the plan is guaranteed to reproduce the evaluated result.
// Integer-only evaluation keeps decisions identical on every platform.
#include "blockclash/Game.h"
#include "Rng.h"

#include <algorithm>
#include <cstdlib>

namespace blockclash {
namespace {

struct Profile { int think; int tap; int mistakePermille; };

Profile profileFor(CpuPlayer::Difficulty d) {
    switch (d) {
    case CpuPlayer::Difficulty::Easy:   return {40, 4, 200};
    case CpuPlayer::Difficulty::Normal: return {14, 2, 50};
    case CpuPlayer::Difficulty::Hard:   return {5, 1, 10};
    case CpuPlayer::Difficulty::Expert: return {1, 1, 0};
    }
    return {14, 2, 50};
}

int64_t evaluate(const Game& g) {
    if (!g.alive()) return INT64_MIN / 2;
    int h[kCols];
    int holes = 0;
    for (int x = 0; x < kCols; ++x) {
        h[x] = 0;
        for (int y = kTotalRows - 1; y >= 0; --y)
            if (g.cell(x, y)) { h[x] = y + 1; break; }
        for (int y = 0; y < h[x]; ++y)
            if (!g.cell(x, y)) ++holes;
    }
    int agg = 0, bump = 0, maxH = 0, wells = 0;
    for (int x = 0; x < kCols; ++x) {
        agg += h[x];
        maxH = std::max(maxH, h[x]);
        if (x > 0) bump += std::abs(h[x] - h[x - 1]);
        const int left = x > 0 ? h[x - 1] : 99, right = x < kCols - 1 ? h[x + 1] : 99;
        const int depth = std::min(left, right) - h[x];
        if (depth > 2) wells += depth - 2;   // one deep well is tolerated up to 2, deeper costs
    }
    const ClearEvent& ev = g.lastClear();
    int64_t s = 0;
    s -= 51 * agg;
    s -= 356 * holes;
    s -= 18 * bump;
    s -= 30 * wells;
    s += 76 * ev.lines;
    s += 60 * ev.attack;
    if (maxH > 14) s -= 200 * (maxH - 14);
    return s;
}

} // namespace

CpuPlayer::CpuPlayer(Difficulty d, uint64_t seed) : diff_(d), rng_(seed) {}

uint16_t CpuPlayer::nextInput(const Game& game) {
    if (!game.alive()) { plan_.clear(); pos_ = 0; return 0; }
    if (pos_ < plan_.size()) return plan_[pos_++];

    const Profile p = profileFor(diff_);
    struct Cand { int64_t score; std::vector<uint16_t> seq; };
    std::vector<Cand> cands;
    static const uint16_t rotKeys[4] = {0, InRotateCW, InRotate180, InRotateCCW};
    for (int useHold = 0; useHold < 2; ++useHold) {
        if (useHold && game.holdUsed()) continue;
        for (int r = 0; r < 4; ++r) {
            for (int dx = -5; dx <= 5; ++dx) {
                std::vector<uint16_t> seq(static_cast<size_t>(std::max(1, p.think)), 0);
                auto tap = [&](uint16_t k) {
                    seq.insert(seq.end(), static_cast<size_t>(p.tap), k);
                    seq.insert(seq.end(), static_cast<size_t>(p.tap), 0);
                };
                if (useHold) tap(InHold);
                if (rotKeys[r]) tap(rotKeys[r]);
                for (int i = 0; i < std::abs(dx); ++i) tap(dx < 0 ? InLeft : InRight);
                seq.push_back(InHardDrop);
                Game sim(game);
                size_t used = 0;
                bool locked = false;
                for (; used < seq.size() && !locked; ++used) locked = sim.step(seq[used]);
                if (!locked) continue;   // cannot happen (hard drop locks), defensive
                seq.resize(used);
                cands.push_back({evaluate(sim), std::move(seq)});
            }
        }
    }
    if (cands.empty()) return 0;
    std::stable_sort(cands.begin(), cands.end(),
                     [](const Cand& a, const Cand& b) { return a.score > b.score; });
    size_t pick = 0;
    if (p.mistakePermille > 0 && detail::rngBelow(rng_, 1000) < static_cast<uint32_t>(p.mistakePermille)) {
        const size_t n = std::min<size_t>(cands.size(), 4);
        if (n > 1) pick = 1 + detail::rngBelow(rng_, static_cast<uint32_t>(n - 1));
    }
    plan_ = std::move(cands[pick].seq);
    pos_ = 0;
    return plan_[pos_++];
}

} // namespace blockclash
