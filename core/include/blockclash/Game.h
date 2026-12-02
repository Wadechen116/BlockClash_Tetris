// BlockClash core engine — public API contract (pure C++17, no Qt).
// Deterministic: same seed + same per-frame input sequence => identical state.
#pragma once
#include <array>
#include <memory>
#include <cstdint>
#include <vector>

namespace blockclash {

constexpr int kCols = 10;
constexpr int kRows = 20;        // visible rows
constexpr int kBufferRows = 4;   // hidden rows above the visible field
constexpr int kTotalRows = kRows + kBufferRows;
constexpr int kTicksPerSecond = 60;

enum class PieceType : uint8_t { None = 0, I, O, T, S, Z, J, L };
constexpr uint8_t kGarbageCell = 8;

enum InputBits : uint16_t {
    InLeft = 1 << 0, InRight = 1 << 1, InSoftDrop = 1 << 2, InHardDrop = 1 << 3,
    InRotateCW = 1 << 4, InRotateCCW = 1 << 5, InRotate180 = 1 << 6, InHold = 1 << 7,
};

struct Cell { int x; int y; };   // y = 0 is the bottom row

struct ActivePiece {
    PieceType type = PieceType::None;
    int x = 0, y = 0;            // origin of the rotation box
    uint8_t rotation = 0;        // 0..3
    std::array<Cell, 4> cells() const;
};

struct ClearEvent {              // filled by step() when a piece locks
    int lines = 0;
    bool tSpin = false, tSpinMini = false, backToBack = false, perfectClear = false;
    int combo = -1;              // -1 = no combo chain
    int attack = 0;              // garbage lines to send (after cancelling own pending)
};

struct Settings {
    int das = 10, arr = 2;       // frames (delayed auto shift / auto repeat rate)
    int lockDelay = 30, maxLockResets = 15;
    int startLevel = 1;
    int garbageDelay = 30;       // frames before received garbage becomes insertable
};


// ---------------------------------------------------------------- combat items (additive)
// Data-driven: behaviour comes from EffectKind + ItemDef numbers, never from a sku.
// Timing convention (single rule for EVERY kind, whether applied immediately or scheduled):
// an effect with startFrame S and durationFrames D is IN FORCE for exactly the D steps whose
// pre-step frame() is S .. S+D-1 (they advance frame() to S+1 .. S+D). It is REPORTED by
// activeEffects()/flags while S <= frame() <= S+D (endFrame = S+D = last reported frame).
// Inside step(): (1) ++frame, (2) effects with endFrame < frame() expire, (3) the frame's game
// logic runs with the effects now active, (4) scheduled effects with startFrame <= frame() are
// activated (stacking against what is still active after (2)). So a scheduled effect never
// influences the step that reaches its startFrame; it is first used by the step leaving it.
// Numeric bounds (enforced by setLoadout/applyEffect/tryUseItem; violations are rejected and
// change nothing): magnitude 1..kMaxEffectMagnitude, durationFrames <= kMaxEffectDuration,
// cooldownFrames 0..kMaxItemCooldown, uses 0..kMaxItemUses, item frames <= kMaxItemFrame,
// at most kMaxPendingEffects scheduled effects. RefreshAdd saturates at kMaxEffectMagnitude.
constexpr int kMaxEffectMagnitude = 10000;
constexpr int kMaxEffectDuration = 60 * 60 * kTicksPerSecond;   // 1 hour of frames
constexpr int kMaxItemCooldown = 60 * 60 * kTicksPerSecond;
constexpr int kMaxItemUses = 65535;
constexpr uint64_t kMaxItemFrame = uint64_t(1) << 62;           // far beyond any real match
constexpr int kMaxPendingEffects = 256;
enum class EffectKind : uint8_t {
    None = 0,
    GravityUp,       // magnitude = extra speed %, frames/row = max(1, base*100/(100+m))
    GravityDown,     // magnitude = slow-down %,   frames/row = base*(100+m)/100
    PreviewHide,     // renderer flag previewHidden(); preview() itself is unchanged
    GarbageShield,   // absorbs up to magnitude incoming garbage lines; durationFrames<=0 = until used
    InstantGarbage,  // one-shot: magnitude lines through receiveGarbage() (shield/cancel apply)
    HoldLock,        // InHold is ignored while active
    BoardShake,      // visual only: flag boardShake()
};
constexpr int kEffectKindCount = 8;
enum class TargetRule : uint8_t { Self = 0, Opponent, AllEnemies, Ally };
enum class TargetRelation : uint8_t { Self = 0, Enemy, Ally };   // caller-resolved
enum class StackRule : uint8_t {   // same kind already active:
    RefreshMax = 0,   // duration refreshed (new end), magnitude = max(old, new)   [default]
    RefreshAdd,       // duration refreshed, magnitude = old + new
    Replace,          // new effect replaces old entirely
};

struct ItemDef {
    uint16_t id = 0;
    EffectKind kind = EffectKind::None;
    int cooldownFrames = 0;
    int durationFrames = 0;
    int magnitude = 0;
    TargetRule target = TargetRule::Self;
    StackRule stack = StackRule::RefreshMax;
};

struct ItemRules {                   // the data table; both peers must hold an identical copy
    int rulesVersion = 0;
    std::vector<ItemDef> items;
    const ItemDef* find(uint16_t id) const;
    static ItemRules defaults();     // rulesVersion 1, ids 1..7 one per EffectKind (see Game.cpp)
};

struct LoadoutEntry { int slot = 0; uint16_t itemId = 0; int uses = 0; };

enum class LoadoutError : uint8_t { Ok = 0, AlreadyStarted, BadSlot, DuplicateSlot, UnknownItem, BadUses, BadItemDef };

struct Effect {                      // produced by tryUseItem, delivered by caller to applyEffect
    EffectKind kind = EffectKind::None;
    uint16_t itemId = 0;
    uint64_t startFrame = 0;
    int durationFrames = 0;
    int magnitude = 0;
    StackRule stack = StackRule::RefreshMax;
    uint32_t seed = 0;               // InstantGarbage hole seed (derived deterministically)
};

enum class ItemUseError : uint8_t { Ok = 0, NoSuchSlot, NoUsesLeft, OnCooldown, NotAlive, StaleFrame, TargetInvalid, BadFrame };   // BadFrame: frame > kMaxItemFrame
struct ItemUseResult {
    ItemUseError error = ItemUseError::NoSuchSlot;
    TargetRule target = TargetRule::Self;
    Effect effect;                   // valid only when ok()
    bool ok() const { return error == ItemUseError::Ok; }
};

enum class ApplyResult : uint8_t { Applied = 0, Scheduled, Clamped, Rejected };

struct ActiveEffect {
    EffectKind kind = EffectKind::None;
    uint16_t itemId = 0;
    uint64_t startFrame = 0;
    uint64_t endFrame = 0;           // last frame in force; UINT64_MAX = until consumed (shield)
    int magnitude = 0;               // shield: remaining lines
};

struct ItemState { uint16_t itemId = 0; int usesLeft = 0; int cooldownRemaining = 0; bool valid = false; };

bool targetAllowed(TargetRule rule, TargetRelation rel);

class Game {
public:
    explicit Game(uint64_t seed, Settings settings = {});
    Game(const Game&);              // deep copy (CPU search clones games)
    Game& operator=(const Game&);
    Game(Game&&) noexcept;
    Game& operator=(Game&&) noexcept;
    ~Game();

    // Advance one frame with the keys currently held. Edge detection is internal.
    // Returns true if a piece locked this frame (see lastClear()).
    bool step(uint16_t heldKeys);

    void receiveGarbage(int lines, uint32_t holeSeed);  // queued, honors garbageDelay

    // State queries
    uint8_t cell(int x, int y) const;                   // 0 empty, 1..7 PieceType, 8 garbage
    const std::vector<uint8_t>& board() const;          // kCols * kTotalRows, row-major from bottom
    const ActivePiece& active() const;
    ActivePiece ghost() const;
    PieceType hold() const;
    bool holdUsed() const;
    std::vector<PieceType> preview(int n = 5) const;
    int pendingGarbage() const;
    const ClearEvent& lastClear() const;
    uint64_t frame() const;
    uint64_t score() const;
    int lines() const;
    int level() const;
    bool alive() const;
    uint32_t stateHash() const;                         // CRC over full state, for P2P desync checks
    // Canonical, versioned, platform-independent serialization of all future-affecting state
    // (fixed-width little-endian fields, explicit lengths). Layout: core/docs/STATE_BYTES.md.
    // Intended input for a cryptographic digest (sha256(stateBytes())) in P2P settlement.
    std::vector<uint8_t> stateBytes() const;
    static constexpr uint16_t kStateBytesVersion = 1;

    // Additive (tests / practice puzzles): replace the board (kCols*kTotalRows, same layout as
    // board()) and force the given pieces to come next; the first becomes the active piece.
    // Deterministic: both lockstep peers must call it identically.
    void debugSetup(const std::vector<uint8_t>& board, const std::vector<PieceType>& nextPieces);

    // ---- combat items (additive; see comments above EffectKind) ----
    // Only before the first step(); copies the rules table into the state (it is hashed).
    LoadoutError setLoadout(const std::vector<LoadoutEntry>& loadout, const ItemRules& rules);
    // Validates uses/cooldown/alive/frame; on success consumes a use, starts cooldown and returns
    // the Effect (startFrame = frame). frame < frame() -> StaleFrame. Rejection changes nothing.
    // The 2-arg form skips the target check (target resolution stays with the caller).
    ItemUseResult tryUseItem(int slot, uint64_t frame);
    ItemUseResult tryUseItem(int slot, uint64_t frame, TargetRelation targetRelation);
    // startFrame > frame(): Scheduled (activates when reached). startFrame < frame(): clamped to
    // frame() with the SAME end frame (remaining duration only); if already expired -> Rejected.
    // One-shot kinds (InstantGarbage) are never clamped-away: a late one fires now (Clamped).
    // Rejected for None/invalid kind, magnitude <= 0, duration <= 0 (except shield/instant), dead,
    // magnitude/duration above the bounds, startFrame > kMaxItemFrame, or a full pending list.
    ApplyResult applyEffect(const Effect& effect);
    std::vector<ActiveEffect> activeEffects() const;   // ordered by EffectKind
    ItemState itemState(int slot) const;
    int rulesVersion() const;                          // 0 = no loadout set
    bool previewHidden() const;
    bool holdLocked() const;
    bool boardShake() const;
    int shieldRemaining() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

// CPU opponent: decides held-key masks frame by frame.
class CpuPlayer {
public:
    enum class Difficulty { Easy, Normal, Hard, Expert };
    explicit CpuPlayer(Difficulty d, uint64_t seed);
    uint16_t nextInput(const Game& game);

private:   // additive: the contract declared no state; the CPU needs a plan buffer + PRNG
    Difficulty diff_;
    uint64_t rng_;
    std::vector<uint16_t> plan_;
    size_t pos_ = 0;
};

} // namespace blockclash
