// Business backend client (NestJS + PostgreSQL, owned by backend/). The edge never stores
// accounts, wallets or inventory itself: it forwards to this interface.
// Contract: backend/README.md + backend/P2P_API.md; edge-side notes in server/docs/NEST_CONTRACT.md.
//
// Authorization model (backend/README.md):
//  * public player routes (/v1/...) carry the PLAYER's bearer token (kept per session in memory
//    by the gateway, never logged) plus the trusted gateway headers
//    x-tetris-gateway-key=<INTERNAL_API_KEY> and x-tetris-client-address=<accepted peer IP>.
//    Client-supplied versions of these headers never exist: the edge builds every request itself.
//  * internal routes (/internal/v1/...) carry Authorization: Bearer <INTERNAL_API_KEY>.
#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>
#include <map>
#include <set>

class QNetworkAccessManager;

namespace bcs {

struct NestResult {
    bool ok = false;
    int httpStatus = 0;       // 0 = transport failure / timeout
    QString error;            // stable client-safe protocol code (e.g. "insufficient_funds", "upstream_unavailable")
    QString upstreamCode;     // raw backend error.code (internal decisions/logs only; never sent to clients)
    QJsonObject body;         // response body on success
    int retryAfterSec = -1;   // Retry-After header (seconds) when present, else -1
};
using NestCallback = std::function<void(const NestResult&)>;

// Maps an HTTP status + body (backend error shape {error:{code,message}}) to a NestResult.
// `route` selects route-specific code mapping (idempotency_conflict on purchases ->
// purchase_id_conflict). Shared by the real client and the in-memory backend so both expose the
// same codes. Upstream messages are never forwarded.
NestResult nestResultFromHttp(int httpStatus, bool transportOk, const QByteArray& body, const QString& route);

struct ItemConsumeRequest {   // POST /internal/v1/items/consume
    QString playerId, sku, useId, matchId, targetId, rulesVersion;
};

class INestClient {
public:
    virtual ~INestClient() = default;
    // POST /v1/auth/guest {name} -> {playerId, token, profile}
    virtual void createGuest(const QString& name, const QString& clientIp, NestCallback cb) = 0;
    // GET /v1/profile (player bearer) -> {profile}
    virtual void profile(const QString& playerToken, const QString& clientIp, NestCallback cb) = 0;
    // GET /v1/catalog -> {items:[{sku,name,kind,price,currency,stackable,description,presentation}], rules}
    virtual void catalog(const QString& clientIp, NestCallback cb) = 0;
    // POST /v1/purchases (player bearer) {sku, qty, purchaseId} -> {purchaseId, profile}
    virtual void purchase(const QString& playerToken, const QString& sku, int qty, const QString& purchaseId,
                          const QString& clientIp, NestCallback cb) = 0;
    // POST /v1/equip (player bearer) {slot, sku} -> {profile}
    virtual void equip(const QString& playerToken, const QString& slot, const QString& sku, const QString& clientIp,
                       NestCallback cb) = 0;
    // POST /internal/v1/items/consume {playerId,sku,useId,matchId,targetId,rulesVersion} -> {useId,sku,profile}
    virtual void consumeItem(const ItemConsumeRequest& rq, NestCallback cb) = 0;
    // POST /internal/v1/matches/settle {matchId, results:[{playerId, won}]} -> {matchId, results:[{playerId,coins,mmrDelta}]}
    virtual void settleMatch(const QJsonObject& body, NestCallback cb) = 0;
    // GET /internal/v1/p2p/verifications -> {matches:[...]}
    virtual void p2pVerifications(NestCallback cb) = 0;
    // POST /internal/v1/p2p/verified {matchId,summaryHash,inputLogHash,winnerId,consumed:[{playerId,sku,uses}]}
    virtual void p2pVerified(const QJsonObject& body, NestCallback cb) = 0;
    // POST /internal/v1/p2p/reject {matchId, reason}
    virtual void p2pReject(const QString& matchId, const QString& reason, NestCallback cb) = 0;
    // POST /internal/v1/p2p/matches/register {matchId,p2pCode,seed,rulesVersion,players:[{playerId,sessionPubKey}x2]}
    //   -> {matchId,state,expiresAt}. 409 code_conflict (p2pCode ever used) / idempotency_conflict (matchId used).
    virtual void p2pRegister(const QJsonObject& body, NestCallback cb) = 0;
    // POST /internal/v1/presence/heartbeat {serverId, sequence, connections, players:[{playerId,state}]}
    //   -> {serverId, sequence, acceptedAt, expiresAt, idempotent}. Lease TTL 30 s on the backend.
    virtual void presenceHeartbeat(const QJsonObject& body, NestCallback cb) = 0;

    // ---- backend/ONLINE_RESERVATIONS_V1.md (gated by Config::itemReservations) ----
    // POST /internal/v1/matches/reserve {matchId,workerId,rulesVersion,players:[{playerId,team,items:[{slot,sku,uses}]}]}
    //   -> {matchId,state:"reserved",expiresAt,players,rules}
    virtual void reserveMatch(const QJsonObject& body, NestCallback cb) = 0;
    // POST /internal/v1/matches/commit: the exact serialized envelope bytes (<= 2 MiB) are sent,
    // so an outbox retry is byte-identical. -> {matchId,state:"settled",results:[{playerId,coins,mmrDelta}]}
    virtual void commitMatch(const QByteArray& body, NestCallback cb) = 0;
    // POST /internal/v1/matches/release {matchId,reason} -> {matchId,state:"released"|"expired",reason}
    virtual void releaseMatch(const QJsonObject& body, NestCallback cb) = 0;
    // GET /internal/v1/matches/:matchId/reservation -> {matchId,workerId,rulesVersion,state,expiresAt,players,terminal}
    virtual void getReservation(const QString& matchId, NestCallback cb) = 0;

    // ---- backend/P2P_VERIFIER_LEASE_V1.md (gated by Config::p2pVerifyLease) ----
    // POST /internal/v1/p2p/verifications/claim {workerId,requestId} -> {matches:[]|[entry]}.
    // Response receive cap 3 MiB (kP2pClaimMaxResponseBytes); larger is rejected, never truncated.
    virtual void p2pClaim(const QJsonObject& body, NestCallback cb) = 0;
    // POST /internal/v1/p2p/verifications/renew {matchId,workerId,claimToken} -> {matchId,leaseUntil}
    virtual void p2pRenew(const QJsonObject& body, NestCallback cb) = 0;
    // POST /internal/v1/p2p/verifications/relinquish {matchId,workerId,claimToken,reason}
    //   -> {matchId,state:"pending_verification",nextAttemptAt,quarantined}
    virtual void p2pRelinquish(const QJsonObject& body, NestCallback cb) = 0;
    // POST /internal/v1/p2p/reject {matchId,reason,workerId,claimToken} (lease mode)
    virtual void p2pRejectClaimed(const QJsonObject& body, NestCallback cb) = 0;
    // GET /internal/v1/p2p/verifications/stats -> {quarantined:int} (no tokens)
    virtual void p2pVerificationStats(NestCallback cb) = 0;
};

constexpr qint64 kP2pClaimMaxResponseBytes = 3LL * 1024 * 1024;
constexpr qint64 kDefaultMaxResponseBytes = 4LL * 1024 * 1024;   // pre-existing read bound of every other route
constexpr qint64 kCommitMaxBodyBytes = 2LL * 1024 * 1024;
constexpr int kCommitMaxUses = 7920;
constexpr int kCommitMaxFrame = 54000;

// Real HTTP client. Async (QNetworkAccessManager), per-request timeout, redirects never followed.
// baseUrl is the backend origin (Config::nestUrl, already normalized; no "/v1").
class HttpNestClient : public QObject, public INestClient {
    Q_OBJECT
public:
    HttpNestClient(QString baseUrl, QString internalKey, int timeoutMs, QObject* parent = nullptr);
    void createGuest(const QString& name, const QString& clientIp, NestCallback cb) override;
    void profile(const QString& playerToken, const QString& clientIp, NestCallback cb) override;
    void catalog(const QString& clientIp, NestCallback cb) override;
    void purchase(const QString& playerToken, const QString& sku, int qty, const QString& purchaseId,
                  const QString& clientIp, NestCallback cb) override;
    void equip(const QString& playerToken, const QString& slot, const QString& sku, const QString& clientIp,
               NestCallback cb) override;
    void consumeItem(const ItemConsumeRequest& rq, NestCallback cb) override;
    void settleMatch(const QJsonObject& body, NestCallback cb) override;
    void p2pVerifications(NestCallback cb) override;
    void p2pVerified(const QJsonObject& body, NestCallback cb) override;
    void p2pReject(const QString& matchId, const QString& reason, NestCallback cb) override;
    void p2pRegister(const QJsonObject& body, NestCallback cb) override;
    void presenceHeartbeat(const QJsonObject& body, NestCallback cb) override;
    void reserveMatch(const QJsonObject& body, NestCallback cb) override;
    void commitMatch(const QByteArray& body, NestCallback cb) override;
    void releaseMatch(const QJsonObject& body, NestCallback cb) override;
    void getReservation(const QString& matchId, NestCallback cb) override;
    void p2pClaim(const QJsonObject& body, NestCallback cb) override;
    void p2pRenew(const QJsonObject& body, NestCallback cb) override;
    void p2pRelinquish(const QJsonObject& body, NestCallback cb) override;
    void p2pRejectClaimed(const QJsonObject& body, NestCallback cb) override;
    void p2pVerificationStats(NestCallback cb) override;

    // Normalized textual form of the accepted socket peer address for x-tetris-client-address
    // (IPv4-mapped IPv6 is reduced to IPv4; scope ids dropped). Empty when not an IP.
    static QString clientAddressHeader(const QString& peerIp);

private:
    enum class Auth { None, Player, Internal };
    void request(const QByteArray& verb, const QString& path, const QJsonObject* body, Auth auth,
                 const QString& playerToken, const QString& clientIp, bool gatewayHeaders, NestCallback cb);
    // Internal-auth request with a raw body (nullptr = no body) and an explicit response cap: a
    // larger response fails with upstreamCode "response_too_large" (never truncated).
    void requestRaw(const QByteArray& verb, const QString& path, const QByteArray* payload, Auth auth,
                    const QString& playerToken, const QString& clientIp, bool gatewayHeaders, qint64 maxResponseBytes,
                    NestCallback cb);
    QNetworkAccessManager* nam_;
    QString base_, key_;
    int timeoutMs_;
};

// In-memory stand-in for the backend used by tests, the stress tool and --dev --nest-mock.
// It produces the backend's exact HTTP status codes and JSON bodies (copied from
// backend/README.md / backend/src) and runs them through nestResultFromHttp(), so the server sees
// the same shapes as with HttpNestClient. Calls back asynchronously (queued) like the real client.
// It is NOT an integration test of the backend; see tst_nest_http for HTTP-level contract tests.
class MockNestClient : public QObject, public INestClient {
    Q_OBJECT
public:
    explicit MockNestClient(QObject* parent = nullptr);
    void createGuest(const QString& name, const QString& clientIp, NestCallback cb) override;
    void profile(const QString& playerToken, const QString& clientIp, NestCallback cb) override;
    void catalog(const QString& clientIp, NestCallback cb) override;
    void purchase(const QString& playerToken, const QString& sku, int qty, const QString& purchaseId,
                  const QString& clientIp, NestCallback cb) override;
    void equip(const QString& playerToken, const QString& slot, const QString& sku, const QString& clientIp,
               NestCallback cb) override;
    void consumeItem(const ItemConsumeRequest& rq, NestCallback cb) override;
    void settleMatch(const QJsonObject& body, NestCallback cb) override;
    void p2pVerifications(NestCallback cb) override;
    void p2pVerified(const QJsonObject& body, NestCallback cb) override;
    void p2pReject(const QString& matchId, const QString& reason, NestCallback cb) override;
    void p2pRegister(const QJsonObject& body, NestCallback cb) override;
    void presenceHeartbeat(const QJsonObject& body, NestCallback cb) override;
    void reserveMatch(const QJsonObject& body, NestCallback cb) override;
    void commitMatch(const QByteArray& body, NestCallback cb) override;
    void releaseMatch(const QJsonObject& body, NestCallback cb) override;
    void getReservation(const QString& matchId, NestCallback cb) override;
    void p2pClaim(const QJsonObject& body, NestCallback cb) override;
    void p2pRenew(const QJsonObject& body, NestCallback cb) override;
    void p2pRelinquish(const QJsonObject& body, NestCallback cb) override;
    void p2pRejectClaimed(const QJsonObject& body, NestCallback cb) override;
    void p2pVerificationStats(NestCallback cb) override;

    // test controls / inspection
    bool failAll = false;                    // simulate backend outage (HTTP 503 internal_error)
    bool failProfile = false;                // GET /v1/profile -> 503 (loadout cannot be established)
    bool failCatalog = false;                // GET /v1/catalog -> 503
    QJsonObject catalogOverride;             // non-empty: GET /v1/catalog returns this body (size-cap tests)
    bool duplicateConsumeReplies = false;
    int replyDelayMs = 0;                    // simulated backend latency
    bool failPresence = false;               // presence heartbeat -> 503 (backend outage for presence only)
    bool dropPresence = false;               // presence heartbeat never answers (models a hung request)
    bool holdProfiles = false;               // GET /v1/profile replies are computed now but held (out-of-order tests)
    int releaseHeldProfiles(bool reverseOrder);
    int heldProfileCount() const { return static_cast<int>(heldProfiles_.size()); } // delivers held profile replies; returns how many
    int settleCalls = 0, consumeCalls = 0, profileCalls = 0, presenceCalls = 0;
    std::vector<QJsonObject> presenceLog;                // every heartbeat body (accepted or not)
    struct PresenceRecord { qint64 sequence = 0; QJsonObject canonical, ack; };
    std::map<QString, PresenceRecord> presence;         // serverId -> last accepted snapshot
    std::map<QString, QJsonObject> settlements;          // matchId -> canonical request
    std::vector<QJsonObject> consumeLog;                 // every consume request body
    std::vector<QJsonObject> p2pVerdicts;                // bodies posted to verified/reject
    std::vector<QJsonObject> p2pQueue;                   // returned by p2pVerifications (one per call)
    // P2P registration (backend p2p.service.ts register()): matchId -> canonical request + response
    struct P2pRegistration { QJsonObject request; qint64 expiresAt = 0; };
    std::map<QString, P2pRegistration> p2pRegistrations;
    std::set<QString> p2pCodesUsed;                      // codes are never recycled by the backend
    std::vector<QJsonObject> p2pRegisterLog;             // every register body
    int p2pRegisterFailNext = 0;                         // next N register calls -> p2pRegisterFailStatus
    int p2pRegisterFailStatus = 503;                     // 0 = transport failure
    int p2pRegisterRetryAfterSec = -1;                   // Retry-After on injected failures (-1 none)
    bool holdP2pRegister = false;                        // register replies are computed now but held
    int releaseHeldP2pRegister();                        // delivers held register replies; returns how many
    qint64 coins(const QString& playerId) const;
    qint64 mmr(const QString& playerId) const;
    void setMmr(const QString& playerId, int mmr);
    void grant(const QString& playerId, const QString& sku, int qty);
    qint64 qty(const QString& playerId, const QString& sku) const;
    static QJsonObject catalogBody();        // exact /v1/catalog response body (seed catalog)
    static QJsonObject rulesDocument();      // exact itemRules() of backend/src/item-rules.ts

    // ---- reservations + P2P leases (contract mock aligned with backend/src/online + p2p/verifier-leases.ts) ----
    qint64 clockOffsetSec = 0;               // simulated backend (DB) clock = wall clock + offset
    qint64 mockNowSec() const;
    int dropNextReplies = 0;                 // reservation/lease routes: apply effect, then lose the reply (status 0)
    int busyNext = 0;                        // reservation/lease routes: 503 transaction_busy|verification_busy, no effect
    int busyRetryAfterSec = 1;               // Retry-After sent with transaction_busy (backend: always 1)
    int reserveCalls = 0, commitCalls = 0, releaseCalls = 0, getReservationCalls = 0;
    int claimCalls = 0, renewCalls = 0, relinquishCalls = 0;
    std::vector<QString> reservationLog;     // "reserve:<id>" "commit:<id>" "release:<id>:<reason>" "get:<id>" in call order
    std::vector<QByteArray> commitBodies;    // raw bytes of every commit request
    struct Reservation {
        QString workerId, rulesVersion, state;   // reserved|settled|released|expired
        qint64 expiresAt = 0;
        QJsonArray players;                      // canonical (items sorted by slot)
        QJsonObject canonical, response, terminal, commitCanonical;
    };
    std::map<QString, Reservation> reservations;
    // P2P lease mode: verified/reject require {workerId,claimToken}; entries come from p2pLeaseQueue.
    bool p2pLeaseMode = false;
    bool reservationsEnabled = true;         // false: new routes -> 503 reservations_disabled (backend flag off)
    bool leasesEnabled = true;               // false: claim/renew/relinquish -> 503 leases_disabled
    struct P2pLease {
        QJsonObject entry;                       // GET-queue shaped entry (registration.matchId, expiresAt, ...)
        QString state = QStringLiteral("pending");   // pending|claimed|terminal|expired
        QString token, workerId;
        qint64 leaseUntil = 0, nextAttemptAt = 0;
        int attempt = 0;
        bool quarantined = false;
        QJsonObject terminalBody, terminalResponse;
        QString terminalToken, terminalWorker;
        std::map<QString, QString> relinquishedBy;                         // token -> workerId
        std::map<QString, std::pair<QString, QJsonObject>> relinquished;   // token -> (reason, response)
    };
    std::vector<P2pLease> p2pLeases;
    void addP2pLeaseEntry(const QJsonObject& entry);
    P2pLease* leaseOf(const QString& matchId);
    struct P2pClaimRecord { QString workerId, matchId, token; QJsonObject response; };
    std::map<QString, P2pClaimRecord> p2pClaims;        // requestId -> record
    QByteArray claimPadding;                            // appended to claim entries (size tests)

private:
    struct Account {
        QString name; qint64 coins = 500, gems = 0; int mmr = 1000;
        std::map<QString, qint64> inv; QString theme = QStringLiteral("neon"), skin = QStringLiteral("default");
    };
    QJsonObject profileJson(const QString& id) const;
    void reply(NestCallback cb, int status, const QJsonObject& body, const QString& route, int times = 1);
    void fail(NestCallback cb, int status, const char* code, const char* message, const QString& route);
    const QString* accountOf(const QString& token) const;
    std::vector<std::pair<NestCallback, QJsonObject>> heldProfiles_;
    std::vector<std::function<void()>> heldRegister_;
    std::map<QString, QString> tokenHashToAcc_;
    std::map<QString, Account> acc_;
    struct Purchase { QString sku; int qty; QJsonObject response; };
    std::map<QString, Purchase> purchases_;              // playerId + '\n' + purchaseId
    struct Use { QString sku, matchId, targetId, rulesVersion; QJsonObject response; };
    std::map<QString, Use> uses_;                        // playerId + '\n' + useId
    bool hookTransient(NestCallback& cb, const QString& route);   // busyNext
    void replyMaybeDropped(NestCallback cb, int status, const QJsonObject& body, const QString& route);
    void expireIfDue(const QString& matchId);
    void sweepLeases();
    void leaseFinalize(const QJsonObject& body, bool reject, NestCallback cb);
};

}  // namespace bcs
