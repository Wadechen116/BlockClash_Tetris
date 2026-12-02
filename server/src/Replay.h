// Replay / input-log format v1 (JSON):
// {v:1, seed:"<u64 decimal>", teams:[t0,t1,...], strategy:"rotate|target-attacker|random",
//  rulesVersion:0|1, loadouts:[[{slot,itemId,uses}],...], frames:N,
//  inputs:[[frame,player,keys],...]   (held keys from that frame on; changes only is enough)
//  items:[[frame,player,slot,target],...], forfeits:[[frame,player],...], timeout:bool,
//  winner:int?, hash:uint32?}
// verifyReplay() re-simulates with MatchSim. Any illegal item use, out-of-range value or
// mismatch with the claimed hash/winner/frames is reported as tampering.
#pragma once
#include "MatchSim.h"
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <vector>

namespace bcs {

class ReplayRecorder {
public:
    ReplayRecorder(uint64_t seed, std::vector<int> teams, GarbageStrategy s,
                   const std::vector<Loadout>& loadouts = {}, int rulesVersion = 0);
    void recordKeys(qint64 frame, const std::vector<uint16_t>& keys);  // stores only changes
    void recordForfeit(qint64 frame, int player);
    void recordItem(qint64 frame, int player, int slot, int target);
    QByteArray finish(qint64 frames, bool timeout, int winner, uint32_t hash) const;  // compact JSON

private:
    uint64_t seed_;
    std::vector<int> teams_;
    GarbageStrategy strategy_;
    int rulesVersion_;
    QJsonArray loadouts_;
    std::vector<uint16_t> last_;
    QJsonArray inputs_, forfeits_, items_;
};

struct ReplayLimits {
    qint64 maxBytes = 8 * 1024 * 1024;
    qint64 maxFrames = 60LL * 60 * 60;   // 60 minutes
    int maxInputs = 500000;
    int maxItems = 10000;
    int maxPlayers = 10;
    qint64 timeBudgetMs = 20000;         // wall-clock cap for one verification
};

struct ReplayCheck {
    bool ok = false;
    QString error;                       // stable code: bad_format, item_use_rejected, hash_mismatch, ...
    QString detail;                      // human-readable (frame/player), for logs and Nest
    qint64 frames = 0;
    int winner = -1;
    uint32_t hash = 0;                   // MatchSim::combinedHash
    std::vector<uint32_t> playerHashes;  // core Game::stateHash per player
    std::vector<int> itemUsesConsumed;   // per player
    QJsonObject toJson() const;
};

// requireClaims: the log must carry winner+hash and they must match (server replays).
// Without it (P2P logs), claims are checked only when present; results are returned for the
// caller to compare with the signed statement.
ReplayCheck verifyReplay(const QByteArray& json, bool requireClaims = true, const ReplayLimits& limits = {});

}  // namespace bcs
