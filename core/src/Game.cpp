// BlockClash core engine implementation. Pure C++17, integer-only, deterministic.
#include "blockclash/Game.h"
#include "Rng.h"

#include <algorithm>
#include <cstdint>
#include <deque>

namespace blockclash {
namespace {

// Piece shapes in rotation state 0, box coordinates with y pointing DOWN (row 0 = top of box).
struct Shape { int box; Cell c[4]; };
const Shape kShapes[8] = {
    {0, {{0, 0}, {0, 0}, {0, 0}, {0, 0}}},          // None
    {4, {{0, 1}, {1, 1}, {2, 1}, {3, 1}}},          // I
    {2, {{0, 0}, {1, 0}, {0, 1}, {1, 1}}},          // O
    {3, {{1, 0}, {0, 1}, {1, 1}, {2, 1}}},          // T
    {3, {{1, 0}, {2, 0}, {0, 1}, {1, 1}}},          // S
    {3, {{0, 0}, {1, 0}, {1, 1}, {2, 1}}},          // Z
    {3, {{0, 0}, {0, 1}, {1, 1}, {2, 1}}},          // J
    {3, {{2, 0}, {0, 1}, {1, 1}, {2, 1}}},          // L
};

// SRS kick tests, y pointing UP. Index [from][to-direction]: CW uses kCW[from], CCW uses kCCW[from].
using Kicks = Cell[5];
const Kicks kJlstzCW[4] = {
    {{0, 0}, {-1, 0}, {-1, 1}, {0, -2}, {-1, -2}},   // 0->R
    {{0, 0}, {1, 0}, {1, -1}, {0, 2}, {1, 2}},       // R->2
    {{0, 0}, {1, 0}, {1, 1}, {0, -2}, {1, -2}},      // 2->L
    {{0, 0}, {-1, 0}, {-1, -1}, {0, 2}, {-1, 2}},    // L->0
};
const Kicks kJlstzCCW[4] = {
    {{0, 0}, {1, 0}, {1, 1}, {0, -2}, {1, -2}},      // 0->L
    {{0, 0}, {1, 0}, {1, -1}, {0, 2}, {1, 2}},       // R->0
    {{0, 0}, {-1, 0}, {-1, 1}, {0, -2}, {-1, -2}},   // 2->R
    {{0, 0}, {-1, 0}, {-1, -1}, {0, 2}, {-1, 2}},    // L->2
};
const Kicks kICW[4] = {
    {{0, 0}, {-2, 0}, {1, 0}, {-2, -1}, {1, 2}},     // 0->R
    {{0, 0}, {-1, 0}, {2, 0}, {-1, 2}, {2, -1}},     // R->2
    {{0, 0}, {2, 0}, {-1, 0}, {2, 1}, {-1, -2}},     // 2->L
    {{0, 0}, {1, 0}, {-2, 0}, {1, -2}, {-2, 1}},     // L->0
};
const Kicks kICCW[4] = {
    {{0, 0}, {-1, 0}, {2, 0}, {-1, 2}, {2, -1}},     // 0->L
    {{0, 0}, {2, 0}, {-1, 0}, {2, 1}, {-1, -2}},     // R->0
    {{0, 0}, {1, 0}, {-2, 0}, {1, -2}, {-2, 1}},     // 2->R
    {{0, 0}, {-2, 0}, {1, 0}, {-2, -1}, {1, 2}},     // L->2
};
// 180 rotation: simple symmetric kick set (no official standard exists).
const Kicks k180 = {{0, 0}, {0, 1}, {1, 0}, {-1, 0}, {0, -1}};

// Frames per row of gravity by level (integer table; level >= 19 is 1 row per frame).
const int kGravity[] = {48, 43, 38, 33, 28, 23, 18, 13, 8, 6, 5, 5, 5, 4, 4, 4, 3, 3, 3, 2};
int framesPerRow(int level) {
    if (level < 1) level = 1;
    if (level > 19) return 1;
    return kGravity[level - 1];
}

const int kComboAttack[] = {0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 4, 5};

uint32_t crc32(const std::vector<uint8_t>& data) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint8_t b : data) {
        crc ^= b;
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

struct Garbage { int lines; uint32_t holeSeed; uint64_t readyFrame; };

} // namespace

std::array<Cell, 4> ActivePiece::cells() const {
    std::array<Cell, 4> out{};
    if (type == PieceType::None) return out;
    const Shape& s = kShapes[static_cast<int>(type)];
    const int n = s.box;
    for (int i = 0; i < 4; ++i) {
        int cx = s.c[i].x, cy = s.c[i].y;
        for (int r = 0; r < (rotation & 3); ++r) {   // CW rotation in y-down box coordinates
            int nx = n - 1 - cy, ny = cx;
            cx = nx; cy = ny;
        }
        out[i] = {x + cx, y - cy};
    }
    return out;
}

struct Game::Impl {
    Settings set;
    std::vector<uint8_t> board = std::vector<uint8_t>(kCols * kTotalRows, 0);
    ActivePiece piece;
    PieceType holdPiece = PieceType::None;
    bool holdUsed = false;
    std::deque<PieceType> queue;
    uint64_t rng = 0;
    std::deque<Garbage> garbage;
    ClearEvent last;
    uint64_t frame = 0, score = 0;
    int lines = 0;
    bool alive = true;
    // input / timing state
    uint16_t prevKeys = 0;
    int dasDir = 0, dasCounter = 0, lastDir = 0;
    int gravityCounter = 0;
    int lockTimer = 0, lockResets = 0, lowestY = 0;
    bool grounded = false;
    bool lastRotate = false;
    int lastKick = 0;
    int combo = -1;
    bool b2b = false;
    // combat items
    struct Slot { int slot; uint16_t itemId; int uses; bool used; uint64_t lastUse; };
    ItemRules rules;
    std::vector<Slot> slots;                       // sorted by slot
    std::array<ActiveEffect, kEffectKindCount> act{};   // indexed by EffectKind; None = inactive
    std::vector<Effect> pending;                   // scheduled (startFrame > frame), arrival order
    bool itemsTouched = false;                     // gates the hash section (old hashes unchanged)

    const ActiveEffect* eff(EffectKind k) const {
        const ActiveEffect& a = act[static_cast<int>(k)];
        return a.kind == EffectKind::None ? nullptr : &a;
    }
    int effectiveFramesPerRow() const {
        int f = framesPerRow(level());
        if (auto* a = eff(EffectKind::GravityDown)) f = static_cast<int>(static_cast<int64_t>(f) * (100 + a->magnitude) / 100);
        if (auto* a = eff(EffectKind::GravityUp)) f = static_cast<int>(static_cast<int64_t>(f) * 100 / (100 + a->magnitude));
        return std::max(1, f);
    }
    void addGarbage(int n, uint32_t holeSeed) {
        if (n <= 0) return;
        ActiveEffect& sh = act[static_cast<int>(EffectKind::GarbageShield)];
        if (sh.kind != EffectKind::None) {
            const int a = std::min(n, sh.magnitude);
            n -= a; sh.magnitude -= a;
            if (sh.magnitude <= 0) sh = ActiveEffect{};
        }
        if (n > 0) garbage.push_back({n, holeSeed, frame + static_cast<uint64_t>(std::max(0, set.garbageDelay))});
    }
    // Put an effect in force from frame `start` (start <= frame).
    void activate(const Effect& e, uint64_t start, uint64_t end) {
        if (e.kind == EffectKind::InstantGarbage) { addGarbage(e.magnitude, e.seed); return; }
        ActiveEffect& a = act[static_cast<int>(e.kind)];
        ActiveEffect n{e.kind, e.itemId, start, end, e.magnitude};
        if (a.kind != EffectKind::None && e.stack != StackRule::Replace) {
            // Both operands are within [1, kMaxEffectMagnitude] (validated), so the sum cannot
            // overflow; it saturates at the documented maximum.
            n.magnitude = e.stack == StackRule::RefreshAdd ? std::min(kMaxEffectMagnitude, a.magnitude + e.magnitude)
                                                           : std::max(a.magnitude, e.magnitude);
        }
        a = n;
    }
    static uint64_t endOf(const Effect& e) {
        if (e.kind == EffectKind::GarbageShield && e.durationFrames <= 0) return UINT64_MAX;
        return e.startFrame + static_cast<uint64_t>(std::max(0, e.durationFrames));
    }
    // Timing convention (see Game.h): expiry runs right after ++frame, BEFORE the frame's logic;
    // activation of scheduled effects runs AFTER the frame's logic, so an effect scheduled for S
    // is first in force during the step that leaves frame S.
    void expireEffects() {
        for (auto& a : act)
            if (a.kind != EffectKind::None && a.endFrame < frame) a = ActiveEffect{};
    }
    void activatePending() {
        expireEffects();   // expire first, then activate/stack (never stack onto an expired effect)
        for (size_t i = 0; i < pending.size();) {
            if (pending[i].startFrame <= frame) {
                Effect e = pending[i];
                pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(i));
                activate(e, e.startFrame, endOf(e));
            } else {
                ++i;
            }
        }
    }

    int level() const { return std::max(1, set.startLevel) + lines / 10; }

    bool filled(int x, int y) const {
        if (x < 0 || x >= kCols || y < 0) return true;
        if (y >= kTotalRows) return false;
        return board[y * kCols + x] != 0;
    }
    bool fits(const ActivePiece& p) const {
        for (auto c : p.cells())
            if (filled(c.x, c.y) || c.y >= kTotalRows) return false;
        return true;
    }

    void refill() {
        while (queue.size() < 14) {
            PieceType bag[7] = {PieceType::I, PieceType::O, PieceType::T, PieceType::S,
                                PieceType::Z, PieceType::J, PieceType::L};
            for (int i = 6; i > 0; --i)
                std::swap(bag[i], bag[detail::rngBelow(rng, static_cast<uint32_t>(i + 1))]);
            for (auto t : bag) queue.push_back(t);
        }
    }

    void resetPieceState() {
        gravityCounter = 0; lockTimer = 0; lockResets = 0; grounded = false;
        lastRotate = false; lastKick = 0;
        lowestY = piece.y;
    }

    // Place a piece at its spawn position. Returns false (and kills) on block-out.
    bool spawn(PieceType t) {
        piece = ActivePiece{};
        piece.type = t;
        piece.x = (t == PieceType::O) ? 4 : 3;
        piece.y = kRows + 1;
        if (!fits(piece)) {
            ++piece.y;
            if (!fits(piece)) { alive = false; return false; }
        }
        resetPieceState();
        // Spawn drop: bring the piece one row down into view immediately if possible.
        ActivePiece down = piece; --down.y;
        if (fits(down)) { piece = down; lowestY = piece.y; }
        return true;
    }

    void spawnNext() {
        refill();
        PieceType t = queue.front();
        queue.pop_front();
        refill();
        spawn(t);
    }

    bool onGround() const { ActivePiece p = piece; --p.y; return !fits(p); }

    void afterMove() {
        // Lock delay reset rule: successful move/rotation resets the timer while resets remain.
        if (grounded || lockTimer > 0) {
            if (lockResets < set.maxLockResets) { lockTimer = 0; ++lockResets; }
        }
    }

    bool shift(int dx) {
        ActivePiece p = piece; p.x += dx;
        if (!fits(p)) return false;
        piece = p; lastRotate = false; afterMove();
        return true;
    }

    bool fall() {
        ActivePiece p = piece; --p.y;
        if (!fits(p)) return false;
        piece = p; lastRotate = false;
        if (piece.y < lowestY) { lowestY = piece.y; lockResets = 0; lockTimer = 0; }
        return true;
    }

    void rotate(int dir) {   // 1 = CW, 3 = CCW, 2 = 180
        if (piece.type == PieceType::O) return;   // O never moves on rotation
        const int from = piece.rotation;
        const Cell* kicks;
        if (dir == 2) kicks = k180;
        else if (piece.type == PieceType::I) kicks = (dir == 1) ? kICW[from] : kICCW[from];
        else kicks = (dir == 1) ? kJlstzCW[from] : kJlstzCCW[from];
        for (int i = 0; i < 5; ++i) {
            ActivePiece p = piece;
            p.rotation = static_cast<uint8_t>((from + dir) & 3);
            p.x += kicks[i].x; p.y += kicks[i].y;
            if (fits(p)) {
                piece = p; lastRotate = true; lastKick = i;
                if (piece.y < lowestY) { lowestY = piece.y; lockResets = 0; lockTimer = 0; }
                afterMove();
                return;
            }
        }
    }

    void doHold() {
        if (holdUsed) return;
        PieceType cur = piece.type;
        holdUsed = true;
        if (holdPiece == PieceType::None) { holdPiece = cur; spawnNext(); }
        else { PieceType h = holdPiece; holdPiece = cur; spawn(h); }
    }

    // T-spin check per 3-corner rule; returns 0 none, 1 mini, 2 full.
    int tSpinKind() const {
        if (piece.type != PieceType::T || !lastRotate) return 0;
        const int x = piece.x, y = piece.y;
        // corners in box coords (y-down): TL, TR, BR, BL
        const bool c[4] = {filled(x, y), filled(x + 2, y), filled(x + 2, y - 2), filled(x, y - 2)};
        int n = c[0] + c[1] + c[2] + c[3];
        if (n < 3) return 0;
        // front corners (the side the T points to) per rotation 0:up R:right 2:down L:left
        static const int front[4][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}};
        const int r = piece.rotation & 3;
        if ((c[front[r][0]] && c[front[r][1]]) || lastKick == 4) return 2;
        return 1;
    }

    void insertGarbage() {
        while (!garbage.empty() && garbage.front().readyFrame <= frame) {
            Garbage g = garbage.front();
            garbage.pop_front();
            uint64_t s = g.holeSeed;
            const int hole = static_cast<int>(detail::rngBelow(s, kCols));
            for (int n = 0; n < g.lines; ++n) {
                for (int x = 0; x < kCols; ++x)
                    if (board[(kTotalRows - 1) * kCols + x]) alive = false;   // pushed out the top
                std::move_backward(board.begin(), board.end() - kCols, board.end());
                for (int x = 0; x < kCols; ++x) board[x] = (x == hole) ? 0 : kGarbageCell;
            }
        }
    }

    void lockPiece() {
        const int ts = tSpinKind();
        bool allAbove = true;
        for (auto c : piece.cells()) {
            board[c.y * kCols + c.x] = static_cast<uint8_t>(piece.type);
            if (c.y < kRows) allAbove = false;
        }
        // clear lines
        int cleared = 0;
        for (int y = 0; y < kTotalRows;) {
            bool full = true;
            for (int x = 0; x < kCols; ++x) if (!board[y * kCols + x]) { full = false; break; }
            if (full) {
                std::move(board.begin() + (y + 1) * kCols, board.end(), board.begin() + y * kCols);
                std::fill(board.end() - kCols, board.end(), 0);
                ++cleared;
            } else {
                ++y;
            }
        }
        ClearEvent ev;
        ev.lines = cleared;
        ev.tSpin = ts == 2;
        ev.tSpinMini = ts == 1;
        const int lvl = level();
        int base = 0, attack = 0;
        if (ts == 2) {
            static const int sc[4] = {400, 800, 1200, 1600};
            static const int at[4] = {0, 2, 4, 6};
            base = sc[std::min(cleared, 3)]; attack = at[std::min(cleared, 3)];
        } else if (ts == 1) {
            static const int sc[3] = {100, 200, 400};
            static const int at[3] = {0, 0, 1};
            base = sc[std::min(cleared, 2)]; attack = at[std::min(cleared, 2)];
        } else {
            static const int sc[5] = {0, 100, 300, 500, 800};
            static const int at[5] = {0, 0, 1, 2, 4};
            base = sc[std::min(cleared, 4)]; attack = at[std::min(cleared, 4)];
        }
        uint64_t gained = static_cast<uint64_t>(base) * lvl;
        if (cleared > 0) {
            const bool difficult = cleared == 4 || ts != 0;
            if (difficult && b2b) { ev.backToBack = true; gained = gained * 3 / 2; ++attack; }
            b2b = difficult;
            ++combo;
            ev.combo = combo;
            attack += kComboAttack[std::min(combo, 11)];
            gained += static_cast<uint64_t>(50) * combo * lvl;
            bool empty = std::all_of(board.begin(), board.end(), [](uint8_t v) { return v == 0; });
            if (empty) { ev.perfectClear = true; attack += 10; gained += 3000ull * lvl; }
        } else {
            combo = -1;
            ev.combo = -1;
        }
        score += gained;
        lines += cleared;
        // Attack cancels own pending garbage first (oldest first).
        while (attack > 0 && !garbage.empty()) {
            int c = std::min(attack, garbage.front().lines);
            attack -= c;
            garbage.front().lines -= c;
            if (garbage.front().lines == 0) garbage.pop_front();
        }
        ev.attack = attack;
        last = ev;
        if (cleared == 0) insertGarbage();
        if (allAbove && cleared == 0) alive = false;   // lock out: piece locked entirely above view
        holdUsed = false;
        if (alive) spawnNext();
    }

    void hardDrop() {
        int n = 0;
        while (fall()) ++n;
        if (n > 0) lastRotate = false;
        score += 2ull * n;
        lockPiece();
    }

    bool step(uint16_t keys) {
        if (!alive) return false;
        ++frame;
        expireEffects();
        const bool locked = stepLogic(keys);
        activatePending();
        return locked;
    }

    bool stepLogic(uint16_t keys) {
        const uint16_t pressed = keys & ~prevKeys;
        prevKeys = keys;
        const PieceType before = piece.type;
        (void)before;

        if ((pressed & InHold) && !eff(EffectKind::HoldLock)) doHold();
        if (!alive) return false;
        if (pressed & InRotateCW) rotate(1);
        if (pressed & InRotateCCW) rotate(3);
        if (pressed & InRotate180) rotate(2);

        // Horizontal movement with DAS/ARR.
        const bool l = keys & InLeft, r = keys & InRight;
        if (pressed & InLeft) lastDir = -1;
        if (pressed & InRight) lastDir = 1;
        int dir = 0;
        if (l && r) dir = lastDir; else if (l) dir = -1; else if (r) dir = 1;
        if (dir == 0) {
            dasDir = 0; dasCounter = 0;
        } else if (dir != dasDir) {
            dasDir = dir; dasCounter = 0;
            shift(dir);
        } else {
            ++dasCounter;
            if (dasCounter >= set.das) {
                if (set.arr <= 0) { while (shift(dir)) {} }
                else if ((dasCounter - set.das) % set.arr == 0) shift(dir);
            }
        }

        if (pressed & InHardDrop) { hardDrop(); return true; }

        // Gravity / soft drop.
        if (keys & InSoftDrop) {
            if (fall()) { score += 1; gravityCounter = 0; }
        } else if (++gravityCounter >= effectiveFramesPerRow()) {
            gravityCounter = 0;
            fall();
        }

        // Lock delay.
        grounded = onGround();
        if (grounded) {
            if (++lockTimer >= set.lockDelay) { lockPiece(); return true; }
        } else {
            lockTimer = 0;
        }
        return false;
    }

    std::vector<uint8_t> serialize() const {
        std::vector<uint8_t> o(board);
        auto put = [&o](uint64_t v, int bytes) {
            for (int i = 0; i < bytes; ++i) o.push_back(static_cast<uint8_t>(v >> (8 * i)));
        };
        put(static_cast<uint8_t>(piece.type), 1); put(static_cast<uint32_t>(piece.x), 4);
        put(static_cast<uint32_t>(piece.y), 4); put(piece.rotation, 1);
        put(static_cast<uint8_t>(holdPiece), 1); put(holdUsed, 1);
        put(queue.size(), 4);
        for (auto t : queue) put(static_cast<uint8_t>(t), 1);
        put(rng, 8);
        put(garbage.size(), 4);
        for (auto& g : garbage) { put(static_cast<uint32_t>(g.lines), 4); put(g.holeSeed, 4); put(g.readyFrame, 8); }
        put(frame, 8); put(score, 8); put(static_cast<uint32_t>(lines), 4); put(alive, 1);
        put(prevKeys, 2);
        for (int v : {dasDir, dasCounter, lastDir, gravityCounter, lockTimer, lockResets, lowestY,
                      lastKick, combo, set.das, set.arr, set.lockDelay, set.maxLockResets,
                      set.startLevel, set.garbageDelay})
            put(static_cast<uint32_t>(v), 4);
        put(grounded, 1); put(lastRotate, 1); put(b2b, 1);
        if (itemsTouched) {   // appended only once items are in play: pre-item hashes unchanged
            put(0x49544D53u, 4);   // "ITMS"
            put(static_cast<uint32_t>(rules.rulesVersion), 4);
            put(rules.items.size(), 4);
            for (auto& it : rules.items) {
                put(it.id, 2); put(static_cast<uint8_t>(it.kind), 1);
                put(static_cast<uint32_t>(it.cooldownFrames), 4); put(static_cast<uint32_t>(it.durationFrames), 4);
                put(static_cast<uint32_t>(it.magnitude), 4);
                put(static_cast<uint8_t>(it.target), 1); put(static_cast<uint8_t>(it.stack), 1);
            }
            put(slots.size(), 4);
            for (auto& sl : slots) {
                put(static_cast<uint32_t>(sl.slot), 4); put(sl.itemId, 2); put(static_cast<uint32_t>(sl.uses), 4);
                put(sl.used, 1); put(sl.lastUse, 8);
            }
            for (auto& a : act) {
                put(static_cast<uint8_t>(a.kind), 1); put(a.itemId, 2); put(a.startFrame, 8);
                put(a.endFrame, 8); put(static_cast<uint32_t>(a.magnitude), 4);
            }
            put(pending.size(), 4);
            for (auto& e : pending) {
                put(static_cast<uint8_t>(e.kind), 1); put(e.itemId, 2); put(e.startFrame, 8);
                put(static_cast<uint32_t>(e.durationFrames), 4); put(static_cast<uint32_t>(e.magnitude), 4);
                put(static_cast<uint8_t>(e.stack), 1); put(e.seed, 4);
            }
        }
        return o;
    }
};

Game::Game(uint64_t seed, Settings settings) : d_(std::make_unique<Impl>()) {
    d_->set = settings;
    d_->rng = seed;
    d_->spawnNext();
}
Game::Game(const Game& o) : d_(std::make_unique<Impl>(*o.d_)) {}
Game& Game::operator=(const Game& o) {
    if (this != &o) d_ = std::make_unique<Impl>(*o.d_);
    return *this;
}
Game::Game(Game&&) noexcept = default;
Game& Game::operator=(Game&&) noexcept = default;
Game::~Game() = default;

bool Game::step(uint16_t heldKeys) { return d_->step(heldKeys); }

void Game::receiveGarbage(int lines, uint32_t holeSeed) {
    d_->addGarbage(lines, holeSeed);   // GarbageShield absorbs first
}

uint8_t Game::cell(int x, int y) const {
    if (x < 0 || x >= kCols || y < 0 || y >= kTotalRows) return 0;
    return d_->board[y * kCols + x];
}
const std::vector<uint8_t>& Game::board() const { return d_->board; }
const ActivePiece& Game::active() const { return d_->piece; }
ActivePiece Game::ghost() const {
    ActivePiece g = d_->piece;
    if (g.type == PieceType::None) return g;
    for (;;) { ActivePiece n = g; --n.y; if (!d_->fits(n)) break; g = n; }
    return g;
}
PieceType Game::hold() const { return d_->holdPiece; }
bool Game::holdUsed() const { return d_->holdUsed; }
std::vector<PieceType> Game::preview(int n) const {
    std::vector<PieceType> out;
    for (int i = 0; i < n && i < static_cast<int>(d_->queue.size()); ++i) out.push_back(d_->queue[i]);
    return out;
}
int Game::pendingGarbage() const {
    int s = 0;
    for (auto& g : d_->garbage) s += g.lines;
    return s;
}
const ClearEvent& Game::lastClear() const { return d_->last; }
uint64_t Game::frame() const { return d_->frame; }
uint64_t Game::score() const { return d_->score; }
int Game::lines() const { return d_->lines; }
int Game::level() const { return d_->level(); }
bool Game::alive() const { return d_->alive; }
uint32_t Game::stateHash() const { return crc32(d_->serialize()); }

// Canonical state bytes, version 1. Every field is fixed-width little-endian; signed ints are
// two's-complement int32; bools are one byte 0/1; sequences carry an explicit u32 count.
// Field order and widths are normative: see core/docs/STATE_BYTES.md (keep both in sync).
std::vector<uint8_t> Game::stateBytes() const {
    const Impl& d = *d_;
    std::vector<uint8_t> o;
    o.reserve(1024);
    auto u = [&o](uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) o.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    auto i32 = [&u](int v) { u(static_cast<uint32_t>(static_cast<int32_t>(v)), 4); };
    auto b = [&u](bool v) { u(v ? 1u : 0u, 1); };
    // header
    u(0x42534342u, 4);                 // magic: bytes 42 43 53 42 = ASCII "BCSB"
    u(kStateBytesVersion, 2);
    // settings
    for (int v : {d.set.das, d.set.arr, d.set.lockDelay, d.set.maxLockResets, d.set.startLevel, d.set.garbageDelay}) i32(v);
    // board
    u(d.board.size(), 4);
    o.insert(o.end(), d.board.begin(), d.board.end());
    // active piece, hold
    u(static_cast<uint8_t>(d.piece.type), 1); i32(d.piece.x); i32(d.piece.y); u(d.piece.rotation, 1);
    u(static_cast<uint8_t>(d.holdPiece), 1); b(d.holdUsed);
    // queue, rng
    u(d.queue.size(), 4);
    for (auto t : d.queue) u(static_cast<uint8_t>(t), 1);
    u(d.rng, 8);
    // incoming garbage
    u(d.garbage.size(), 4);
    for (auto& g : d.garbage) { i32(g.lines); u(g.holeSeed, 4); u(g.readyFrame, 8); }
    // counters
    u(d.frame, 8); u(d.score, 8); i32(d.lines); b(d.alive);
    // input / timing
    u(d.prevKeys, 2);
    for (int v : {d.dasDir, d.dasCounter, d.lastDir, d.gravityCounter, d.lockTimer, d.lockResets, d.lowestY,
                  d.lastKick, d.combo})
        i32(v);
    b(d.grounded); b(d.lastRotate); b(d.b2b);
    // last clear event
    i32(d.last.lines); b(d.last.tSpin); b(d.last.tSpinMini); b(d.last.backToBack); b(d.last.perfectClear);
    i32(d.last.combo); i32(d.last.attack);
    // combat items (always present)
    b(d.itemsTouched);
    i32(d.rules.rulesVersion);
    u(d.rules.items.size(), 4);
    for (auto& it : d.rules.items) {
        u(it.id, 2); u(static_cast<uint8_t>(it.kind), 1); i32(it.cooldownFrames); i32(it.durationFrames);
        i32(it.magnitude); u(static_cast<uint8_t>(it.target), 1); u(static_cast<uint8_t>(it.stack), 1);
    }
    u(d.slots.size(), 4);
    for (auto& sl : d.slots) { i32(sl.slot); u(sl.itemId, 2); i32(sl.uses); b(sl.used); u(sl.lastUse, 8); }
    u(d.act.size(), 4);
    for (auto& a : d.act) {
        u(static_cast<uint8_t>(a.kind), 1); u(a.itemId, 2); u(a.startFrame, 8); u(a.endFrame, 8); i32(a.magnitude);
    }
    u(d.pending.size(), 4);
    for (auto& e : d.pending) {
        u(static_cast<uint8_t>(e.kind), 1); u(e.itemId, 2); u(e.startFrame, 8); i32(e.durationFrames);
        i32(e.magnitude); u(static_cast<uint8_t>(e.stack), 1); u(e.seed, 4);
    }
    return o;
}

void Game::debugSetup(const std::vector<uint8_t>& board, const std::vector<PieceType>& nextPieces) {
    Impl& d = *d_;
    if (board.size() == d.board.size()) d.board = board;
    for (auto it = nextPieces.rbegin(); it != nextPieces.rend(); ++it) d.queue.push_front(*it);
    d.alive = true;
    d.spawnNext();
}

// ---------------------------------------------------------------- combat items
bool targetAllowed(TargetRule rule, TargetRelation rel) {
    switch (rule) {
    case TargetRule::Self: return rel == TargetRelation::Self;
    case TargetRule::Opponent:
    case TargetRule::AllEnemies: return rel == TargetRelation::Enemy;
    case TargetRule::Ally: return rel == TargetRelation::Ally;
    }
    return false;
}

const ItemDef* ItemRules::find(uint16_t id) const {
    for (auto& it : items) if (it.id == id) return &it;
    return nullptr;
}

ItemRules ItemRules::defaults() {
    ItemRules r;
    r.rulesVersion = 1;
    //            id  kind                        cooldown  duration  magnitude  target
    r.items = {
        {1, EffectKind::GravityUp,      600, 300, 100, TargetRule::Opponent,   StackRule::RefreshMax},
        {2, EffectKind::GravityDown,    900, 300,  50, TargetRule::Self,       StackRule::RefreshMax},
        {3, EffectKind::PreviewHide,    600, 240,   1, TargetRule::Opponent,   StackRule::RefreshMax},
        {4, EffectKind::GarbageShield, 1200,   0,   4, TargetRule::Self,       StackRule::RefreshMax},
        {5, EffectKind::InstantGarbage, 900,   0,   2, TargetRule::Opponent,   StackRule::RefreshMax},
        {6, EffectKind::HoldLock,       600, 300,   1, TargetRule::AllEnemies, StackRule::RefreshMax},
        {7, EffectKind::BoardShake,     300, 120,   1, TargetRule::Opponent,   StackRule::RefreshMax},
    };
    return r;
}

LoadoutError Game::setLoadout(const std::vector<LoadoutEntry>& loadout, const ItemRules& rules) {
    Impl& d = *d_;
    if (d.frame != 0) return LoadoutError::AlreadyStarted;
    for (auto& it : rules.items) {
        const int k = static_cast<int>(it.kind);
        if (k <= 0 || k >= kEffectKindCount || it.cooldownFrames < 0 || it.cooldownFrames > kMaxItemCooldown ||
            it.magnitude <= 0 || it.magnitude > kMaxEffectMagnitude || it.durationFrames > kMaxEffectDuration ||
            static_cast<int>(it.target) > 3 || static_cast<int>(it.stack) > 2)
            return LoadoutError::BadItemDef;
        const bool needsDuration = it.kind != EffectKind::GarbageShield && it.kind != EffectKind::InstantGarbage;
        if (needsDuration && it.durationFrames <= 0) return LoadoutError::BadItemDef;
        if (rules.find(it.id) != &it) return LoadoutError::BadItemDef;   // duplicate id
    }
    std::vector<Impl::Slot> slots;
    for (auto& e : loadout) {
        if (e.slot < 0) return LoadoutError::BadSlot;
        if (e.uses < 0 || e.uses > kMaxItemUses) return LoadoutError::BadUses;
        if (!rules.find(e.itemId)) return LoadoutError::UnknownItem;
        for (auto& s : slots) if (s.slot == e.slot) return LoadoutError::DuplicateSlot;
        slots.push_back({e.slot, e.itemId, e.uses, false, 0});
    }
    std::sort(slots.begin(), slots.end(), [](const Impl::Slot& a, const Impl::Slot& b) { return a.slot < b.slot; });
    d.rules = rules;
    d.slots = std::move(slots);
    d.itemsTouched = true;
    return LoadoutError::Ok;
}

ItemUseResult Game::tryUseItem(int slot, uint64_t frame) {
    const Impl::Slot* s = nullptr;
    for (auto& x : d_->slots) if (x.slot == slot) s = &x;
    const ItemDef* def = s ? d_->rules.find(s->itemId) : nullptr;
    TargetRelation rel = TargetRelation::Self;
    if (def) rel = def->target == TargetRule::Self ? TargetRelation::Self
                 : def->target == TargetRule::Ally ? TargetRelation::Ally : TargetRelation::Enemy;
    return tryUseItem(slot, frame, rel);
}

ItemUseResult Game::tryUseItem(int slot, uint64_t frame, TargetRelation targetRelation) {
    Impl& d = *d_;
    ItemUseResult r;
    Impl::Slot* s = nullptr;
    for (auto& x : d.slots) if (x.slot == slot) s = &x;
    const ItemDef* def = s ? d.rules.find(s->itemId) : nullptr;
    if (!s || !def) { r.error = ItemUseError::NoSuchSlot; return r; }
    r.target = def->target;
    if (!d.alive) { r.error = ItemUseError::NotAlive; return r; }
    if (frame < d.frame) { r.error = ItemUseError::StaleFrame; return r; }
    if (frame > kMaxItemFrame) { r.error = ItemUseError::BadFrame; return r; }   // lastUse+cooldown can't wrap
    if (s->uses <= 0) { r.error = ItemUseError::NoUsesLeft; return r; }
    if (s->used && frame < s->lastUse + static_cast<uint64_t>(def->cooldownFrames)) { r.error = ItemUseError::OnCooldown; return r; }
    if (!targetAllowed(def->target, targetRelation)) { r.error = ItemUseError::TargetInvalid; return r; }
    --s->uses;
    s->used = true;
    s->lastUse = frame;
    uint64_t sd = frame ^ (static_cast<uint64_t>(def->id) << 48) ^ (static_cast<uint64_t>(static_cast<uint32_t>(slot)) << 32) ^
                  static_cast<uint64_t>(static_cast<uint32_t>(s->uses));
    r.error = ItemUseError::Ok;
    r.effect = {def->kind, def->id, frame, def->durationFrames, def->magnitude, def->stack,
                static_cast<uint32_t>(detail::splitmix64(sd))};
    return r;
}

ApplyResult Game::applyEffect(const Effect& e) {
    Impl& d = *d_;
    const int k = static_cast<int>(e.kind);
    if (!d.alive || k <= 0 || k >= kEffectKindCount || e.magnitude <= 0 || e.magnitude > kMaxEffectMagnitude ||
        e.durationFrames > kMaxEffectDuration || e.startFrame > kMaxItemFrame || static_cast<int>(e.stack) > 2)
        return ApplyResult::Rejected;
    const bool oneShot = e.kind == EffectKind::InstantGarbage;
    const bool untilUsed = e.kind == EffectKind::GarbageShield && e.durationFrames <= 0;
    if (!oneShot && !untilUsed && e.durationFrames <= 0) return ApplyResult::Rejected;
    if (e.startFrame > d.frame) {
        if (d.pending.size() >= static_cast<size_t>(kMaxPendingEffects)) return ApplyResult::Rejected;
        d.pending.push_back(e);
        d.itemsTouched = true;
        return ApplyResult::Scheduled;
    }
    const uint64_t end = Impl::endOf(e);
    if (!oneShot && end <= d.frame && e.startFrame < d.frame) return ApplyResult::Rejected;   // expired
    d.itemsTouched = true;
    d.activate(e, d.frame, end);
    return e.startFrame < d.frame ? ApplyResult::Clamped : ApplyResult::Applied;
}

std::vector<ActiveEffect> Game::activeEffects() const {
    std::vector<ActiveEffect> out;
    for (auto& a : d_->act) if (a.kind != EffectKind::None) out.push_back(a);
    return out;
}

ItemState Game::itemState(int slot) const {
    for (auto& s : d_->slots) {
        if (s.slot != slot) continue;
        ItemState st{s.itemId, s.uses, 0, true};
        const ItemDef* def = d_->rules.find(s.itemId);
        if (def && s.used) {
            const uint64_t ready = s.lastUse + static_cast<uint64_t>(def->cooldownFrames);
            st.cooldownRemaining = ready > d_->frame ? static_cast<int>(std::min<uint64_t>(ready - d_->frame, INT32_MAX)) : 0;
        }
        return st;
    }
    return {};
}

int Game::rulesVersion() const { return d_->rules.rulesVersion; }
bool Game::previewHidden() const { return d_->eff(EffectKind::PreviewHide) != nullptr; }
bool Game::holdLocked() const { return d_->eff(EffectKind::HoldLock) != nullptr; }
bool Game::boardShake() const { return d_->eff(EffectKind::BoardShake) != nullptr; }
int Game::shieldRemaining() const {
    auto* a = d_->eff(EffectKind::GarbageShield);
    return a ? a->magnitude : 0;
}

} // namespace blockclash
