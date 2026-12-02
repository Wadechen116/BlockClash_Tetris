// Queue-based matchmaker. Queues are keyed by (mode, teamSize 1..5). A ticket is a solo player
// or a whole party (queued by its leader). Rating window widens with the oldest ticket's wait
// time; teams are balanced on average rating. Pure logic, time injected.
#pragma once
#include <QString>
#include <QStringList>
#include <map>
#include <vector>

namespace bcs {

struct MmTicket {
    QString id;                 // ticket id (leader account id)
    QStringList members;        // account ids (1..teamSize)
    std::vector<double> ratings;// per member
    QString mode;
    int teamSize = 1;
    qint64 enqueuedMs = 0;
    double avgRating() const;
};

struct MmMatch {
    QString mode;
    int teamSize = 1;
    std::vector<MmTicket> teams[2];
    double teamAvg(int t) const;
};

struct MmParams {
    double baseWindow = 100;     // rating points at wait 0
    double growthPerSec = 20;    // widening per second waited
    double maxWindow = 1000;
    double casualMultiplier = 3; // casual queues are looser
};

class Matchmaker {
public:
    explicit Matchmaker(MmParams p = {}) : p_(p) {}
    static bool validMode(const QString& m);  // ranked | casual | party

    bool enqueue(const MmTicket& t, QString* err);
    // Removes the ticket that contains accountId; returns its members (empty if none).
    QStringList removeMember(const QString& accountId);
    bool isQueued(const QString& accountId) const { return memberToTicket_.count(accountId) > 0; }
    std::vector<MmMatch> tick(qint64 nowMs);
    int queueSize(const QString& mode, int teamSize) const;  // players waiting
    int totalWaiting() const { return static_cast<int>(memberToTicket_.size()); }
    double window(const QString& mode, qint64 waitMs) const;
    std::map<std::pair<QString, int>, int> sizes() const;

private:
    bool tryBuild(const std::vector<MmTicket*>& cands, int teamSize, MmMatch* out) const;
    MmParams p_;
    std::map<std::pair<QString, int>, std::vector<MmTicket>> queues_;
    std::map<QString, std::pair<QString, int>> memberToTicket_;  // account -> queue key
};

}  // namespace bcs
