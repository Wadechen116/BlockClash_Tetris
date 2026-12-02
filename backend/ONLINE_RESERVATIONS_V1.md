# Online reservations v1 — implementation contract

Status: source implemented for this wire contract, 2026-12-02. **Not deployed; migrations and PostgreSQL behavior remain unverified.** Existing `/items/consume` and `/matches/settle` remain supported for nonreserved matches. New reservation admission defaults off. No database installation, Docker, payments or ranking changes are required for source development.

## Common rules

All paths below are under `/internal/v1/matches`, require the existing Internal Bearer key, and use `{error:{code,message}}` errors. POST success is HTTP 200. Unknown fields are rejected. UUID strings are canonical lowercase; integers must be JSON safe integers. `workerId` identifies a process, not an address or a separate authorization credential. Do not accept a worker-supplied URL.

Only exact POST `/internal/v1/matches/commit` gets a 2 MiB UTF-8 JSON body parser, with compression disabled. Reserve/release remain 16 KiB. An oversized body returns 413; invalid JSON returns 400. Worker must serialize and check the complete envelope before enqueueing it. Up to 7920 use events are allowed, but the byte bound is independently mandatory.

Lock order is shared `match:<id>` advisory lock, then matching reservation row, then participant accounts in sorted UUID order, then inventory. Ordinary settlement, P2P registration/settlement, reservation finalization and expiry must coordinate through the same match identity. Available inventory plus **all** unfinished online/P2P holdings count against purchase caps.

## Reserve

`POST /reserve`

```json
{
  "matchId":"<uuid>", "workerId":"<process-uuid>", "rulesVersion":"bc-rules-1",
  "players":[
    {"playerId":"<uuid>", "team":0, "items":[{"slot":0,"sku":"item_slow","uses":2}]},
    {"playerId":"<uuid>", "team":1, "items":[]}
  ]
}
```

`team` is required to validate opponent targets in 2v2–5v5; it is the only addition to memory proposal 062. There are 2–10 distinct players, exactly teams 0/1 of equal size 1–5. Player order is immutable. Items may be empty; each player has at most eight unique slots 0–7, unique SKU per player, each allowance 1–99. SKU must have an immutable rule in `bc-rules-1`, and be an active stackable catalog item. Reserve validates and holds all participants' inventory atomically; partial reservation is forbidden.

Response: `{matchId,state:"reserved",expiresAt,players,rules}`. `expiresAt` is UTC integer seconds; deadline is creation time + 1800 seconds, never extended by retry. `players` echoes canonical validated allowances and teams; `rules` is the existing full rules document including contentHash. Creation or exact retry returns the same stored response, even after termination; **receipt of an old reserve response never authorizes starting a new game**. Reconcile via GET after any restart or delayed replay. A different normalized reserve request for the same ID returns 409 `idempotency_conflict`. Sort item slots during normalization; preserve player order.

Worker must limit reserved games to at most 900 seconds, with a 600-second settlement margin strictly inside the reservation deadline. Fail startup if reservation mode is configured incompatibly. Do not begin play on failed/unknown reservation, and do not silently start without selected items.

## Commit

`POST /commit`

```json
{
  "matchId":"<uuid>",
  "results":[{"playerId":"<uuid>","won":true},{"playerId":"<uuid>","won":false}],
  "uses":[{"useId":"<uuid>","playerId":"<uuid>","slot":0,"frame":120,"targetId":"<uuid>"}]
}
```

Results include every registered participant exactly once, in registration order. Each team has a consistent `won`; either one winning team or all false (draw), never both teams winning. No caller-supplied reward, SKU aggregate or price is accepted. Each use contains exactly the five shown fields; frame is 0–54000, slot references that player's allowance, target is a participant. Self-target rules require targetId == playerId; opponent rules require different teams. Uses are ordered by nondecreasing frame, with unique useIds within the match. Duplicate events are rejected, not counted twice. A slot's number of events cannot exceed its allowance. The trusted authority is responsible for cooldown and simulation legality; this is not an independent replay verifier.

Response: `{matchId,state:"settled",results:[{playerId,coins,mmrDelta:0}]}` in registration order. Rewards use the shared currency policy, never client amounts. Validation, final consumption, unused-item refund, append-only journals, rewards and immutable terminal request/response commit together. No later catalog activation/name changes alter already-held allowances.

Exact normalized commit replay returns the saved terminal response without new effects. Different commit after settlement returns 409 `idempotency_conflict`. Terminal replay is checked before expiry; an already settled request remains replayable after its original deadline. First-time commit at or after expiresAt loses to expiry and returns 409 `reservation_expired`, with refund and no rewards. A released reservation returns 409 `reservation_closed`.

## Release and reconciliation

`POST /release` body `{matchId,reason}`; reason is one of `start_failed`, `aborted`, `worker_restart`, `shutdown`. Response `{matchId,state:"released",reason}`. First release refunds every allowance, journals once and grants no rewards. Exact repeat returns stored response; a changed reason returns 409 `idempotency_conflict`. Settled reservations cannot be released (409 `reservation_closed`). If expiry already won, return the authoritative `{matchId,state:"expired",reason:"deadline"}` without another refund.

`GET /:matchId/reservation` returns `{matchId,workerId,rulesVersion,state,expiresAt,players,terminal}` where state is `reserved|settled|released|expired`, players are the immutable original allowances, terminal is null while reserved and the saved commit/release/expiry response otherwise. A reserved row past its deadline must be finalized expired before responding. Missing match returns 404 `reservation_not_found`. This endpoint never writes rewards based on worker claims.

State machine: `reserved -> settled|released|expired`; terminal states never reopen. A bounded expiry sweep uses the same locks, isolates per-match failure and retries later. A reserved match ID must reject legacy `/items/consume` and `/matches/settle` calls with 409 `reservation_required`, so neither can double-charge or bypass holdings. Conversely, an ID already used by legacy settlement/P2P cannot be reserved.

## Crash semantics and errors

Authority durably records useId/playerId/slot/frame/targetId before exposing an accepted effect. Failed journal write rejects use. This provides deduplication within the authority lifecycle, not a claim of exactly-once cross-process visual effects. A crash without a durable complete final outcome aborts and releases the game with no rewards. A durable final commit in outbox must be retried/reconciled first; never race a speculative release against it. Unknown HTTP/COMMIT outcomes are reconciled, not assumed rolled back.

| Status | Code | Meaning |
|---|---|---|
| 400 | `invalid_request` | Shape, bounds, teams, duplicate event, invalid target/allowance |
| 401 | `internal_unauthorized` | Missing/invalid internal credential |
| 404 | `reservation_not_found` | No online reservation |
| 409 | `idempotency_conflict` | ID/request reuse or conflicting terminal payload |
| 409 | `inventory_insufficient` | At least one allowance unavailable; nothing held |
| 409 | `reservation_required` | Legacy operation attempted on reserved match |
| 409 | `reservation_expired` / `reservation_closed` | New commit cannot proceed |
| 409 | `item_unavailable` | SKU has no approved active item/rules definition |
| 413 | parser error | Full request exceeds route body bound |
| 429 | `rate_limited` | Existing rate guard; bounded same-request retry |
| 503 | `transaction_busy` | Confirmed contention exhausted bounded retries; Retry-After: 1 |

Unexpected/ambiguous transport or 5xx: retry the **same** immutable request; do not generate new IDs. Worker outbox keeps permanent conflicts for diagnostics without retry loops. Before enabling: implement source, boundary/concurrency/rollback tests, then real PostgreSQL verification when the user configures it. No claim that these routes are available until implementation handoff.

Implementation clarifications (memory 067/068, admission correction 071): `ONLINE_RESERVATIONS_ENABLED` admits new reserve calls only when exactly `true`; otherwise reserve returns HTTP 503 `reservations_disabled`. Authenticated commit/release/GET reconciliation remain available for existing records even when admission is disabled; missing records still return 404, never create new reservations. Legacy-operation guards, purchase-cap accounting and expiry of already-created holdings also remain enforced when the flag is off. Reserve must reject an existing legacy item-consumption receipt for this match ID, not just a prior settlement. Use database `clock_timestamp()` after acquiring locks, rather than a transaction-start timestamp, to decide first finalization at the deadline.
