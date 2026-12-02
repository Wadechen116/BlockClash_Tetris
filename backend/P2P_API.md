# P2P economy and verification pipeline — source milestone

This module adds PostgreSQL-backed registration, immutable signed tickets, inventory reservations, two-peer result submissions, and a trusted verifier handoff for the native Qt client. It does **not** yet include the native deterministic replay verifier, its worker transport, or completed Qt end-to-end integration. Without an independently trusted worker verdict, agreed peer results stay pending and earn no rewards. Database installation and integration execution remain a later environment step; no Docker service is required or started by this source change.

`P2P_CRYPTO.md` specifies exact `bc-ticket-v1` Ed25519 ticket bytes and the public interoperability vector. The APIs here extend that helper; cryptographic signatures alone do not prove game legality.

## Database and configuration

Run the numbered migrations in order; `002_p2p.sql` adds five tables: matches, participants, tickets, reservations and submissions (matches hold the immutable transcript). The current backend requires schema version 4, including administrator auditing and the inventory journal. No runtime database is silently created or substituted.

Configuration:

| Variable | Purpose |
|---|---|
| `DATABASE_URL` | PostgreSQL connection; required as for the other backend services |
| `INTERNAL_API_KEY` | At least 32 characters; trusted game-worker endpoints are disabled if absent/weak |
| `P2P_TICKET_KEY_ID` | ASCII pinned issuer key ID, 1–64 identifier characters |
| `P2P_TICKET_PRIVATE_KEY_PEM` | Actual PKCS#8 Ed25519 private PEM, with real newlines; required for issuance |

There is no default or test private key in the issuance service. Missing/invalid signing configuration returns HTTP 503 **before** any inventory debit. Provision production secrets outside source control. Distribute the corresponding raw32 Ed25519 public key to native clients through a trusted keyring keyed by `kid`; do not trust a key supplied by an arbitrary peer. Normal guest/player bearer tokens cannot authorize internal endpoints. Keep `/internal/` private at ingress as well as enforcing the existing constant-time internal-key guard.

## State machine and deadlines

```text
registered -> ready -> pending_peer -> pending_verification -> settled
     \           \          \                 \
      +-----------+----------+------------------+--> expired / rejected
```

- Registration creates a **1800-second match/settlement deadline**.
- Each participant can receive one immutable ticket with a lifetime of at most **900 seconds**. Its signature/time checks apply when a peer starts the handshake.
- The second ticket must be issued before the first ticket's start deadline. If only one ticket exists when that deadline passes, its reservation is released on expiry.
- Once both tickets are issued on time, the match may continue and submit a result until the 1800-second registration deadline, even if ticket handshake validity expires during gameplay. The backend uses the registered ephemeral keys and stored immutable tickets for result signatures; it does not incorrectly reject a running match because its handshake ticket aged out.
- Expired or rejected matches restore all held items and issue no rewards. Both peer signatures alone do not extend the deadline. Worker verification must finish before the match deadline; otherwise expiry wins under the match lock.
- Expiry runs every five seconds, bounded to 50 matches per sweep; multiple service instances serialize on per-match database locks. A trusted manual sweep endpoint is available. A backlog may take more than one sweep; no promise of exact five-second refunds is made. Shutdown clears the sweep interval.

## Registration (trusted worker only)

`POST /internal/v1/p2p/matches/register`

```json
{
  "matchId":"p2p-match-0001",
  "p2pCode":"ABC123",
  "seed":"18446744073709551615",
  "rulesVersion":"bc-rules-1",
  "players":[
    {"playerId":"11111111-1111-4111-8111-111111111111","sessionPubKey":"<raw32-base64url>"},
    {"playerId":"22222222-2222-4222-8222-222222222222","sessionPubKey":"<raw32-base64url>"}
  ]
}
```

Response: `{matchId,state,expiresAt}` (UTC seconds). Player order is permanent: index 0 is host, index 1 is guest. There must be exactly two distinct account UUIDs and two distinct raw32 session keys. UUIDs are canonicalized to lowercase before storage/signing. Room codes use uppercase `[A-Z0-9]{6,16}`. The seed is a canonical decimal uint64 **string**, never a JSON number. This release supports only `bc-rules-1`; unknown versions fail closed.

The trusted signaling worker must register authenticated participants and their keys, not accept anonymous claims about another player's ID. The same normalized registration is idempotent; changed fields conflict. Match IDs cannot reuse an ordinary match settlement, and room codes are not recycled. Registration locks the shared `match:<id>` advisory key so ordinary and P2P settlement cannot race into duplicate rewards.

## Ticket and reservation (player bearer)

`POST /v1/p2p/tickets`

```json
{
  "p2pCode":"ABC123",
  "sessionPubKey":"<registered-raw32-base64url>",
  "items":[{"slot":0,"sku":"item_haste","uses":2}],
  "requestId":"ticket-request-0001"
}
```

Response: `{ticket,profile,state,rules}`. `ticket` is the flat Ed25519-signed object from `P2P_CRYPTO.md`; `rules` is the immutable, versioned draft item-rules document including its content hash. The bearer player must be a registered participant with the exact registered session key. At most eight unique slots 0–7 are supported, with 1–99 uses per slot. Only SKUs present in `itemRules().items` can be reserved, and the catalog must still mark them active, stackable `item` products. An administrator-created catalog entry without defined gameplay rules cannot gain P2P functionality merely by existing in the shop.

Within one PostgreSQL transaction the service locks the match, then both accounts in stable UUID order; checks ownership; decrements available inventory (no coin debit); records the immutable signed ticket and original per-slot reservations; and stores the exact response. Repeating the same account/request ID with the identical normalized body returns that response without another reservation. Reusing it for another body/match conflicts. A player cannot obtain a second ticket under another request ID for the same match. Replayed issuance responses contain the historical profile/state from issuance; use the state/profile APIs for current values.

Available inventory deliberately excludes held reservations. Ordinary purchases must count available plus unfinalized reserved quantity when enforcing inventory caps; otherwise an unused-item refund could overflow a cap after subsequent purchases. Reservation/refund and purchase operations coordinate through the same account row locks. Reservations keep original allowances, finalized consumed quantities and timestamps; they are not deleted to erase audit history.

## Member state

`GET /v1/p2p/matches/:matchId` (player bearer)

Response: `{matchId,state,expiresAt,startDeadline,players:[{playerId,slot,ticketIssued,summarySubmitted}],result}`. Only match members may read it. It does not expose the other player's bearer token, private key or ticket. `result` is null until terminal. Peers exchange their public signed tickets during the separately implemented authenticated P2P handshake.

## Input log and result signing

The following transcript format is an **integration contract draft**, not evidence that the Qt client/replay worker already emits it.

Each log row is either `[frame,hostKeys,guestKeys]` or `[frame,hostKeys,guestKeys,itemUses]`. Frames must cover exactly `0..finalFrame-1`, contiguous and ordered. `finalFrame` is an integer 1–54000 (at most 900 simulated seconds at 60 ticks/s). Key masks are integers 0–255. `itemUses` is an ordered array with at most 16 records per frame, each exactly `{player,slot,target}`: player/target are 0 or 1 and slot is 0–7. Item slot counts cannot exceed the player's signed allowances. Fixed target semantics from the immutable rules document are checked; full cooldown, alive-state, timing, garbage routing and outcome legality still require replay simulation.

Canonical log bytes use a separate bounded encoder, not the ticket helper's 16 KiB limit:

- Outer/row/item-use arrays preserve order.
- Numbers are validated nonnegative integers and emitted as decimal JSON.
- Item objects always emit ASCII-sorted keys `player`, `slot`, `target`.
- No whitespace, BOM or trailing newline. An omitted fourth column and a present empty item array are different byte strings.
- The inner log is capped at 2 MiB; the HTTP request parser also caps the entire settlement envelope at 2 MiB, so practical log capacity is slightly lower after summary/signature overhead.

`inputLogHash = lowercase_hex(SHA256(canonicalLogBytes))`.

Summary fields (no extras) are:

```json
{
  "v":1,
  "matchId":"p2p-match-0001",
  "ticketIds":["<host-ticket-id>","<guest-ticket-id>"],
  "finalFrame":1234,
  "inputLogHash":"<64-lowercase-hex>",
  "finalStateHash":"<64-lowercase-hex>",
  "winnerId":"11111111-1111-4111-8111-111111111111",
  "rulesVersion":"bc-rules-1"
}
```

`winnerId` may be null for a draw and otherwise must identify a participant. It is canonicalized to lowercase before signing. `ticketIds` must be host then guest. `finalStateHash` is lowercase hex SHA-256 of:

```text
UTF8("Tetris/P2P/state/v1") || 0x00 || u32le(hostBytes.length) || hostBytes
    || u32le(guestBytes.length) || guestBytes
```

Host/guest bytes are `Game::stateBytes()` version 1 after the final simulated frame,
as specified in [STATE_BYTES.md](../core/docs/STATE_BYTES.md). This is distinct from
the 32-bit CRC used for per-frame desynchronization checks. The C++/Node probe in
`tests/codex/export-state-digest.cpp` and `check-state-digest.mjs` verifies byte framing
and SHA-256 agreement; it does not verify replay legality or database integration.

Each participant signs ordinary detached Ed25519 over:

```text
UTF8("Tetris/P2P/result/v1") || 0x00 || canonicalBytes(summary)
```

Use that participant's ephemeral private key corresponding to its registered `sessionPubKey`, not the issuer key or bearer token. `summaryHash = lowercase_hex(SHA256(canonicalBytes(summary)))`, without the domain prefix. `resultSigningBytes`, `summaryHash`, `parseInputLog` and `verifyResultSignature` are exported in `src/p2p/transcript.ts`.

## Result submissions (player bearer)

`POST /v1/p2p/settle` body: `{summary,sessionSig,inputLog}`.

The backend validates the signature against the authenticated submitting participant's registered session key, verifies both immutable ticket IDs, rules, winner membership and log hash, and enforces signed item allowances. The first accepted summary/transcript is immutable. The other participant must sign the same summary hash; conflicting results return 409 and do not replace the first transcript. Repeating the same signature/summary is safe. A peer cannot submit the other peer's signature using its own identity.

First accepted participant: `{matchId,state:"pending_peer",summaryHash,inputLogHash}`. Both accepted: same shape with `state:"pending_verification"`. Neither response credits coins or finalizes item consumption. Only an already settled participant retry with the same valid stored submission can retrieve the terminal response.

## Trusted verifier handoff

- `GET /internal/v1/p2p/verifications`: `{matches:[...]}` with at most one pending immutable transcript, including registration, versioned rules, host/guest tickets, both signatures, summary/hashes, input log and deadline. Repeated polls may return the same match; no lease protocol is claimed. Worker verdicts are idempotent.
- `POST /internal/v1/p2p/verified`: `{matchId,summaryHash,inputLogHash,winnerId,consumed:[{playerId,sku,uses}]}`.
- `POST /internal/v1/p2p/reject`: `{matchId,reason}` where reason is a bounded ASCII identifier, e.g. `invalid_replay`.
- `POST /internal/v1/p2p/sweep`: explicitly performs one bounded expiry sweep.

The trusted worker must independently replay **every** input/item event under the registered seed and supported exact rules/content version, verify both signatures and issuer tickets, calculate final frame/state/outcome, then return a verdict only if all agree. Never forward a client's claim directly into `/verified`. The endpoint authorizes a trusted worker; it does not magically simulate the game itself.

Acceptance requires two peer submissions and matching stored summary/log hashes and winner. The `consumed` list is unique by player/SKU and must exactly equal the aggregate item uses in the immutable signed log, with per-slot allowances already enforced. It cannot invent a reward amount or consumption for another player. Finalization locks match then sorted accounts; stores actual per-slot consumed counts; restores unused allowances; and adds journaled fixed rewards once (winner 25 coins, other/draw 10; no ranking change). The shared `match_settlements` key and immutable terminal verdict prevent retry/double-credit. Changed verdicts conflict. Response: `{matchId,state:"settled",summaryHash,results:[{playerId,coins,mmrDelta:0}]}`.

Rejection or expiry atomically refunds all reservations once, records the terminal outcome and gives no rewards. A rejected match's repeated identical verdict returns its original response. A conflicting rejection, changed acceptance or attempt to revive another terminal state fails. An invalid replay currently results in full refund, not a cheating penalty; penalties/dispute handling are a separate product decision.

## Tests and remaining gates

Pure tests cover registration/loadout constraints, canonical transcript bytes, strict frame bounds, signature tampering, summary hashing and per-slot consumption/target validation. Real PostgreSQL tests are present in `test/p2p-postgres.integration.test.ts`; they create an isolated random schema when `TEST_DATABASE_URL` is explicitly provided. They cover concurrent issuance idempotency, missing-signer fail-closed behavior, two-peer gating, refund/reward settlement replay, expiry/rejection and ordinary/P2P match-ID collision. Without that environment variable the suite explicitly skips and is **not** evidence of exercised database transactions.

Before release: execute migrations and all PostgreSQL suites against the chosen PostgreSQL version; test refunds under concurrent purchases and failures; verify the native replay worker against the agreed final-state hash and actual business service; integrate authenticated signaling and peer key-possession proof; run both-client end-to-end and adversarial transcript tests; configure secret/key rotation, private ingress and monitoring; and validate disconnect/timeout UX. The present source milestone must not be reported as completed P2P combat-item verification end-to-end.

## Optional verifier lease upgrade

The original GET poll described above remains read-only. Schema 007 and the explicit
`P2P_VERIFIER_LEASES_ENABLED=true` workflow add claim/renew/relinquish and token-bound
verdicts. See [P2P_VERIFIER_LEASE_V1.md](P2P_VERIFIER_LEASE_V1.md); coordinate the native
verifier upgrade before enabling. A leased task cannot fall back to tokenless finalization.
Source and fake-provider tests do not establish a real PostgreSQL deployment.
