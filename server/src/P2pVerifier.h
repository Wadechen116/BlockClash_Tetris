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

class P2pVerifier : public QObject {
    Q_OBJECT
public:
    P2pVerifier(INestClient* nest, std::map<QString, QByteArray> issuerKeys, int pollMs, Metrics* metrics,
                QObject* parent = nullptr);
    void start();
    void pollNow();
    qint64 verdictsPosted() const { return posted_; }

private:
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
