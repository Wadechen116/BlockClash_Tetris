# P2P ticket signing contract: `bc-ticket-v1`

This is an interoperability helper and a public test vector, not a ticket issuer, inventory reservation service, P2P game implementation or replay validator. It is intended for the native Qt/C++ client and authoritative business backend to implement the same byte-level contract. No web frontend is included.

## Signed object

The transmitted ticket is a flat JSON object containing exactly these fields:

| Field | Type and constraint |
|---|---|
| `v` | Integer `1` |
| `kid` | Pinned issuer key ID, ASCII identifier, 1–64 characters; **signed** |
| `ticketId`, `matchId` | ASCII identifiers, 1–128 characters |
| `seed` | Canonical decimal unsigned uint64 **string**, `0` through `18446744073709551615`; no leading zeroes except `0` |
| `playerId`, `peerPlayerId` | Distinct ASCII identifiers, 1–128 characters |
| `items` | Array of 0–8 `{slot,sku,uses}` objects; slots are unique integers 0–7; SKU is an ASCII identifier of 1–64 characters; uses is an integer 1–99 |
| `rulesVersion` | ASCII identifier, 1–64 characters |
| `sessionPubKey` | Raw 32-byte ephemeral Ed25519 public key, canonical unpadded base64url |
| `issuedAt`, `expiresAt` | Nonnegative safe integer UTC seconds; `1 <= expiresAt-issuedAt <= 900` |
| `sig` | Detached 64-byte Ed25519 signature, canonical unpadded base64url; this field alone is excluded from the signed object |

Identifiers use only `[A-Za-z0-9_.:-]`. Unknown, extra or missing fields are rejected, including an `algorithm`/`alg` field. Each item must have exactly the three listed fields. Array order is meaningful and is not sorted; the same slots reordered form a different signed object. Item limits mean authorized allowances, not proof an item was reserved or consumed.

## Canonical UTF-8 bytes

`canonicalBytes(unsignedTicket)` applies this protocol-specific encoding:

1. Object keys must be nonempty printable ASCII, sorted by ascending ASCII byte value recursively. The ticket schema narrows actual keys to the set above.
2. Array order is preserved. Sparse arrays and additional array properties are rejected.
3. Values may only be null, booleans, strings, safe integer numbers, arrays and ordinary objects. Numbers outside `[-9007199254740991,9007199254740991]`, fractions, NaN, infinities and negative zero are rejected. Integers are decimal without exponent notation, leading zeroes or a plus sign.
4. Strings must contain Unicode scalar values and already be NFC. Non-NFC text and lone UTF-16 surrogates are rejected rather than silently normalized. Encode Unicode as UTF-8; do not add a BOM.
5. JSON strings use `"` delimiters and escape `"`, backslash, backspace, form feed, newline, carriage return and tab as `\"`, `\\`, `\b`, `\f`, `\n`, `\r`, `\t`. Other U+0000–U+001F characters use lowercase four-digit `\u00xx` escapes. Other Unicode scalars, including U+2028/U+2029, remain literal UTF-8. `/` is not escaped.
6. There is no whitespace between tokens, no trailing newline and no trailing commas. Accessors, symbols, nonenumerable object fields, exotic objects and unsupported JS values are rejected.
7. Limits: 16 KiB canonical bytes, depth at most 16, at most 2048 values, at most 128 fields per object and 1024 array entries. The ticket's narrower schema applies in addition.

This is **not** a claim of RFC 8785/JCS compliance. A native implementation must use this exact format and verify the test vector rather than assume its generic JSON serializer produces matching bytes. JSON parsers must reject duplicate field names before trust decisions; this TypeScript helper accepts an already parsed object and cannot recover duplicate keys that a parser discarded. Raw tickets must also have a transport size limit before parsing.

## Signing and verification

The signed message is the byte concatenation:

```text
UTF8("Tetris/P2P/ticket/v1") || 0x00 || canonicalBytes(unsignedTicket)
```

The prefix is exactly 21 bytes, hex `5465747269732f5032502f7469636b65742f763100`. The terminating zero is a byte, not the two characters backslash and zero. Use ordinary detached **Ed25519**, not Ed25519ph, Ed25519ctx, a prehashed SHA-256 message, an HMAC or an algorithm inferred from ticket data.

TypeScript exports from `src/p2p/crypto.ts`:

```ts
canonicalBytes(value: unknown): Buffer
validateTicketPayload(value: unknown): TicketPayload
ticketSigningBytes(payload: TicketPayload): Buffer
signTicket(payload: TicketPayload, privateKey: KeyObject): SignedTicket
verifyTicket(ticket: unknown, keyring: ReadonlyMap<string, string>,
  expected: TicketContext, nowUtcSeconds?: number): TicketPayload
```

`signTicket` only accepts an Ed25519 private `KeyObject`; no secret is hardcoded or loaded by default. The issuer must provision a private PKCS#8 key through its secret manager/environment integration. `verifyTicket` looks up `kid` in the caller's trusted keyring of raw32 Ed25519 public keys, encoded as canonical base64url. A public key from the ticket itself is never accepted as an issuer key. For Node SPKI import, prepend DER hex `302a300506032b6570032100` to the raw public key. Key rotation requires distributing trusted public key IDs and a deliberate retirement policy.

Verification checks schema and signature, then requires `issuedAt <= now < expiresAt` with no automatic clock skew allowance. The caller supplies a trustworthy UTC clock and must handle clock synchronization. It additionally compares expected `matchId`, `playerId`, `peerPlayerId`, decimal `seed` and `rulesVersion`. If `expected.sessionPubKey` is supplied, it must match too. Never derive the expected context merely by copying the untrusted ticket; obtain it from the authenticated matchmaking/handshake context.

`sessionPubKey` being signed only binds an allowed key to this ticket. A separate handshake must prove possession of its corresponding ephemeral private key. Challenge signing, authenticated input records, sequence numbers and final transcript hashes remain to be specified and implemented.

## Public interoperability vector

`test-vectors/p2p-ticket-v1.json` includes the unsigned object, complete canonical UTF-8/hex, domain prefix, complete signing bytes, SHA-256, detached signature, raw/SPKI public key and a **published RFC 8032 test seed** encoded in PKCS#8. This fixture is intentionally public and must never be installed as a production default.

- Raw issuer public key hex: `d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a`
- Full signing message length: **468 bytes**
- Signing-message SHA-256: `930436609dc974da76e23bb7e7d5cf46d0b2b4724cce994c8165d977d68f2155`
- Signature, base64url: `gqT9nfJL4m4ZNS1xN78NlCoCgf0x0NXx2-dEPSoLoLem8EvXIUtFTudtXIvZCEGK-EJZUIYSH_7leDeg2k06Bg`

For libsodium, decode the fixture's `signatureBase64url`, `publicKeyRawBase64url` and `signingBytesHex`, then call `crypto_sign_verify_detached(signature, signingBytes, signingBytesLength, publicKey)`. It must return success. Regenerate canonical bytes from the fixture's unsigned fields and compare **every byte** before treating a native serializer as compatible. The TypeScript tests also modify payloads, key IDs, ordering, time boundaries and context, and reject overflow/ambiguous encodings.

## Security and release boundaries

A valid signature proves that the trusted issuer signed the fields. It does not prove inventory was reserved, item effects were applied once, the peer followed game rules, a transcript is complete or a reported result is legitimate. Encryption alone also does not prevent cheating by a participating player.

Before P2P combat items or rewards can ship, agree and implement transactional ticket issuance/inventory reservation; authenticated peer-key proof; ordered input/item-use records bound to match/ticket/player; replay and duplicate-use rejection; canonical result/transcript hashing; authoritative replay validation with the same rules version; atomic final consumption/reward settlement; timeout/cancellation/refund policy; and crash/retry recovery. A copied signed ticket can be replayed until those stateful checks exist. No public ticket endpoint, replay validator or economic mutation is added by these crypto helpers.
