#include "Replay.h"
#include <QElapsedTimer>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <map>

namespace bcs {

ReplayRecorder::ReplayRecorder(uint64_t seed, std::vector<int> teams, GarbageStrategy s, const std::vector<Loadout>& loadouts,
                               int rulesVersion)
    : seed_(seed), teams_(std::move(teams)), strategy_(s), rulesVersion_(rulesVersion), last_(teams_.size(), 0) {
    for (const auto& l : loadouts) {
        QJsonArray a;
        for (const auto& e : l)
            a.append(QJsonObject{{QStringLiteral("slot"), e.slot}, {QStringLiteral("itemId"), e.itemId}, {QStringLiteral("uses"), e.uses}});
        loadouts_.append(a);
    }
}

void ReplayRecorder::recordKeys(qint64 frame, const std::vector<uint16_t>& keys) {
    for (size_t i = 0; i < keys.size() && i < last_.size(); ++i) {
        if (keys[i] != last_[i]) {
            inputs_.append(QJsonArray{frame, static_cast<int>(i), keys[i]});
            last_[i] = keys[i];
        }
    }
}
void ReplayRecorder::recordForfeit(qint64 frame, int p) { forfeits_.append(QJsonArray{frame, p}); }
void ReplayRecorder::recordItem(qint64 frame, int p, int slot, int target) { items_.append(QJsonArray{frame, p, slot, target}); }

QByteArray ReplayRecorder::finish(qint64 frames, bool timeout, int winner, uint32_t hash) const {
    QJsonArray teams;
    for (int t : teams_) teams.append(t);
    QJsonObject o{{QStringLiteral("v"), 1},
                  {QStringLiteral("seed"), QString::number(seed_)},
                  {QStringLiteral("teams"), teams},
                  {QStringLiteral("strategy"), garbageStrategyName(strategy_)},
                  {QStringLiteral("rulesVersion"), rulesVersion_},
                  {QStringLiteral("loadouts"), loadouts_},
                  {QStringLiteral("frames"), frames},
                  {QStringLiteral("inputs"), inputs_},
                  {QStringLiteral("forfeits"), forfeits_},
                  {QStringLiteral("items"), items_},
                  {QStringLiteral("timeout"), timeout},
                  {QStringLiteral("winner"), winner},
                  {QStringLiteral("hash"), static_cast<qint64>(hash)}};
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QJsonObject ReplayCheck::toJson() const {
    QJsonArray ph, uses;
    for (uint32_t h : playerHashes) ph.append(static_cast<qint64>(h));
    for (int u : itemUsesConsumed) uses.append(u);
    QJsonObject o{{QStringLiteral("ok"), ok}, {QStringLiteral("finalFrame"), frames}, {QStringLiteral("winner"), winner},
                  {QStringLiteral("finalStateHash"), static_cast<qint64>(hash)}, {QStringLiteral("playerStateHashes"), ph},
                  {QStringLiteral("itemUsesConsumed"), uses}};
    if (!ok) {
        o.insert(QStringLiteral("error"), error);
        o.insert(QStringLiteral("detail"), detail);
    }
    return o;
}

namespace {
// strict integer extraction from a JSON array element
bool intAt(const QJsonArray& a, int i, qint64 lo, qint64 hi, qint64* out) {
    if (i >= a.size() || !a.at(i).isDouble()) return false;
    const double d = a.at(i).toDouble();
    if (!std::isfinite(d) || d != std::floor(d) || d < static_cast<double>(lo) || d > static_cast<double>(hi)) return false;
    *out = static_cast<qint64>(d);
    return true;
}
ReplayCheck fail(ReplayCheck c, const char* code, const QString& detail = {}) {
    c.ok = false;
    c.error = QLatin1String(code);
    c.detail = detail;
    return c;
}
}  // namespace

ReplayCheck verifyReplay(const QByteArray& json, bool requireClaims, const ReplayLimits& lim) {
    ReplayCheck c;
    QElapsedTimer wall;
    wall.start();
    if (json.size() > lim.maxBytes) return fail(c, "too_large");
    const QJsonDocument d = QJsonDocument::fromJson(json);
    if (!d.isObject()) return fail(c, "bad_format", QStringLiteral("not a JSON object"));
    const QJsonObject o = d.object();
    if (o.value(QStringLiteral("v")).toInt() != 1) return fail(c, "bad_format", QStringLiteral("version"));
    bool ok = false;
    const uint64_t seed = o.value(QStringLiteral("seed")).toString().toULongLong(&ok);
    if (!ok) return fail(c, "bad_format", QStringLiteral("seed"));
    std::vector<int> teams;
    const QJsonArray ta = o.value(QStringLiteral("teams")).toArray();
    for (int i = 0; i < ta.size(); ++i) {
        qint64 t;
        if (!intAt(ta, i, 0, 1, &t)) return fail(c, "bad_format", QStringLiteral("teams"));
        teams.push_back(static_cast<int>(t));
    }
    if (teams.size() < 2 || static_cast<int>(teams.size()) > lim.maxPlayers) return fail(c, "bad_format", QStringLiteral("teams"));
    const int n = static_cast<int>(teams.size());
    const auto strat = parseGarbageStrategy(o.value(QStringLiteral("strategy")).toString(QStringLiteral("rotate")));
    if (!strat) return fail(c, "bad_format", QStringLiteral("strategy"));
    const QJsonValue fv = o.value(QStringLiteral("frames"));
    if (!fv.isDouble()) return fail(c, "bad_format", QStringLiteral("frames"));
    const qint64 frames = fv.toInteger(-1);
    if (frames < 0 || frames > lim.maxFrames) return fail(c, "bad_format", QStringLiteral("frames"));
    const int rulesVersion = o.value(QStringLiteral("rulesVersion")).toInt(0);
    std::vector<Loadout> loadouts;
    const QJsonArray la = o.value(QStringLiteral("loadouts")).toArray();
    if (la.size() > n) return fail(c, "bad_format", QStringLiteral("loadouts"));
    for (const auto& lv : la) {
        Loadout l;
        const QJsonArray entries = lv.toArray();
        if (entries.size() > 16) return fail(c, "bad_format", QStringLiteral("loadout size"));
        for (const auto& ev : entries) {
            const QJsonObject e = ev.toObject();
            const int slot = e.value(QStringLiteral("slot")).toInt(-1);
            const int item = e.value(QStringLiteral("itemId")).toInt(-1);
            const int uses = e.value(QStringLiteral("uses")).toInt(-1);
            if (slot < 0 || slot > 15 || item < 0 || item > 65535 || uses < 0 || uses > 99)
                return fail(c, "bad_format", QStringLiteral("loadout entry"));
            l.push_back({slot, static_cast<uint16_t>(item), uses});
        }
        loadouts.push_back(l);
    }
    const QJsonArray ia = o.value(QStringLiteral("inputs")).toArray();
    const QJsonArray ita = o.value(QStringLiteral("items")).toArray();
    const QJsonArray fa = o.value(QStringLiteral("forfeits")).toArray();
    if (ia.size() > lim.maxInputs || ita.size() > lim.maxItems || fa.size() > n) return fail(c, "too_large");
    std::multimap<qint64, std::pair<int, uint16_t>> inputs;
    for (const auto& v : ia) {
        const QJsonArray a = v.toArray();
        qint64 f, p, k;
        if (a.size() != 3 || !intAt(a, 0, 0, frames, &f) || !intAt(a, 1, 0, n - 1, &p) || !intAt(a, 2, 0, 0xFF, &k))
            return fail(c, "bad_format", QStringLiteral("input entry"));
        inputs.emplace(f, std::make_pair(static_cast<int>(p), static_cast<uint16_t>(k)));
    }
    struct Use { int player, slot, target; };
    std::multimap<qint64, Use> uses;
    for (const auto& v : ita) {
        const QJsonArray a = v.toArray();
        qint64 f, p, s, t;
        if (a.size() != 4 || !intAt(a, 0, 0, frames, &f) || !intAt(a, 1, 0, n - 1, &p) || !intAt(a, 2, 0, 15, &s) ||
            !intAt(a, 3, -1, n - 1, &t))
            return fail(c, "bad_format", QStringLiteral("item entry"));
        uses.emplace(f, Use{static_cast<int>(p), static_cast<int>(s), static_cast<int>(t)});
    }
    std::multimap<qint64, int> forfeits;
    for (const auto& v : fa) {
        const QJsonArray a = v.toArray();
        qint64 f, p;
        if (a.size() != 2 || !intAt(a, 0, 0, frames, &f) || !intAt(a, 1, 0, n - 1, &p)) return fail(c, "bad_format", QStringLiteral("forfeit entry"));
        forfeits.emplace(f, static_cast<int>(p));
    }
    MatchSim sim(seed, teams, *strat, loadouts, rulesVersion);
    if (!sim.valid()) return fail(c, "bad_loadout", sim.error());
    std::vector<uint16_t> keys(teams.size(), 0);
    size_t appliedUses = 0;
    auto applyFrameEvents = [&](qint64 f) -> bool {
        auto fr = forfeits.equal_range(f);
        for (auto it = fr.first; it != fr.second; ++it) sim.forfeit(it->second);
        if (sim.finished()) return true;
        // item uses: player-index order, then log order (stable)
        auto ur = uses.equal_range(f);
        std::vector<Use> fu;
        for (auto it = ur.first; it != ur.second; ++it) fu.push_back(it->second);
        std::stable_sort(fu.begin(), fu.end(), [](const Use& a, const Use& b) { return a.player < b.player; });
        for (const Use& u : fu) {
            const auto e = sim.useItem(u.player, u.slot, u.target);
            if (e != blockclash::ItemUseError::Ok) {
                c.detail = QStringLiteral("frame %1 player %2 slot %3: %4").arg(f).arg(u.player).arg(u.slot).arg(itemUseErrorName(e));
                return false;
            }
            ++appliedUses;
        }
        return true;
    };
    for (qint64 f = 0; f < frames && !sim.finished(); ++f) {
        if ((f & 1023) == 0 && wall.elapsed() > lim.timeBudgetMs) return fail(c, "budget_exceeded");
        if (!applyFrameEvents(f)) return fail(c, "item_use_rejected", c.detail);
        if (sim.finished()) break;
        auto r = inputs.equal_range(f);
        for (auto it = r.first; it != r.second; ++it) keys[static_cast<size_t>(it->second.first)] = it->second.second;
        sim.step(keys);
    }
    if (sim.frame() == frames) {  // events logged at the final frame (e.g. last forfeit)
        auto fr = forfeits.equal_range(frames);
        for (auto it = fr.first; it != fr.second; ++it) sim.forfeit(it->second);
    }
    // anything logged after the point where the match actually ended is tampering
    if (sim.frame() < frames) return fail(c, "frame_count_mismatch", QStringLiteral("match ended at frame %1").arg(sim.frame()));
    if (appliedUses != uses.size()) return fail(c, "item_use_rejected", QStringLiteral("item use logged after the final frame"));
    if (o.value(QStringLiteral("timeout")).toBool()) sim.finishByTimeout();
    c.frames = sim.frame();
    c.winner = sim.winnerTeam();
    c.hash = sim.combinedHash();
    for (int i = 0; i < n; ++i) {
        c.playerHashes.push_back(sim.game(i).stateHash());
        c.itemUsesConsumed.push_back(sim.itemUsesConsumed(i));
    }
    const bool hasHash = o.contains(QStringLiteral("hash")), hasWinner = o.contains(QStringLiteral("winner"));
    if (requireClaims && (!hasHash || !hasWinner)) return fail(c, "bad_format", QStringLiteral("claims missing"));
    if (hasHash && c.hash != static_cast<uint32_t>(o.value(QStringLiteral("hash")).toInteger())) return fail(c, "hash_mismatch");
    if (hasWinner && c.winner != o.value(QStringLiteral("winner")).toInt()) return fail(c, "winner_mismatch");
    c.ok = true;
    return c;
}

}  // namespace bcs
