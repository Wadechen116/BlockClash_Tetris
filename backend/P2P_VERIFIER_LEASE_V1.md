# P2P verifier leases v1 — implementation contract

Status: source implemented for this wire contract, 2026-12-02. **Not deployed; migrations and PostgreSQL behavior remain unverified.** Extends [P2P_API.md](P2P_API.md) without changing ticket/log/state-byte formats. Lease mode defaults off; the legacy GET queue remains read-only and grants no ownership.

## Common rules

All routes use existing Internal Bearer auth, strict unknown-field rejection and `{error:{code,message}}`. POST success is HTTP 200. New `workerId`/`requestId` UUID identifiers are lowercase; existing `matchId` remains the unchanged 8–128 character ASCII identifier used by P2P tickets, not a new UUID requirement. Unix timestamps are UTC integer seconds. `workerId` is a verifier process UUID. A claimToken is 32 cryptographically random bytes, encoded canonical unpadded base64url (43 chars); never put it in logs, metrics or URLs. Token alone does not replace internal authentication.

New claim/renew/relinquish request bodies use the ordinary 16 KiB parser. Existing verdict/reject also remain 16 KiB. A claim response contains one transcript and may approach the existing 2 MiB log plus signatures/tickets overhead: verifier HTTP receive cap is **3 MiB** for this route, independently of the game's 1 MiB shop_catalog and 256 KiB ordinary WebSocket limits. Reject an oversized response explicitly, never truncate.

## Claim

`POST /internal/v1/p2p/verifications/claim` body `{workerId,requestId}` (both UUID).

Response `{matches:[]}` or `{matches:[entry]}` with exactly one entry. Entry has all existing GET queue fields (`registration,rules,summary,summaryHash,inputLogHash,inputLog,tickets,signatures,expiresAt`) plus `workerId,requestId,claimToken,leaseUntil,attempt`. `attempt` is a positive integer. Lease length is 60 seconds, bounded by immutable match expiresAt; it does not extend the match's 1800-second deadline.

Persist requestId and response atomically with the claim. A requestId is globally single-use: same worker/requestId returns the identical response while that claim is active, or the identical empty response if it found no work. For an expired/relinquished/reassigned/terminal nonempty claim, return 409 `claim_expired`; never allocate a different match on uncertain retry. Reusing requestId with another worker returns 409 `idempotency_conflict`. A worker starts a fresh requestId only after finishing/relinquishing, receiving confirmed empty, or reconciling a definitive 409. Retain idempotency records for 24 hours; workers must never reuse old requestIds.

Worker has at most one active claim. A fresh request while already holding one returns 409 `worker_busy`. Use server DB time, not worker wall clock, for lease decisions. Eligible rows are pending_verification, not terminal/expired/quarantined, due nextAttemptAt and without a live lease. Order by nextAttemptAt,createdAt,matchId. Short transactions must skip lock-busy candidates and try a bounded subsequent batch; preserve shared match-advisory-before-row lock order, never invert it just to use SKIP LOCKED. Expired claims become eligible for a new token/attempt. Claimed poison work cannot block unrelated matches.

## Renew and relinquish

`POST /internal/v1/p2p/verifications/renew` body `{matchId,workerId,claimToken}` → `{matchId,leaseUntil}`. Worker renews every 20 seconds while replay is in progress. A matching unexpired claim extends to min(DB now + 60 seconds, original match expiresAt). Renew never resurrects an expired token. Repeated renew is monotonic and cannot extend the match deadline. Replay must run without blocking renewal; if the worker cannot schedule renewal it must not assume continued ownership.

`POST /internal/v1/p2p/verifications/relinquish` body `{matchId,workerId,claimToken,reason}`; reason is `transient_failure`, `shutdown` or `unsupported_worker`. Response `{matchId,state:"pending_verification",nextAttemptAt,quarantined}`. Only an active owner can relinquish. Exact same-token/reason retry returns the recorded response, even after reassignment, without touching the new claim. A different relinquish reason for the same token conflicts. No refund, reward or cheating rejection occurs on relinquish.

Backoff after relinquish or lease timeout: min(60, 2^(attempt-1)) seconds. At attempt 8 without terminal verdict, quarantine for diagnostics, expose a counter, and allow the original match deadline to expire/refund normally. It does not imply cheating and gives no rewards. Unsupported rules/hash versions are operational errors unless an independently checked immutable transcript itself is invalid. Worker-local repeated network failures use bounded backoff with the same pending request/token.

## Verdicts and fencing

Existing POST `/internal/v1/p2p/verified` retains `{matchId,summaryHash,inputLogHash,winnerId,consumed}` and adds required `{workerId,claimToken}` in lease mode. Existing POST `/internal/v1/p2p/reject` retains `{matchId,reason}` and adds required `{workerId,claimToken}`. Existing summary/log/winner/consumption checks and reject-reason validation remain unchanged. Claim ownership is checked under the same match lock as finalization; at or after leaseUntil/expiresAt a new verdict cannot finalize. A stale or reassigned token returns 409 `claim_expired` and cannot revoke the replacement worker's claim.

Terminal replay: the same stored semantic verdict and same winning worker/token returns the original terminal response without new credit, even after lease expiry. Different terminal verdict returns 409 `idempotency_conflict`; matching semantic data from a different token is not authorized terminal replay. No token appears in public match state or public player responses. A transient worker/runtime/network error uses relinquish, never reject. Both peer signatures alone still grant nothing.

GET `/internal/v1/p2p/verifications` remains a read-only compatibility view. It does not claim ownership and does not expose tokens. In lease mode, no-token verdict/reject returns 409 `claim_required`. Upgrade verifier and backend together with an explicit feature gate; do not let old writers bypass fencing. A newly deployed verifier must fail closed if claim API is unavailable; no automatic downgrade to tokenless finalization. The implementation handoff must state how lease mode is enabled; this document alone enables nothing.

Deployment replay exception (memory 075): a previously settled/rejected match with **no lease attempt history** may replay its exact tokenless semantic terminal request after the flag is enabled. Return only its saved response; a changed semantic request conflicts and cannot produce new effects. Parse ownership optionally, then decide this exception under the match lock. Nonterminal matches in lease mode still require a claim, and every previously leased terminal match still requires its winning token even when the flag is disabled. This preserves recovery of an old unknown HTTP outcome without permitting tokenless new finalization.

## Errors and verification

| Status | Code | Meaning |
|---|---|---|
| 400 | `invalid_request` | Unknown field, malformed UUID/token or reason |
| 401 | `internal_unauthorized` | Internal auth failure |
| 404 | `match_not_found` | Match does not exist |
| 409 | `claim_required` | Lease-mode verdict lacks ownership fields |
| 409 | `claim_expired` | Missing, stale, expired, reassigned or unusable claim |
| 409 | `worker_busy` | Process already owns another live claim |
| 409 | `idempotency_conflict` | RequestId, relinquish or terminal request mismatch |
| 409 | existing verdict codes | Transcript/consumption/winner mismatch; no rewards |
| 503 | `verification_busy` | A coordination lock is busy; retry the same request with bounded backoff |
| 503 | `transaction_busy` | Confirmed transaction contention exhausted retries; Retry-After: 1 |
| 413 / 429 | existing parser/rate codes | Bounded retries, never invent verdict |

Match expiry always wins over a first verdict at its deadline and triggers existing refund/no-reward policy. Lease expiry alone never refunds inventory. Tests must cover uncertain claim replay, empty replay, competing workers, expired fencing, renewal race, relinquish retry after reassignment, poison-job bypass/quarantine, terminal replay, and original-deadline races. PostgreSQL lock/concurrency evidence remains deferred until a database is configured.

Implementation clarifications (memory 067/068): `P2P_VERIFIER_LEASES_ENABLED` is enabled only when exactly `true`; disabled new claim/renew/relinquish routes return HTTP 503 `leases_disabled`. A previously claimed job must still require token ownership if the flag is subsequently turned off, so configuration cannot reopen a tokenless finalization path. `GET /internal/v1/p2p/verifications/stats` returns `{quarantined:<nonnegative integer>}` through Internal Bearer authentication; it never includes claim tokens. Attempt 8 is quarantined only after its eighth failure/relinquish/timeout, not while a valid eighth replay is running; no ninth claim. All finalization ownership/expiry checks happen in the same locked SQL transaction as the verdict mutation, using `clock_timestamp()` after lock acquisition.
