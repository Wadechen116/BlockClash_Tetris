# Tetris business API

NestJS/TypeScript API for the native Qt Quick/QML client. This directory contains no browser frontend. PostgreSQL is required; the service never silently falls back to an in-memory wallet.

## Run locally

Requires Node.js 22.18+ and a PostgreSQL database. Nest packages are pinned to 12.6.3 in the lockfile. Development does not require Docker. Database installation/configuration is deferred by user request; until a connection is configured, only the database-independent build/tests can run. From this directory:

```sh
npm ci
export DATABASE_URL='postgresql://tetris:tetris@127.0.0.1:5432/tetris'
npm run migrate
npm run build
npm start
```

PowerShell users set environment variables with `$env:DATABASE_URL = '...'` instead. `.env.example` documents configuration; the process reads actual environment variables and does not automatically load `.env` files. Defaults: `HOST=127.0.0.1`, `PORT=3000`, session lifetime 30 days. `PGSSL=require` enables server certificate verification; install the appropriate CA for your PostgreSQL service. Schema migrations use one advisory lock and one transaction per numbered SQL file. This unreleased source expects schema version 7 (economy, P2P reservations, native administration, inventory journal, catalog translations, online reservations and verifier leases) and fails startup if the schema is missing or incompatible. The initial migrations remain development drafts because no project database has been deployed or tested here; freeze migration history before the first real installation.

## Native-client API

All request/response bodies are JSON. Money uses integer units; only the server catalog sets prices. Request bodies reject unknown fields. Errors have a stable `{ "error": { "code": "...", "message": "..." } }` shape. Responses include `x-request-id`. No CORS browser configuration is needed for the native client.

| Method | Path | Body / response |
|---|---|---|
| POST | `/v1/auth/guest` | `{name}` → `{playerId,token,profile}` |
| GET | `/v1/profile` | Bearer token → `{profile}` |
| POST | `/v1/auth/logout` | Bearer token → 204, revokes session |
| GET | `/v1/catalog` | `{items:[{sku,name,kind,price,currency,stackable,description}],rules,walletPolicy}` |
| POST | `/v1/purchases` | Bearer token; `{sku,qty,purchaseId}` → `{purchaseId,profile}` |
| POST | `/v1/equip` | Bearer token; `{slot:"theme"|"skin",sku}` → `{profile}` |
| GET | `/healthz` | `{status:"ok",database:"ready",schemaVersion:7}` or 503 |

`profile` contains `{id,name,coins,gems,mmr,inventory:[{sku,qty}],equipped:{theme,skin}}`. Player names accept 1–24 visible Unicode code points, trim whitespace and normalize NFC. Guest sessions use cryptographic 256-bit tokens; only SHA-256 digests are stored. Expired or unknown tokens produce HTTP 401. Password/social login, refresh rotation and secure OS credential storage are later work.

**Development economy policy:** a newly created guest receives 500 coins and the default `neon` theme, with an initial-grant ledger entry. Guests currently can create multiple accounts; this grant must not be treated as real-money value or a transferable entitlement. Before a public launch, define account verification, anti-abuse limits, grant policy and recovery. Gems have no client-facing credit endpoint. Real payment integration is deferred by user request.

`coins` is presented to players and operators as **遊戲幣** (virtual game currency).
`src/currency-policy.ts` defines one shared policy for the new-player grant and authoritative
ordinary/P2P settlement rewards. Catalog responses publish a detached `walletPolicy`:

```json
{"currency":"coins","displayName":"遊戲幣","initialGrant":500,"matchRewards":{"win":25,"other":10},"realMoneyEnabled":false,"offlineRewards":false}
```

The current values remain development economy settings. Only authenticated server-side
transactions grant or spend this currency; offline scores do not credit spendable balances.
Purchases debit the same existing `accounts.coins` wallet and immutable ledger in the same
transaction as inventory/order updates. The native client refreshes an authoritative profile
after confirmed online settlement and purchase success, rather than repeatedly adding a
reward delta locally. `gems` remains a reserved field, with no top-up/payment route enabled.

Catalog seeds include `neon`, `ocean`, `sunset` themes and combat consumables `item_haste`, `item_slow`, `item_obscure`. No assumption restricts combat items to a particular game mode. The additive `rules` object defines their mapping to shared C++ item IDs 1–3, integer frame durations/cooldowns, target and stacking under `bc-rules-1`, with a canonical content hash. The balance is explicitly a draft. The game worker must validate and use this immutable rule version; changing its meaning requires a new version. The economy service alone does not simulate effects.

Purchase quantities are integers 1–99. Cosmetics are non-stackable. Generate a unique `purchaseId` (8–128 ASCII identifier characters) once per intended transaction and retain it until the result is known. Retrying the same account/key/SKU/quantity returns the exact saved result without another debit, including its historical profile snapshot; refresh `/v1/profile` for current balances. Reusing a key for another payload returns HTTP 409 `idempotency_conflict`. Failed purchases do not reserve the key. Account-row locks serialize concurrent debits, inventory updates, ledger entries and order recording in a PostgreSQL transaction.

Common errors: `invalid_request`/`invalid_quantity` 400, `invalid_token` 401, `item_not_found` 404, `already_owned`/`not_owned`/`insufficient_funds`/`idempotency_conflict` 409, `rate_limited` 429. Database failures return sanitized errors without SQL, connection strings or stack traces.

Recoverable transaction contention is retried after confirmed rollback. Exhaustion returns
503 `transaction_busy` with `Retry-After: 1`; preserve the original idempotency key.
Migration 004 journals all inventory mutations and protects both ledgers from ordinary
UPDATE/DELETE/TRUNCATE operations. See [TRANSACTION_RECOVERY.md](TRANSACTION_RECOVERY.md)
for retry boundaries, P2P refund recovery, role requirements and the read-only reconciliation command.

## Trusted worker API

These routes require `Authorization: Bearer <INTERNAL_API_KEY>`. The configured key must have at least 32 characters; missing/weak configuration disables access. Keys are compared in constant time after checking byte length. Never embed this key in a Qt client. Keep the default loopback bind or a private service network, and configure the public reverse proxy to deny all `/internal/` routes.

| Method | Path | Body / response |
|---|---|---|
| POST | `/internal/v1/items/consume` | `{playerId,sku,useId,matchId,targetId,rulesVersion}` → `{useId,sku,profile}` |
| POST | `/internal/v1/matches/settle` | `{matchId,results:[{playerId,won}]}` → `{matchId,results:[{playerId,coins,mmrDelta}]}` |
| POST | `/internal/v1/presence/heartbeat` | `{serverId,sequence,connections,players:[{playerId,state}]}` → `{serverId,sequence,acceptedAt,expiresAt,idempotent}` |

Presence accepts only the internal worker bearer, not player/admin credentials. Each worker
uses a fresh process UUID and positive increasing sequence; states are `lobby`, `queue` or
`match`. Snapshots are bounded at 10,000 unique players/100,000 raw connections and have a
30-second lease. Only this exact POST path permits 1 MiB JSON; other ordinary routes retain
16 KiB limits. The separate [native administration overview](ADMIN_API.md#live-operations-overview)
aggregates unique online players, state counts and connections without exposing player IDs.

The authenticated authoritative worker must validate match membership, alive state, valid target/team, cooldown and rules version **before** requesting consumption. `useId` is an 8–128 character identifier unique per intended use. Successful consumption is durably idempotent and bound to SKU, match, target player and rules version; reusing a key in another context conflicts. A consumed item must not be applied twice on network retries. The ordinary online contract is an immediate debit, not a distributed reservation/commit/refund protocol: do not advertise crash-safe exactly-once gameplay effects until worker-side durable application and recovery are implemented. P2P has a separate reservation/verified-settlement flow described in [P2P_API.md](P2P_API.md).

Settlement accepts 2–10 unique players, sorts IDs to avoid row-lock ordering deadlocks, and uses a match advisory lock. Identical outcomes replay; altered outcomes conflict. Registered P2P matches are rejected here and must use the verified P2P workflow. Rewards are currently 25 coins for a winner and 10 for a non-winner, journaled once. `mmrDelta=0` is explicit: ranking is not implemented. The internal caller is responsible for registering authoritative completed matches and preventing fabricated results. A shared secret alone does not prove a match actually occurred.

Services are exported through `EconomyModule`: `AuthService.authenticate(token)`, `EconomyService.profile()`, `catalog()`, `purchase()`, `equip()`, `consumeItem()`, `settleMatch()`, plus `Database` for typed SQL and transactions. The Qt game worker and any gateway should use these APIs rather than mutate wallet tables directly.

## Verification

```sh
npm run build
npm test
TEST_DATABASE_URL='postgresql://user:password@localhost/test_database' npm test
```

Validation, Ed25519 interoperability and Nest HTTP contract tests run without PostgreSQL. HTTP tests use real routing, guards, parsing and error handling with explicit provider doubles; they do not validate database operations. Database integration tests explicitly skip when `TEST_DATABASE_URL` is absent; a skipped run is not evidence of database correctness. With the variable set, tests create a random isolated schema, apply the real migration and remove only that schema afterward. The test role needs schema creation rights. Tests cover concurrent purchase replay, insufficient funds under competing transactions, ownership/equipment, item-use replay, session hashing/revocation and settlement replay/conflict.

## Remaining release gates

- Run PostgreSQL integration tests in CI and on the deployment version; test migrations from populated databases.
- Terminate HTTPS at a configured trusted ingress; deny internal routes publicly and rotate worker secrets.
- Per-process HTTP rate limits are a development safeguard (10 guest creations/min/IP, 240 other API requests/min/IP). Deploy shared enforcement at ingress for multiple instances; configure proxy/IP policy explicitly.
- A trusted Qt gateway must supply `x-tetris-gateway-key` matching `INTERNAL_API_KEY` and `x-tetris-client-address` containing the actual accepted socket peer IP. Only a valid secret plus a syntactically valid IP lets the limiter use this address. Unsigned headers and ordinary `X-Forwarded-For` are ignored. Never forward these fields from client input; never expose the key to clients. Player bearer authorization stays separate. Authenticated internal routes have a separate 2400 requests/minute worker budget.
- Add verified accounts/recovery, secret management, account-wide session controls, abuse monitoring and payment receipt verification after payment requirements are defined.
- Add authoritative match registration and durable item reservations/application recovery across worker crashes.
- Native operator API/source is documented in [ADMIN_API.md](ADMIN_API.md), with the separate Qt application in `../admin`. Operator-key authentication is an initial mechanism; role-based access, credential management and database-backed operator audit verification remain release gates.
- Establish tested backup/restore, telemetry/alerts, load targets and sustained load tests. Do not label the current API a production-ready commercial release solely because it compiles.

Catalog text supports eight locales through the optional `localized` map. Base fields remain Traditional Chinese; native administration can edit partial translations atomically. See [LOCALIZATION.md](LOCALIZATION.md) for locale keys, deletion, fallback responsibilities and draft-seed status.

## Reserved online games and leased P2P verification

Schema 006 adds online match reservations; 007 adds verifier claims. Both source workflows
require a coordinated native-worker upgrade. `ONLINE_RESERVATIONS_ENABLED=true` admits new
`POST /internal/v1/matches/reserve` calls. Existing reservation commit/release/reconciliation
remain accessible to authenticated workers if admission is disabled. `POST /internal/v1/matches/commit`
accepts at most 2 MiB; other ordinary JSON routes remain 16 KiB. Legacy consume/settle cannot
bypass reservations, and purchase limits include both online and P2P held inventory even
with feature flags disabled. See [ONLINE_RESERVATIONS_V1.md](ONLINE_RESERVATIONS_V1.md).

`P2P_VERIFIER_LEASES_ENABLED=true` enables claim/renew/relinquish. Lease-mode verdicts require
a matching active claim; previously claimed jobs stay fenced even if the flag is disabled.
The old GET queue grants no ownership. Use a 3 MiB response receive cap only for claimed
transcripts. See [P2P_VERIFIER_LEASE_V1.md](P2P_VERIFIER_LEASE_V1.md) for retry, lease and
original-deadline rules. Both flags default off; do not infer integration readiness from
source presence or provider-double tests. PostgreSQL configuration remains deferred.
