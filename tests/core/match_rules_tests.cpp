// Tests for blockclash/MatchRules.h: pinned seed values (cross-platform golden numbers),
// garbage routing for 1v1..5v5 and all strategies.
#include "blockclash/MatchRules.h"
#include <cstdio>
#include <cstdlib>
#include <set>

using namespace blockclash;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static std::vector<int> teams(int n) {
    std::vector<int> t;
    for (int i = 0; i < 2 * n; ++i) t.push_back(i < n ? 0 : 1);
    return t;
}

int main() {
    // golden values: any change here breaks P2P/server agreement and stored replays
    CHECK(mix64(0) == 0xE220A8397B1DCDAFull);
    CHECK(garbageHoleSeed(1, 2, 0, 1) == garbageHoleSeed(1, 2, 0, 1));
    CHECK(garbageHoleSeed(1, 2, 0, 1) != garbageHoleSeed(1, 3, 0, 1));
    CHECK(garbageHoleSeed(1, 2, 0, 1) != garbageHoleSeed(1, 2, 1, 0));
    CHECK(itemEffectSeed(1, 2, 0, 1) != garbageHoleSeed(1, 2, 0, 1));
    std::printf("golden holeSeed(42,100,0,1)=%u itemSeed(42,100,0,1)=%u\n", garbageHoleSeed(42, 100, 0, 1), itemEffectSeed(42, 100, 0, 1));
    CHECK(garbageHoleSeed(42, 100, 0, 1) == 1950259903u);
    CHECK(itemEffectSeed(42, 100, 0, 1) == 1261382288u);

    for (int n = 1; n <= 5; ++n) {
        const auto t = teams(n);
        std::vector<bool> ok(t.size(), true);
        for (auto s : {GarbageStrategy::Rotate, GarbageStrategy::TargetAttacker, GarbageStrategy::RandomSeeded}) {
            GarbageRouter r(s, 42, t);
            for (int a = 0; a < 2 * n; ++a) {
                std::set<int> hit;
                for (int k = 0; k < 20 * n; ++k) {
                    const int x = r.pickTarget(a, ok);
                    CHECK(x >= 0 && t[static_cast<size_t>(x)] != t[static_cast<size_t>(a)]);
                    if (x >= 0) hit.insert(x);
                }
                if (s != GarbageStrategy::TargetAttacker) CHECK(static_cast<int>(hit.size()) == n);
            }
        }
        GarbageRouter rot(GarbageStrategy::Rotate, 1, t);
        for (int k = 0; k < 2 * n; ++k) CHECK(rot.pickTarget(0, ok) == n + (k % n));
        std::vector<bool> none = ok;
        for (int i = n; i < 2 * n; ++i) none[static_cast<size_t>(i)] = false;
        CHECK(rot.pickTarget(0, none) == -1);
        GarbageRouter ta(GarbageStrategy::TargetAttacker, 1, t);
        ta.noteAttack(2 * n - 1, 0);
        CHECK(ta.pickTarget(0, ok) == 2 * n - 1);
        GarbageRouter r1(GarbageStrategy::RandomSeeded, 7, t), r2(GarbageStrategy::RandomSeeded, 7, t);
        for (int k = 0; k < 50; ++k) CHECK(r1.pickTarget(0, ok) == r2.pickTarget(0, ok));
        CHECK(rot.pickTarget(-1, ok) == -1);
    }
    if (g_fail) { std::printf("%d failures\n", g_fail); return 1; }
    std::printf("match rules tests OK\n");
    return 0;
}
