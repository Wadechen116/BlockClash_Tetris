// Trusted P2P replay verifier (backend/P2P_API.md "Trusted verifier handoff").
// The worker polls GET /internal/v1/p2p/verifications, independently checks one immutable
// transcript, and posts POST /internal/v1/p2p/verified or /reject. It never forwards a client
// claim: every field is re-derived (signatures, tickets, canonical log hash, full deterministic
// replay of every input/item event, final-state digest, winner, consumption).
//
// Verdicts:
//  * Verified   - every check passed; body for /verified.
//  * Rejected   - the players' data is provably invalid (bad signature, tampered log, illegal
//                 replay, state/winner mismatch); body for /reject.
//  * Unverifiable - the worker cannot decide (unknown issuer key, unsupported rules, contract
//                 drift). Nothing is posted: the match stays pending and expires with a refund.
//                 Never reported as success.
//
// finalStateHash (proposal, server/docs/NEST_CONTRACT.md):
//   lowercase_hex(SHA256( UTF8("Tetris/P2P/state/v1") || 0x00 ||
//                         u32le(len(host)) || host || u32le(len(guest)) || guest ))
// where host/guest = blockclash::Game::stateBytes() (core/docs/STATE_BYTES.md) after finalFrame
// simulated frames.
#pragma once
#include "Metrics.h"
#include "NestClient.h"
#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <map>
#include <vector>

class QTimer;

namespace bcs {

struct P2pDecision {
    enum Kind { Verified, Rejected, Unverifiable } kind = Unverifiable;
    QString matchId;
    QString reason;          // reject reason / unverifiable cause (ASCII identifier)
    QString detail;          // log detail (never sent upstream)
    QJsonObject verdict;     // body for /verified
};

// Canonical inputLog bytes per P2P_API.md; nullopt-like empty + *err on any violation.
QByteArray canonicalInputLog(const QJsonValue& log, int finalFrame, QString* err);
// Final-state digest (see header comment); hex lowercase.
QString p2pFinalStateHash(const std::vector<uint8_t>& host, const std::vector<uint8_t>& guest);
bool ed25519Verify(const QByteArray& publicKey32, const QByteArray& message, const QByteArray& signature64);

// Pure decision for one queue entry (no I/O). issuerKeys: kid -> raw 32-byte Ed25519 key.
P2pDecision verifyP2pMatch(const QJsonObject& entry, const std::map<QString, QByteArray>& issuerKeys);

// Lease mode (backend/P2P_VERIFIER_LEASE_V1.md), gated by Config::p2pVerifyLease:
//  * claim {workerId,requestId}: one claim at a time; an uncertain result retries the SAME
//    requestId (also for an empty reply), a fresh requestId only after finish/relinquish, a
//    confirmed empty reply or a definitive 409. Claim responses are capped at 3 MiB.
//  * renew every renewMs (20 s) while the replay runs on a worker thread; renew 409/404, or no
//    successful renew before the conservative local lease deadline -> lease lost: the result is
//    discarded, nothing is finalized.
//  * verdict/reject carry {workerId,claimToken}; Unverifiable -> relinquish (unsupported_worker
//    for rules/key/version problems, else transient_failure). Infra errors never become rejects.
//  * retries (claim/verdict/relinquish) back off min(60, 2^(n-1)) * backoffUnitMs, honoring Retry-After.
//  * fails closed: no tokenless fallback when the claim API is unavailable.
struct P2pLeaseOptions {
    bool enabled = false;
    QString workerId;            // per-process UUID
    int renewMs = 20000;
    int leaseMs = 60000;
    int backoffUnitMs = 1000;
    int maxRelinquishAttempts = 8;
};

class P2pVerifier : public QObject {
    Q_OBJECT
public:
    P2pVerifier(INestClient* nest, std::map<QString, QByteArray> issuerKeys, int pollMs, Metrics* metrics,
                QObject* parent = nullptr, P2pLeaseOptions lease = {});
    void start();
    void pollNow();
    void stop();   // lease mode: relinquish(shutdown) an active claim; stops polling
    qint64 verdictsPosted() const { return posted_; }
    // lease-mode introspection (tests / metrics)
    bool holdingClaim() const { return claim_.active; }
    QString pendingRequestId() const { return requestId_; }
    qint64 leaseLosses() const { return leaseLosses_; }
    qint64 relinquishes() const { return relinquished_; }
    qint64 claimFailures() const { return claimFailuresTotal_; }
    qint64 quarantined() const { return quarantined_; }   // last /verifications/stats value, -1 unknown

private:
    // ---- lease mode ----
    struct Claim {
        bool active = false, lost = false, verifying = false, finalizing = false, renewInFlight = false;
        QString matchId, token;
        qint64 leaseUntil = 0, localDeadlineMs = 0;
        int attempt = 0, postFailures = 0;
        quint64 gen = 0;
        enum Action { None, Verified, Reject, Relinquish } action = None;
        QJsonObject body;   // exact finalization body (retried unchanged)
    };
    void leasePoll();
    void onClaim(const NestResult& r, qint64 sentMs);
    void renew();
    void onVerified(quint64 gen, const P2pDecision& d);
    void finalize();
    void endClaim(const char* why);
    qint64 backoffMs(int n, const NestResult& r) const;
    P2pLeaseOptions lease_;
    Claim claim_;
    quint64 gen_ = 0;
    QString requestId_;
    bool claimInFlight_ = false, stopped_ = false;
    int claimFailures_ = 0;
    qint64 nextClaimMs_ = 0, leaseLosses_ = 0, relinquished_ = 0, claimFailuresTotal_ = 0, quarantined_ = -1;
    QTimer* renewTimer_ = nullptr;

    void onBatch(const NestResult& r);
    void post(const P2pDecision& d);
    INestClient* nest_;
    std::map<QString, QByteArray> keys_;
    int pollMs_;
    Metrics* metrics_;
    QTimer* timer_;
    bool inFlight_ = false;
    qint64 posted_ = 0;
    // (matchId + summaryHash) -> last Unverifiable result, to avoid recomputing a stuck head entry
    std::map<QString, qint64> stuckUntilMs_;
};

}  // namespace bcs
