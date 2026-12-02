#include "Matchmaker.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

namespace bcs {

double MmTicket::avgRating() const {
    if (ratings.empty()) return 1500;
    return std::accumulate(ratings.begin(), ratings.end(), 0.0) / static_cast<double>(ratings.size());
}

double MmMatch::teamAvg(int t) const {
    double s = 0;
    int n = 0;
    for (const auto& tk : teams[t])
        for (double r : tk.ratings) { s += r; ++n; }
    return n ? s / n : 0;
}

bool Matchmaker::validMode(const QString& m) {
    return m == QLatin1String("ranked") || m == QLatin1String("casual") || m == QLatin1String("party");
}

double Matchmaker::window(const QString& mode, qint64 waitMs) const {
    double w = std::min(p_.maxWindow, p_.baseWindow + p_.growthPerSec * (static_cast<double>(waitMs) / 1000.0));
    if (mode != QLatin1String("ranked")) w *= p_.casualMultiplier;
    return w;
}

bool Matchmaker::enqueue(const MmTicket& t, QString* err) {
    if (!validMode(t.mode)) { *err = QStringLiteral("bad_mode"); return false; }
    if (t.teamSize < 1 || t.teamSize > 5) { *err = QStringLiteral("bad_team_size"); return false; }
    if (t.members.isEmpty() || t.members.size() > t.teamSize || t.ratings.size() != static_cast<size_t>(t.members.size())) {
        *err = QStringLiteral("party_too_large");
        return false;
    }
    for (const QString& m : t.members)
        if (memberToTicket_.count(m)) { *err = QStringLiteral("already_queued"); return false; }
    const auto key = std::make_pair(t.mode, t.teamSize);
    queues_[key].push_back(t);
    for (const QString& m : t.members) memberToTicket_[m] = key;
    return true;
}

QStringList Matchmaker::removeMember(const QString& acc) {
    auto it = memberToTicket_.find(acc);
    if (it == memberToTicket_.end()) return {};
    auto& q = queues_[it->second];
    for (auto t = q.begin(); t != q.end(); ++t) {
        if (t->members.contains(acc)) {
            const QStringList members = t->members;
            for (const QString& m : members) memberToTicket_.erase(m);
            q.erase(t);
            return members;
        }
    }
    memberToTicket_.erase(it);
    return {};
}

int Matchmaker::queueSize(const QString& mode, int teamSize) const {
    auto it = queues_.find({mode, teamSize});
    if (it == queues_.end()) return 0;
    int n = 0;
    for (const auto& t : it->second) n += static_cast<int>(t.members.size());
    return n;
}

std::map<std::pair<QString, int>, int> Matchmaker::sizes() const {
    std::map<std::pair<QString, int>, int> m;
    for (const auto& kv : queues_) m[kv.first] = queueSize(kv.first.first, kv.first.second);
    return m;
}

// Assign candidate tickets (anchor first) to two teams of exactly teamSize players.
// Pass 1 balances: biggest parties first, each to the team with lower rating sum that has room.
// Pass 2 (fallback) is first-fit in candidate order.
bool Matchmaker::tryBuild(const std::vector<MmTicket*>& cands, int teamSize, MmMatch* out) const {
    auto attempt = [&](const std::vector<MmTicket*>& order, bool balance) -> bool {
        MmMatch m;
        int fill[2] = {0, 0};
        double sum[2] = {0, 0};
        for (MmTicket* t : order) {
            const int n = static_cast<int>(t->members.size());
            int pick = -1;
            if (balance) {
                const int pref = sum[0] <= sum[1] ? 0 : 1;
                if (fill[pref] + n <= teamSize) pick = pref;
                else if (fill[1 - pref] + n <= teamSize) pick = 1 - pref;
            } else {
                if (fill[0] + n <= teamSize) pick = 0;
                else if (fill[1] + n <= teamSize) pick = 1;
            }
            if (pick < 0) continue;
            m.teams[pick].push_back(*t);
            fill[pick] += n;
            sum[pick] += t->avgRating() * n;
            if (fill[0] == teamSize && fill[1] == teamSize) { *out = m; return true; }
        }
        return false;
    };
    // the anchor must always be included: pass only orders that start with it
    std::vector<MmTicket*> bal(cands.begin() + 1, cands.end());
    std::stable_sort(bal.begin(), bal.end(), [](MmTicket* a, MmTicket* b) { return a->members.size() > b->members.size(); });
    bal.insert(bal.begin(), cands.front());
    if (attempt(bal, true)) return true;
    return attempt(cands, false);
}

std::vector<MmMatch> Matchmaker::tick(qint64 now) {
    std::vector<MmMatch> out;
    for (auto& kv : queues_) {
        auto& q = kv.second;
        const QString mode = kv.first.first;
        const int teamSize = kv.first.second;
        std::stable_sort(q.begin(), q.end(), [](const MmTicket& a, const MmTicket& b) { return a.enqueuedMs < b.enqueuedMs; });
        std::set<QString> used;
        for (size_t ai = 0; ai < q.size(); ++ai) {
            MmTicket& anchor = q[ai];
            if (used.count(anchor.id)) continue;
            const double w = window(mode, now - anchor.enqueuedMs);
            std::vector<MmTicket*> cands{&anchor};
            std::vector<MmTicket*> others;
            for (size_t j = 0; j < q.size(); ++j) {
                if (j == ai || used.count(q[j].id)) continue;
                if (std::fabs(q[j].avgRating() - anchor.avgRating()) <= w) others.push_back(&q[j]);
            }
            std::stable_sort(others.begin(), others.end(), [&](MmTicket* a, MmTicket* b) {
                return std::fabs(a->avgRating() - anchor.avgRating()) < std::fabs(b->avgRating() - anchor.avgRating());
            });
            cands.insert(cands.end(), others.begin(), others.end());
            MmMatch m;
            if (!tryBuild(cands, teamSize, &m)) continue;
            m.mode = mode;
            m.teamSize = teamSize;
            for (int t = 0; t < 2; ++t)
                for (const auto& tk : m.teams[t]) used.insert(tk.id);
            out.push_back(m);
        }
        if (!used.empty()) {
            q.erase(std::remove_if(q.begin(), q.end(), [&](const MmTicket& t) {
                        if (!used.count(t.id)) return false;
                        for (const QString& mm : t.members) memberToTicket_.erase(mm);
                        return true;
                    }), q.end());
        }
    }
    return out;
}

}  // namespace bcs
