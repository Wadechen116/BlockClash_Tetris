# Native administration API

This API supports a separately built native Qt Quick/QML administration application. It does not provide a browser frontend. `AdminModule` imports `EconomyModule`; the application root must import `AdminModule` and apply migration `003_admin.sql` before serving requests.

## Authentication and exposure

Set `ADMIN_API_KEY` to an independently generated secret of at least 32 characters, without whitespace. It must differ from `INTERNAL_API_KEY`. Missing, weak or reused configuration disables administration: requests return HTTP 403 `admin_unauthorized`. Every route requires `Authorization: Bearer <ADMIN_API_KEY>`. No default key exists. Do not embed it in a shipped game client, write it to logs, store it in source control, or pass it as a URL/query parameter. Configure authenticated operator access through the native administration app and HTTPS/private networking. The public game ingress should deny `/admin/` and `/internal/` routes.

All routes use the existing request rate guard (240 requests/minute/source address); multiple admin windows behind the same address share that budget. This is a single operator-key implementation, not a complete RBAC/identity system. Native administration must store credentials in an operating-system credential store before a commercial release.

Errors follow the existing `{error:{code,message}}` API shape. Unknown JSON/query fields, non-integer money, invalid booleans and unbounded pagination are rejected. Only explicit, parameterized data fields enter SQL. Responses never query or expose session/token tables. Treat returned names and descriptions as plain text in Qt/QML; do not render them as HTML.

## Routes

| Method | Path | Request / response |
|---|---|---|
| GET | `/admin/v1/overview` | Live player/connection counters from authenticated worker heartbeats; shape below |
| GET | `/admin/v1/catalog` | `{items:[{sku,name,kind,price,currency,stackable,description,active,version,localized}]}` including inactive entries |
| POST | `/admin/v1/catalog` | Body `{sku,name,kind,price,currency,stackable,description,active,localized?}` → HTTP 201 `{item}` |
| PATCH | `/admin/v1/catalog/:sku` | `{expectedVersion,name?,price?,description?,active?,localized?}` → HTTP 200 `{item}` |
| GET | `/admin/v1/orders?limit=25&offset=0&playerId=<optional-UUID>` | `{orders:[{playerId,purchaseId,sku,qty,unitPrice,currency,createdAt}],limit,offset}` |
| GET | `/admin/v1/players/:id/profile` | `{profile}` using the standard player profile schema |
| GET | `/admin/v1/audit?limit=25&offset=0` | `{entries:[{id,actor,action,target,details,createdAt}],limit,offset}` |

Prices are integer coins/gems units from 1 to 10,000,000. SKU identifiers are 1–64 ASCII identifier characters. Names are NFC-normalized, trimmed, and limited to 96 Unicode code points. Descriptions allow up to 4096 code points and line breaks; control/format characters are rejected. `kind` is `theme`, `skin`, `effect`, or `item`; combat `item` entries must be stackable, and cosmetic entries must not be stackable. Pagination accepts decimal integer query strings: `limit` 1–100 (default 25), `offset` 0–10000 (default 0).

## Live operations overview

`PresenceModule` is imported by the application root. `/admin/v1/overview` uses the same
administrator authorization as the other operator routes. Its response is:

```json
{
  "observedAt": "2026-12-02T05:00:00.000Z",
  "fresh": true,
  "source": "game-server-heartbeats",
  "ttlSeconds": 30,
  "onlinePlayers": 3,
  "lobbyPlayers": 1,
  "queuedPlayers": 1,
  "playingPlayers": 1,
  "connections": 5,
  "reportingServers": 2
}
```

These numbers are a contract example, not deployment statistics. Online players are unique
authenticated player UUIDs across currently reporting workers. Raw WebSocket connections
are counted separately and may include unauthenticated sockets. A player reported on more
than one worker counts once; state precedence is match, then queue, then lobby. Disconnect
grace periods do not make a disconnected player online. Offline solo play is not an online
session, and direct peers are counted only while also connected to a reporting game worker.

Workers report every five seconds and after debounced state changes. The native dashboard
polls every five seconds; this is live status with polling delay, not historical analytics.
Each snapshot expires after 30 seconds according to the business process's monotonic clock.
With no active reports, `fresh` is false and **all six counters are null**. A live worker
reporting no players instead produces a measured zero. The UI must show unknown/stale on
errors, lost connectivity or expired data instead of displaying a fabricated zero.

The collector is process-local to one Nest instance. It does not aggregate independent Nest
replicas or persist online history; a shared collector/store is required before scaling the
business API horizontally. See [presence/README.md](src/presence/README.md) for worker limits,
sequence replay handling and the internal heartbeat contract. This telemetry does not change
balances, grant rewards, or authorize purchases.

On editing, send the version returned by GET as `expectedVersion`. A successful update increments version. A stale edit returns HTTP 409 `version_conflict`, without replacing the newer row; reload the item before retrying. An existing SKU on create returns 409 `catalog_exists`; a missing SKU on update returns 404 `item_not_found`. At least one editable field must be provided. The API cannot change SKU, kind, currency, stackability or game-effect parameters on existing items, and has no balance-credit endpoint. Creating a catalog item does not add its effects to the versioned C++ game rules: deploy and validate compatible content/rules before activating new combat SKUs.

Catalog changes and an audit insertion commit in one PostgreSQL transaction. Audit actor is `key:` plus the first 16 hex digits of SHA-256 of the authorized key, never the key itself. Audit details contain the new item and, on update, its previous state. Migration 003 prevents ordinary UPDATE, DELETE and TRUNCATE against `admin_audit`. A database owner/superuser can disable triggers; use a restricted runtime role, tested backups and independent audit retention for production. Audit IDs are returned as strings to preserve PostgreSQL bigint precision. Timestamps use ISO 8601 UTC. Orders are saved purchase records; no order cancellation/refund action is implemented.

## Verification and remaining release gates

Run `npm run build` and `npm test`; pure admin validation/key tests do not require PostgreSQL. The application currently expects schema 5, including migration 005 for catalog translations. Real PostgreSQL verification must include concurrent edits, transaction rollback when audit insertion fails, immutable audit triggers, pagination and role permissions. These database behaviors are not certified by validation-only tests.

Before a commercial release, add operator identities/RBAC, key rotation and revocation, secure native credential storage, approval rules for sensitive catalog changes, server-side request logging without secrets, database integration tests and alerting. This initial operator-key API supplies real catalog/order/audit functionality; it does not by itself satisfy all commercial administration requirements.

## Catalog translations

Public and admin catalog responses include `localized`, with `zh-TW` generated from base fields and any available translations for `zh-CN`, `en`, `th`, `vi`, `ja`, `ko`, `ru`. Create/PATCH accept an optional partial map of the seven non-default locales; each entry is a complete `{name,description}` pair. PATCH also accepts `null` to delete a locale. Omitted locales are preserved, and every translation change shares the version check and audit transaction. Exact catalog POST/PATCH routes allow up to 256 KiB JSON; ordinary routes remain at 16 KiB. See [LOCALIZATION.md](LOCALIZATION.md) for bounds, examples and draft review status.
