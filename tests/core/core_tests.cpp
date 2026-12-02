// BlockClash core tests: tiny self-contained harness, no external dependencies.
#include "blockclash/Game.h"
#include "blockclash/Sha256.h"

#include <algorithm>
#include <climits>
#include <cstring>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace blockclash;

static int g_fail = 0;
#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) { std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } \
    } while (0)

static uint64_t mix(uint64_t& s) {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static std::vector<uint8_t> emptyBoard() { return std::vector<uint8_t>(kCols * kTotalRows, 0); }
static void put(std::vector<uint8_t>& b, int x, int y) { b[y * kCols + x] = kGarbageCell; }
static void tap(Game& g, uint16_t k) { g.step(k); g.step(0); }

static void testDeterminism() {
    Game a(12345), b(12345);
    uint64_t s = 99;
    int deaths = 0;
    for (int f = 0; f < 10000; ++f) {
        uint16_t keys = static_cast<uint16_t>(mix(s) & 0xFF);
        if ((f % 4) != 0) keys &= ~InHardDrop;
        if (f % 97 == 0) { a.receiveGarbage(1 + f % 3, static_cast<uint32_t>(f)); b.receiveGarbage(1 + f % 3, static_cast<uint32_t>(f)); }
        a.step(keys); b.step(keys);
        if (a.stateHash() != b.stateHash()) { CHECK(false); return; }
        if (!a.alive()) {   // restart both identically to keep exercising
            ++deaths;
            a = Game(1000 + f); b = Game(1000 + f);
        }
    }
    CHECK(Game(1).stateHash() != Game(2).stateHash());
    std::printf("  determinism ok over 10000 frames (%d restarts)\n", deaths);
}

static void testBagFairness() {
    // First 6 pieces of every seed come from one bag, so they are distinct.
    for (uint64_t seed = 0; seed < 200; ++seed) {
        Game h(seed);
        std::vector<PieceType> first{h.active().type};
        auto p = h.preview(5);
        first.insert(first.end(), p.begin(), p.end());
        // first 6 of bag 1 must be distinct
        std::set<PieceType> u(first.begin(), first.end());
        CHECK(u.size() == 6);
    }
    std::map<PieceType, int> counts;
    Game m(31337);
    std::vector<PieceType> s2{m.active().type};
    for (auto t : m.preview(5)) s2.push_back(t);
    std::vector<uint8_t> clean = emptyBoard();
    for (int i = 0; i < 140; ++i) {
        m.debugSetup(clean, {});   // spawns next queue piece onto a clean board
        s2.push_back(m.preview(5).back());
    }
    for (size_t w = 0; w + 7 <= s2.size(); w += 7) {
        std::set<PieceType> u(s2.begin() + w, s2.begin() + w + 7);
        CHECK(u.size() == 7);
        for (size_t i = w; i < w + 7; ++i) counts[s2[i]]++;
    }
    for (auto& kv : counts) CHECK(kv.second == counts.begin()->second);
    CHECK(counts.size() == 7);
    std::printf("  bag ok: %zu pieces, each type %d times\n", s2.size(), counts.begin()->second);
}

static void testKicks() {
    // I piece rotating at the left wall needs a kick.
    {
        Game g(1);
        g.debugSetup(emptyBoard(), {PieceType::I});
        g.step(InRotateCW); g.step(0);                  // vertical, column 5
        for (int i = 0; i < 6; ++i) tap(g, InLeft);     // to the wall
        int minX = 99;
        for (auto c : g.active().cells()) minX = std::min(minX, c.x);
        CHECK(minX == 0);
        tap(g, InRotateCW);                             // R->2 at wall: kick required
        CHECK(g.active().rotation == 2);
        for (auto c : g.active().cells()) CHECK(c.x >= 0);
    }
    // O does not rotate; 180 rotation works for T.
    {
        Game g(1);
        g.debugSetup(emptyBoard(), {PieceType::T});
        tap(g, InRotate180);
        CHECK(g.active().rotation == 2);
        tap(g, InRotateCCW);
        CHECK(g.active().rotation == 1);
    }
    // T-spin triple via the 5th kick (0->R, -1,-2) under an overhang.
    {
        std::vector<uint8_t> b = emptyBoard();
        for (int x = 0; x < kCols; ++x) {
            if (x != 1) put(b, x, 0);
            if (x != 1 && x != 2) put(b, x, 1);
            if (x != 1) put(b, x, 2);
        }
        put(b, 0, 3); put(b, 0, 4); put(b, 1, 4);       // left wall + overhang
        put(b, 9, 3);                                   // keep the board from becoming empty
        Game g(5);
        g.debugSetup(b, {PieceType::T, PieceType::I});
        CHECK(g.active().type == PieceType::T);
        while (g.active().y > 4) g.step(InSoftDrop);
        CHECK(g.active().y == 4 && g.active().x == 3);
        g.step(0);
        tap(g, InLeft); tap(g, InLeft);
        CHECK(g.active().x == 1 && g.active().y == 4);
        g.step(InRotateCW);
        CHECK(g.active().rotation == 1 && g.active().x == 0 && g.active().y == 2);
        g.step(0);
        bool locked = g.step(InHardDrop);
        CHECK(locked);
        const ClearEvent& ev = g.lastClear();
        CHECK(ev.lines == 3 && ev.tSpin && !ev.tSpinMini);
        CHECK(ev.attack == 6);
        CHECK(g.score() == 1600 + 16);   // 16 soft-drop rows
        CHECK(g.cell(9, 0) == kGarbageCell);            // (9,3) dropped to row 0
        std::printf("  T-spin triple ok: lines=%d attack=%d score=%llu\n", ev.lines, ev.attack,
                    static_cast<unsigned long long>(g.score()));
    }
}

static void testLineClearScoring() {
    // Quad + perfect clear: rows 0-3 full except column 9, vertical I dropped there.
    {
        std::vector<uint8_t> b = emptyBoard();
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 9; ++x) put(b, x, y);
        Game g(3);
        g.debugSetup(b, {PieceType::I});
        tap(g, InRotateCW);                              // column 5
        for (int i = 0; i < 4; ++i) tap(g, InRight);
        uint64_t before = g.score();
        CHECK(g.step(InHardDrop));
        const ClearEvent& ev = g.lastClear();
        CHECK(ev.lines == 4 && ev.perfectClear && ev.attack == 4 + 10);
        CHECK(g.lines() == 4);
        CHECK(g.score() - before >= 800 + 3000);
    }
    // Single, then combo + back-to-back accounting.
    {
        std::vector<uint8_t> b = emptyBoard();
        for (int x = 4; x < kCols; ++x) put(b, x, 0);
        put(b, 9, 1);
        Game g(3);
        g.debugSetup(b, {PieceType::I, PieceType::O});
        for (int i = 0; i < 3; ++i) tap(g, InLeft);
        CHECK(g.step(InHardDrop));
        CHECK(g.lastClear().lines == 1 && g.lastClear().attack == 0 && g.lastClear().combo == 0);
        CHECK(!g.lastClear().perfectClear);
        CHECK(g.cell(9, 0) == kGarbageCell);
        CHECK(g.score() == 100 + 2 * 19);
        g.step(0);
        CHECK(g.step(InHardDrop));                       // O, no clear -> combo broken
        CHECK(g.lastClear().combo == -1 && g.lastClear().lines == 0);
    }
    // Back-to-back quads.
    {
        std::vector<uint8_t> b = emptyBoard();
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 9; ++x) put(b, x, y);
        put(b, 0, 8);
        Game g(3);
        g.debugSetup(b, {PieceType::I, PieceType::I});
        for (int p = 0; p < 2; ++p) {
            tap(g, InRotateCW);
            for (int i = 0; i < 4; ++i) tap(g, InRight);
            CHECK(g.step(InHardDrop));
            g.step(0);
        }
        const ClearEvent& ev = g.lastClear();
        CHECK(ev.lines == 4 && ev.backToBack && ev.combo == 1);
        CHECK(ev.attack == 4 + 1 + 0);                    // quad + b2b + combo(1)=0
    }
}

static void testGarbage() {
    // Cancel: pending 3, quad (attack 4) -> pending 0, sends 1.
    {
        std::vector<uint8_t> b = emptyBoard();
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 9; ++x) put(b, x, y);
        put(b, 0, 4);
        Game g(3);
        g.debugSetup(b, {PieceType::I});
        g.receiveGarbage(3, 42);
        CHECK(g.pendingGarbage() == 3);
        tap(g, InRotateCW);
        for (int i = 0; i < 4; ++i) tap(g, InRight);
        CHECK(g.step(InHardDrop));
        CHECK(g.lastClear().attack == 1);
        CHECK(g.pendingGarbage() == 0);
    }
    // Insertion honors garbageDelay and is deterministic from holeSeed.
    {
        Settings st; st.garbageDelay = 30;
        Game g(9, st), h(10, st);
        g.receiveGarbage(2, 777); h.receiveGarbage(2, 777);
        g.step(InHardDrop);                               // too early: not inserted
        CHECK(g.pendingGarbage() == 2);
        int garbageCells = 0;
        for (int x = 0; x < kCols; ++x) garbageCells += g.cell(x, 0) == kGarbageCell;
        CHECK(garbageCells == 0);
        for (int i = 0; i < 40; ++i) { g.step(0); h.step(0); }
        g.step(InHardDrop); h.step(InHardDrop);
        CHECK(g.pendingGarbage() == 0);
        int hole0 = -1, hole1 = -1, n0 = 0, n1 = 0, hh = -1;
        for (int x = 0; x < kCols; ++x) {
            if (g.cell(x, 0) == kGarbageCell) ++n0; else hole0 = x;
            if (g.cell(x, 1) == kGarbageCell) ++n1; else hole1 = x;
            if (h.cell(x, 0) != kGarbageCell) hh = x;
        }
        CHECK(n0 == 9 && n1 == 9 && hole0 == hole1 && hole0 == hh);
        std::printf("  garbage ok: hole column %d\n", hole0);
    }
}

static void testTopOut() {
    Game g(11);
    int frames = 0;
    while (g.alive() && frames < 10000) { g.step(frames % 2 ? 0 : InHardDrop); ++frames; }
    CHECK(!g.alive());
    uint64_t f = g.frame();
    uint32_t hsh = g.stateHash();
    CHECK(!g.step(InHardDrop));
    CHECK(g.frame() == f && g.stateHash() == hsh);
    // Garbage pushing blocks out of the top also kills.
    Settings st; st.garbageDelay = 0;
    Game k(12, st);
    for (int i = 0; i < 30 && k.alive(); ++i) { k.receiveGarbage(4, i); k.step(InHardDrop); k.step(0); }
    CHECK(!k.alive());
}

static void testCopy() {
    Game a(55);
    for (int i = 0; i < 50; ++i) a.step(i % 3 ? InLeft : 0);
    Game b(a);
    CHECK(a.stateHash() == b.stateHash());
    uint32_t ha = a.stateHash();
    b.step(InHardDrop);
    b.receiveGarbage(3, 1);
    CHECK(a.stateHash() == ha && b.stateHash() != ha);
    Game c(1);
    c = a;
    CHECK(c.stateHash() == ha);
    c.step(InRotateCW);
    CHECK(a.stateHash() == ha);
    Game m(std::move(c));
    CHECK(m.stateHash() != 0);
    // ghost lies on the floor for an empty board
    Game e(2);
    e.debugSetup(emptyBoard(), {PieceType::O});
    int minY = 99;
    for (auto cc : e.ghost().cells()) minY = std::min(minY, cc.y);
    CHECK(minY == 0);
}

static void testCpu(CpuPlayer::Difficulty d, const char* name, uint64_t seed) {
    Game g(seed);
    CpuPlayer cpu(d, seed * 31 + 7);
    int pieces = 0;
    while (g.alive() && pieces < 250 && g.frame() < 200000)
        if (g.step(cpu.nextInput(g))) ++pieces;
    std::printf("  CPU %s seed %llu: pieces=%d lines=%d score=%llu alive=%d frames=%llu\n", name,
                static_cast<unsigned long long>(seed), pieces, g.lines(),
                static_cast<unsigned long long>(g.score()), g.alive() ? 1 : 0,
                static_cast<unsigned long long>(g.frame()));
    CHECK(pieces >= 200);
    CHECK(g.lines() > 50);
}


// ---------------------------------------------------------------- combat items
static ItemRules testRules() { return ItemRules::defaults(); }
static Effect mk(EffectKind k, uint64_t start, int dur, int mag, StackRule st = StackRule::RefreshMax) {
    Effect e; e.kind = k; e.itemId = 99; e.startFrame = start; e.durationFrames = dur; e.magnitude = mag; e.stack = st; e.seed = 5;
    return e;
}

static void testItemLoadout() {
    Game g(1);
    CHECK(g.rulesVersion() == 0);
    uint32_t h0 = Game(1).stateHash();
    CHECK(g.stateHash() == h0);                                    // no items -> legacy hash
    CHECK(g.setLoadout({{0, 1, 1}, {0, 2, 1}}, testRules()) == LoadoutError::DuplicateSlot);
    CHECK(g.setLoadout({{0, 77, 1}}, testRules()) == LoadoutError::UnknownItem);
    CHECK(g.setLoadout({{0, 1, -1}}, testRules()) == LoadoutError::BadUses);
    CHECK(g.setLoadout({{-1, 1, 1}}, testRules()) == LoadoutError::BadSlot);
    ItemRules bad = testRules(); bad.items[0].durationFrames = 0;
    CHECK(g.setLoadout({{0, 1, 1}}, bad) == LoadoutError::BadItemDef);
    CHECK(g.stateHash() == h0);                                    // failed setLoadout: no change
    CHECK(g.setLoadout({{0, 1, 2}, {1, 4, 1}}, testRules()) == LoadoutError::Ok);
    CHECK(g.rulesVersion() == 1);
    CHECK(g.stateHash() != h0);
    g.step(0);
    CHECK(g.setLoadout({}, testRules()) == LoadoutError::AlreadyStarted);
    ItemState s = g.itemState(0);
    CHECK(s.valid && s.itemId == 1 && s.usesLeft == 2 && s.cooldownRemaining == 0);
    CHECK(!g.itemState(5).valid);
}

static void testItemUseRules() {
    Game g(2);
    g.setLoadout({{0, 1, 2}, {1, 2, 0}, {2, 6, 1}}, testRules());   // GravityUp cd600, GravityDown 0 uses
    for (int i = 0; i < 10; ++i) g.step(0);
    // illegal: no uses left -> rejection, no state change
    uint32_t h = g.stateHash();
    ItemUseResult r = g.tryUseItem(1, g.frame());
    CHECK(r.error == ItemUseError::NoUsesLeft && g.stateHash() == h);
    CHECK(g.tryUseItem(9, g.frame()).error == ItemUseError::NoSuchSlot && g.stateHash() == h);
    CHECK(g.tryUseItem(0, g.frame() - 1).error == ItemUseError::StaleFrame && g.stateHash() == h);
    CHECK(g.tryUseItem(0, g.frame(), TargetRelation::Self).error == ItemUseError::TargetInvalid && g.stateHash() == h);
    CHECK(g.tryUseItem(2, g.frame(), TargetRelation::Ally).error == ItemUseError::TargetInvalid);
    CHECK(targetAllowed(TargetRule::AllEnemies, TargetRelation::Enemy) && targetAllowed(TargetRule::Ally, TargetRelation::Ally));
    CHECK(!targetAllowed(TargetRule::Self, TargetRelation::Enemy));
    r = g.tryUseItem(0, g.frame(), TargetRelation::Enemy);
    CHECK(r.ok() && r.target == TargetRule::Opponent && r.effect.kind == EffectKind::GravityUp &&
          r.effect.startFrame == g.frame() && r.effect.durationFrames == 300 && r.effect.magnitude == 100);
    CHECK(g.stateHash() != h);
    CHECK(g.itemState(0).usesLeft == 1 && g.itemState(0).cooldownRemaining == 600);
    for (int i = 0; i < 599; ++i) g.step(0);
    CHECK(g.itemState(0).cooldownRemaining == 1);
    h = g.stateHash();
    CHECK(g.tryUseItem(0, g.frame()).error == ItemUseError::OnCooldown && g.stateHash() == h);
    CHECK(g.tryUseItem(0, g.frame() + 1).ok());                     // scheduled use exactly at ready frame
    g.step(0);
    CHECK(g.itemState(0).usesLeft == 0 && g.itemState(0).cooldownRemaining == 600);
    CHECK(g.tryUseItem(0, g.frame() + 1000).error == ItemUseError::NoUsesLeft);
    // dead player cannot use
    Game k(11);
    k.setLoadout({{0, 7, 5}}, testRules());
    while (k.alive()) { k.step(InHardDrop); k.step(0); }
    CHECK(k.tryUseItem(0, k.frame()).error == ItemUseError::NotAlive);
    CHECK(k.applyEffect(mk(EffectKind::BoardShake, k.frame(), 10, 1)) == ApplyResult::Rejected);
}

// frames needed for the active piece to fall 3 rows on an empty board
static int fallFrames(Game& g, int rows) {
    int y0 = g.active().y, f = 0;
    while (g.active().y > y0 - rows && f < 1000) { g.step(0); ++f; }
    return f;
}

static void testItemEffects() {
    // Gravity: level 1 = 48 frames/row. Up +100% -> 24. Down +50% -> 72.
    {
        Game base(3), up(3), down(3);
        for (Game* g : {&base, &up, &down}) g->debugSetup(emptyBoard(), {PieceType::O});
        CHECK(up.applyEffect(mk(EffectKind::GravityUp, up.frame(), 10000, 100)) == ApplyResult::Applied);
        CHECK(down.applyEffect(mk(EffectKind::GravityDown, down.frame(), 10000, 50)) == ApplyResult::Applied);
        int fb = fallFrames(base, 3), fu = fallFrames(up, 3), fd = fallFrames(down, 3);
        std::printf("  gravity frames for 3 rows: base %d up %d down %d\n", fb, fu, fd);
        CHECK(fb == 144 && fu == 72 && fd == 216);
    }
    // PreviewHide / BoardShake flags with exact window; expiry.
    {
        Game g(4);
        g.step(0);   // frame 1
        CHECK(g.applyEffect(mk(EffectKind::PreviewHide, 1, 3, 1)) == ApplyResult::Applied);
        CHECK(g.applyEffect(mk(EffectKind::BoardShake, 3, 2, 1)) == ApplyResult::Scheduled);
        CHECK(g.previewHidden() && !g.boardShake());
        g.step(0); CHECK(g.previewHidden() && !g.boardShake());           // 2
        g.step(0); CHECK(g.previewHidden() && g.boardShake());            // 3
        g.step(0); CHECK(g.previewHidden() && g.boardShake());            // 4 (=1+3)
        g.step(0); CHECK(!g.previewHidden() && g.boardShake());           // 5 (=3+2)
        g.step(0); CHECK(!g.boardShake() && g.activeEffects().empty());   // 6
        CHECK(g.preview(5).size() == 5);                                  // data never hidden
    }
    // HoldLock disables hold.
    {
        Game g(5);
        g.applyEffect(mk(EffectKind::HoldLock, g.frame(), 100, 1));
        CHECK(g.holdLocked());
        PieceType cur = g.active().type;
        tap(g, InHold);
        CHECK(g.hold() == PieceType::None && g.active().type == cur);
        for (int i = 0; i < 100; ++i) g.step(0);
        CHECK(!g.holdLocked());
        tap(g, InHold);
        CHECK(g.hold() != PieceType::None);
    }
    // GarbageShield absorbs N, then the rest queues; until-used shield disappears at 0.
    {
        Game g(6);
        CHECK(g.applyEffect(mk(EffectKind::GarbageShield, 0, 0, 4)) == ApplyResult::Applied);
        CHECK(g.shieldRemaining() == 4);
        g.receiveGarbage(3, 1);
        CHECK(g.pendingGarbage() == 0 && g.shieldRemaining() == 1);
        g.receiveGarbage(3, 1);
        CHECK(g.pendingGarbage() == 2 && g.shieldRemaining() == 0 && g.activeEffects().empty());
        for (int i = 0; i < 5000; ++i) g.step(0);   // until-used shield does not expire by time
        Game h(6);
        h.applyEffect(mk(EffectKind::GarbageShield, 0, 0, 2));
        for (int i = 0; i < 5000; ++i) h.step(0);
        CHECK(h.shieldRemaining() == 2);
    }
    // InstantGarbage goes through the normal attack path (shield first, then garbageDelay).
    {
        Game g(7), ref(7);
        CHECK(g.applyEffect(mk(EffectKind::InstantGarbage, 0, 0, 3)) == ApplyResult::Applied);
        ref.receiveGarbage(3, 5);
        CHECK(g.pendingGarbage() == 3 && g.activeEffects().empty());
        Game s(7);
        s.applyEffect(mk(EffectKind::GarbageShield, 0, 0, 2));
        s.applyEffect(mk(EffectKind::InstantGarbage, 0, 0, 3));
        CHECK(s.pendingGarbage() == 1 && s.shieldRemaining() == 0);
        // the generated effect from tryUseItem carries a deterministic seed
        Game u(8), v(8);
        u.setLoadout({{0, 5, 1}}, testRules()); v.setLoadout({{0, 5, 1}}, testRules());
        CHECK(u.tryUseItem(0, 0).effect.seed == v.tryUseItem(0, 0).effect.seed);
    }
    // Past start: clamp keeps the end frame; fully expired -> rejected; late one-shot fires.
    {
        Game g(9);
        for (int i = 0; i < 10; ++i) g.step(0);   // frame 10
        uint32_t h = g.stateHash();
        CHECK(g.applyEffect(mk(EffectKind::BoardShake, 2, 8, 1)) == ApplyResult::Rejected);   // ended at 10
        CHECK(g.stateHash() == h);
        CHECK(g.applyEffect(mk(EffectKind::BoardShake, 5, 7, 1)) == ApplyResult::Clamped);
        auto a = g.activeEffects();
        CHECK(a.size() == 1 && a[0].startFrame == 10 && a[0].endFrame == 12);
        CHECK(g.applyEffect(mk(EffectKind::InstantGarbage, 1, 0, 2)) == ApplyResult::Clamped);
        CHECK(g.pendingGarbage() == 2);
        CHECK(g.applyEffect(mk(EffectKind::None, 10, 5, 1)) == ApplyResult::Rejected);
        CHECK(g.applyEffect(mk(EffectKind::HoldLock, 10, 5, 0)) == ApplyResult::Rejected);
        CHECK(g.applyEffect(mk(EffectKind::HoldLock, 10, 0, 1)) == ApplyResult::Rejected);
    }
}

static void testItemStacking() {
    Game g(10);
    g.applyEffect(mk(EffectKind::GravityUp, 0, 100, 50));
    for (int i = 0; i < 50; ++i) g.step(0);
    g.applyEffect(mk(EffectKind::GravityUp, 50, 100, 30));            // refresh, max magnitude
    auto a = g.activeEffects();
    CHECK(a.size() == 1 && a[0].magnitude == 50 && a[0].endFrame == 150);
    g.applyEffect(mk(EffectKind::GravityUp, 50, 10, 80));
    a = g.activeEffects();
    CHECK(a[0].magnitude == 80 && a[0].endFrame == 60);               // refresh = new end
    g.applyEffect(mk(EffectKind::GarbageShield, 50, 0, 2, StackRule::RefreshAdd));
    g.applyEffect(mk(EffectKind::GarbageShield, 50, 0, 3, StackRule::RefreshAdd));
    CHECK(g.shieldRemaining() == 5);
    g.applyEffect(mk(EffectKind::GarbageShield, 50, 0, 1, StackRule::Replace));
    CHECK(g.shieldRemaining() == 1);
    // hash differs when effects differ
    Game x(10), y(10), z(10);
    x.applyEffect(mk(EffectKind::GravityUp, 0, 100, 50));
    y.applyEffect(mk(EffectKind::GravityUp, 0, 100, 60));
    z.applyEffect(mk(EffectKind::GravityUp, 0, 101, 50));
    CHECK(x.stateHash() != y.stateHash() && x.stateHash() != z.stateHash() && x.stateHash() != Game(10).stateHash());
    Game p(10), q(10);
    p.applyEffect(mk(EffectKind::BoardShake, 5, 10, 1));             // pending also hashed
    q.applyEffect(mk(EffectKind::BoardShake, 6, 10, 1));
    CHECK(p.stateHash() != q.stateHash());
}

// Two peers each simulate both players from the same lockstep input log (keys + item uses).
struct Match {
    Game pl[2];
    Match() : pl{Game(777), Game(778)} {
        const std::vector<LoadoutEntry> lo = {{0, 1, 3}, {1, 4, 2}, {2, 5, 3}, {3, 6, 1}, {4, 2, 1}};
        pl[0].setLoadout(lo, ItemRules::defaults());
        pl[1].setLoadout(lo, ItemRules::defaults());
    }
    // returns number of accepted item uses
    int frame(const uint16_t keys[2], const int itemSlot[2]) {
        int ok = 0;
        for (int p = 0; p < 2; ++p) {
            if (itemSlot[p] < 0) continue;
            ItemUseResult r = pl[p].tryUseItem(itemSlot[p], pl[p].frame());
            if (!r.ok()) continue;
            ++ok;
            Game& tgt = r.target == TargetRule::Self ? pl[p] : pl[1 - p];
            tgt.applyEffect(r.effect);
        }
        for (int p = 0; p < 2; ++p) {
            bool locked = pl[p].step(keys[p]);
            if (locked && pl[p].lastClear().attack > 0)
                pl[1 - p].receiveGarbage(pl[p].lastClear().attack, static_cast<uint32_t>(pl[p].frame()));
        }
        return ok;
    }
    uint32_t hash() const { return pl[0].stateHash() * 31u + pl[1].stateHash(); }
};

static void testItemP2P() {
    Match a, b;
    uint64_t s = 4242;
    int accepted = 0, attempts = 0;
    for (int f = 0; f < 6000; ++f) {
        uint16_t keys[2];
        int slot[2];
        for (int p = 0; p < 2; ++p) {
            keys[p] = static_cast<uint16_t>(mix(s) & 0xFF);
            if (f % 16) keys[p] &= ~InHardDrop;
            slot[p] = (mix(s) % 6 == 0) ? static_cast<int>(mix(s) % 6) : -1;   // slot 5 = none
            if (slot[p] >= 0) ++attempts;
        }
        int ka = a.frame(keys, slot), kb = b.frame(keys, slot);
        accepted += ka;
        if (ka != kb || a.hash() != b.hash()) { CHECK(false); return; }
    }
    std::printf("  p2p items: %d/%d uses accepted, final hash %08x\n", accepted, attempts, a.hash());
    CHECK(accepted > 3 && accepted < attempts);
    // a cheating peer that skips validation (applies an effect with no uses left) desyncs
    Match c, d;
    for (int i = 0; i < 3; ++i) { c.pl[0].tryUseItem(3, c.pl[0].frame()); d.pl[0].tryUseItem(3, d.pl[0].frame()); }
    ItemUseResult r = c.pl[0].tryUseItem(3, c.pl[0].frame());
    CHECK(r.error == ItemUseError::NoUsesLeft);
    d.pl[1].applyEffect(mk(EffectKind::HoldLock, 0, 300, 1));       // cheater applied anyway
    CHECK(c.hash() != d.hash());
}

// ---- regressions for Codex review of Game.h/Game.cpp e494235f ----
// 1. Scheduled effect window is exact: HoldLock S=2 D=1 is in force only for the step 2->3.
static bool holdWorksOnStep(uint64_t pressFrom) {
    Game g(21);
    g.step(0);                                                          // frame 1
    CHECK(g.applyEffect(mk(EffectKind::HoldLock, 2, 1, 1)) == ApplyResult::Scheduled);
    while (g.frame() < pressFrom) g.step(0);
    g.step(InHold);                                                     // pressFrom -> pressFrom+1
    return g.hold() != PieceType::None;
}
static void testScheduledWindow() {
    CHECK(holdWorksOnStep(1));    // step 1->2: not yet in force (old code blocked here)
    CHECK(!holdWorksOnStep(2));   // step 2->3: in force
    CHECK(holdWorksOnStep(3));    // step 3->4: expired
    // immediate (Applied) effect follows the same rule: S=frame()=1, D=1 -> blocks only step 1->2
    Game g(21);
    g.step(0);
    CHECK(g.applyEffect(mk(EffectKind::HoldLock, 1, 1, 1)) == ApplyResult::Applied);
    g.step(InHold);
    CHECK(g.hold() == PieceType::None);
    // reporting: scheduled S=2 D=1 reported at frames 2..3
    Game r(21);
    r.applyEffect(mk(EffectKind::HoldLock, 2, 1, 1));
    r.step(0); CHECK(!r.holdLocked());
    r.step(0); CHECK(r.holdLocked());
    r.step(0); CHECK(r.holdLocked());
    r.step(0); CHECK(!r.holdLocked());
}
// 2. Expire before activate: an expired shield must not be stacked onto.
static void testExpireBeforeActivate() {
    Game g(22);
    CHECK(g.applyEffect(mk(EffectKind::GarbageShield, 0, 1, 10)) == ApplyResult::Applied);
    CHECK(g.applyEffect(mk(EffectKind::GarbageShield, 2, 0, 1, StackRule::RefreshAdd)) == ApplyResult::Scheduled);
    g.step(0); g.step(0);                                               // frame 2
    CHECK(g.shieldRemaining() == 1);
    Game m(22);                                                         // RefreshMax too
    m.applyEffect(mk(EffectKind::GravityUp, 0, 1, 500));
    m.applyEffect(mk(EffectKind::GravityUp, 2, 5, 10));
    m.step(0); m.step(0);
    auto a = m.activeEffects();
    CHECK(a.size() == 1 && a[0].magnitude == 10 && a[0].endFrame == 7);
}
// 3. Numeric bounds; rejection never mutates state.
static void testNumericBounds() {
    Game g(23);
    g.setLoadout({{0, 1, 5}}, testRules());
    uint32_t h = g.stateHash();
    std::vector<uint8_t> sb = g.stateBytes();
    CHECK(g.tryUseItem(0, UINT64_MAX - 1).error == ItemUseError::BadFrame);
    CHECK(g.tryUseItem(0, UINT64_MAX - 1).error == ItemUseError::BadFrame);
    CHECK(g.stateHash() == h && g.stateBytes() == sb && g.itemState(0).usesLeft == 5);
    CHECK(g.tryUseItem(0, kMaxItemFrame).ok());                        // boundary accepted once
    CHECK(g.tryUseItem(0, kMaxItemFrame).error == ItemUseError::OnCooldown);
    CHECK(g.itemState(0).cooldownRemaining == INT32_MAX);
    Game e(24);
    h = e.stateHash(); sb = e.stateBytes();
    CHECK(e.applyEffect(mk(EffectKind::GravityUp, 0, 10, INT_MAX)) == ApplyResult::Rejected);
    CHECK(e.applyEffect(mk(EffectKind::GravityUp, 0, 10, kMaxEffectMagnitude + 1)) == ApplyResult::Rejected);
    CHECK(e.applyEffect(mk(EffectKind::GravityUp, 0, INT_MAX, 10)) == ApplyResult::Rejected);
    CHECK(e.applyEffect(mk(EffectKind::GarbageShield, UINT64_MAX - 1, 5, 1)) == ApplyResult::Rejected);
    CHECK(e.applyEffect(mk(EffectKind::GarbageShield, kMaxItemFrame + 1, 0, 1)) == ApplyResult::Rejected);
    CHECK(e.stateHash() == h && e.stateBytes() == sb);
    // RefreshAdd saturates instead of overflowing
    CHECK(e.applyEffect(mk(EffectKind::GarbageShield, 0, 0, kMaxEffectMagnitude)) == ApplyResult::Applied);
    CHECK(e.applyEffect(mk(EffectKind::GarbageShield, 0, 0, kMaxEffectMagnitude, StackRule::RefreshAdd)) == ApplyResult::Applied);
    CHECK(e.shieldRemaining() == kMaxEffectMagnitude);
    // max-magnitude gravity is safe and fastest
    CHECK(e.applyEffect(mk(EffectKind::GravityUp, 0, 10, kMaxEffectMagnitude)) == ApplyResult::Applied);
    e.step(0);
    // pending list is bounded
    Game p(25);
    for (int i = 0; i < kMaxPendingEffects; ++i)
        CHECK(p.applyEffect(mk(EffectKind::BoardShake, 100 + static_cast<uint64_t>(i), 1, 1)) == ApplyResult::Scheduled);
    h = p.stateHash();
    CHECK(p.applyEffect(mk(EffectKind::BoardShake, 50, 1, 1)) == ApplyResult::Rejected && p.stateHash() == h);
    // setLoadout bounds
    Game l(26);
    h = l.stateHash();
    ItemRules r = testRules();
    r.items[0].magnitude = INT_MAX;
    CHECK(l.setLoadout({{0, 1, 1}}, r) == LoadoutError::BadItemDef);
    r = testRules(); r.items[0].cooldownFrames = INT_MAX;
    CHECK(l.setLoadout({{0, 1, 1}}, r) == LoadoutError::BadItemDef);
    r = testRules(); r.items[0].durationFrames = kMaxEffectDuration + 1;
    CHECK(l.setLoadout({{0, 1, 1}}, r) == LoadoutError::BadItemDef);
    r = testRules(); r.items[1].id = r.items[0].id;                    // duplicate id
    CHECK(l.setLoadout({{0, 1, 1}}, r) == LoadoutError::BadItemDef);
    CHECK(l.setLoadout({{0, 1, kMaxItemUses + 1}}, testRules()) == LoadoutError::BadUses);
    CHECK(l.stateHash() == h && l.rulesVersion() == 0);
}
// 4. SHA-256 (NIST FIPS 180-4 / CAVS vectors) and canonical stateBytes().
static void testSha256AndStateBytes() {
    auto hx = [](const std::string& m) {
        return Sha256::toHex(Sha256::hash(reinterpret_cast<const uint8_t*>(m.data()), m.size()));
    };
    CHECK(hx("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hx("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hx("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(hx("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu") ==
          "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
    {   // one million 'a', fed in uneven chunks
        Sha256 s;
        std::vector<uint8_t> chunk(997, 'a');
        size_t left = 1000000;
        while (left) { size_t n = std::min(left, chunk.size()); s.update(chunk.data(), n); left -= n; }
        CHECK(Sha256::toHex(s.finish()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    }
    // stateBytes: header, determinism, sensitivity, copy, and independence from stateHash
    Game a(31), b(31);
    std::vector<uint8_t> x = a.stateBytes();
    CHECK(x.size() > 6 && x[0] == 'B' && x[1] == 'C' && x[2] == 'S' && x[3] == 'B' && x[4] == 1 && x[5] == 0);
    CHECK(x == b.stateBytes() && x != Game(32).stateBytes());
    uint64_t s = 5;
    for (int f = 0; f < 3000; ++f) {
        uint16_t k = static_cast<uint16_t>(mix(s) & 0xFF);
        if (f % 8) k &= ~InHardDrop;
        a.step(k); b.step(k);
    }
    CHECK(a.stateBytes() == b.stateBytes());
    CHECK(Game(a).stateBytes() == a.stateBytes());
    Game c(a);
    c.receiveGarbage(1, 1);
    CHECK(c.stateBytes() != a.stateBytes());
    Game e1(33), e2(33);                                                // item state is covered
    e2.applyEffect(mk(EffectKind::BoardShake, 9, 1, 1));
    CHECK(e1.stateBytes() != e2.stateBytes());
    Game f1(33), f2(33);                                                // digest of identical runs agrees
    f1.step(InHardDrop); f2.step(InHardDrop);
    CHECK(Sha256::hash(f1.stateBytes()) == Sha256::hash(f2.stateBytes()));
    // fixed layout size for a fresh game without items (documented in STATE_BYTES.md)
    std::printf("  stateBytes fresh size %zu sha256 %s\n", Game(1).stateBytes().size(),
                Sha256::toHex(Sha256::hash(Game(1).stateBytes())).c_str());
}

int main() {
    struct T { const char* name; std::function<void()> fn; };
    std::vector<T> tests = {
        {"determinism", testDeterminism},
        {"bag", testBagFairness},
        {"kicks", testKicks},
        {"scoring", testLineClearScoring},
        {"garbage", testGarbage},
        {"topout", testTopOut},
        {"copy", testCopy},
        {"item_loadout", testItemLoadout},
        {"item_use", testItemUseRules},
        {"item_effects", testItemEffects},
        {"item_stacking", testItemStacking},
        {"item_p2p", testItemP2P},
        {"scheduled_window", testScheduledWindow},
        {"expire_before_activate", testExpireBeforeActivate},
        {"numeric_bounds", testNumericBounds},
        {"sha256_state_bytes", testSha256AndStateBytes},
        {"cpu", [] {
             testCpu(CpuPlayer::Difficulty::Normal, "Normal", 1);
             testCpu(CpuPlayer::Difficulty::Normal, "Normal", 2);
             testCpu(CpuPlayer::Difficulty::Expert, "Expert", 3);
         }},
    };
    for (auto& t : tests) {
        int before = g_fail;
        std::printf("[%s]\n", t.name);
        t.fn();
        std::printf("[%s] %s\n", t.name, g_fail == before ? "PASS" : "FAIL");
    }
    std::printf("%s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail ? 1 : 0;
}
