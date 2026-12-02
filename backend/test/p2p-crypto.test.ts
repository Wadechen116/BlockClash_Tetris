import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createHash, createPrivateKey, generateKeyPairSync, verify } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { canonicalBytes, signTicket, ticketSigningBytes, TicketError, TicketPayload, verifyTicket } from '../src/p2p/crypto';

const vector = JSON.parse(readFileSync(resolve(__dirname, '../test-vectors/p2p-ticket-v1.json'), 'utf8'));
// RFC 8032 published TEST key. Never provision this key in a server environment.
const privateKey = createPrivateKey({ key: Buffer.from(vector.testOnlyPrivateKeyPkcs8Hex, 'hex'), format: 'der', type: 'pkcs8' });
const payload: TicketPayload = vector.unsigned;
const keys = new Map([[payload.kid, vector.publicKeyRawBase64url]]);
const context = { matchId: payload.matchId, playerId: payload.playerId, peerPlayerId: payload.peerPlayerId,
  seed: payload.seed, rulesVersion: payload.rulesVersion, sessionPubKey: payload.sessionPubKey };
const now = payload.issuedAt + 1;
const signed = signTicket(payload, privateKey);
const fails = (fn: () => unknown, code: string) => assert.throws(fn, (error) => error instanceof TicketError && error.code === code);

test('published deterministic Ed25519 vector matches canonical bytes, domain, signature and SHA-256', () => {
  assert.equal(canonicalBytes(payload).toString('hex'), vector.canonicalUnsignedHex);
  assert.equal(canonicalBytes(payload).toString('utf8'), vector.canonicalUnsignedUtf8);
  assert.equal(ticketSigningBytes(payload).toString('hex'), vector.signingBytesHex);
  assert.equal(createHash('sha256').update(ticketSigningBytes(payload)).digest('hex'), vector.signingBytesSha256);
  assert.equal(signed.sig, vector.signatureBase64url);
  assert.deepEqual(signed, vector.signed);
  assert.deepEqual(verifyTicket(signed, keys, context, now), payload);
  // Independent Node primitive check: ordinary Ed25519 over the domain-prefixed bytes, not Ed25519ph.
  assert.equal(verify(null, Buffer.from(vector.signingBytesHex, 'hex'), {
    key: Buffer.from(vector.publicKeySpkiHex, 'hex'), format: 'der', type: 'spki',
  }, Buffer.from(vector.signatureBase64url, 'base64url')), true);
});

test('object key insertion order is irrelevant; arrays keep their order', () => {
  const reversed = Object.fromEntries(Object.entries(signed).reverse());
  assert.deepEqual(verifyTicket(reversed, keys, context, now), payload);
  assert.equal(canonicalBytes({ z: 1, a: { d: false, b: ['é', null] } }).toString(), '{"a":{"b":["é",null],"d":false},"z":1}');
  assert.notEqual(canonicalBytes([1, 2]).toString(), canonicalBytes([2, 1]).toString());
  fails(() => verifyTicket({ ...signed, items: [...signed.items].reverse() }, keys, context, now), 'invalid_signature');
});

test('payload, signature and signed kid tampering are rejected', () => {
  fails(() => verifyTicket({ ...signed, seed: '42' }, keys, context, now), 'invalid_signature');
  fails(() => verifyTicket({ ...signed, items: [{ slot: 0, sku: 'item_haste', uses: 99 }] }, keys, context, now), 'invalid_signature');
  const alternateKid = 'trusted-alias';
  fails(() => verifyTicket({ ...signed, kid: alternateKid }, new Map([...keys, [alternateKid, vector.publicKeyRawBase64url]]), context, now), 'invalid_signature');
  fails(() => verifyTicket(signed, new Map(), context, now), 'unknown_key');
  const otherPublic = generateKeyPairSync('ed25519').publicKey.export({ format: 'der', type: 'spki' }).subarray(-32).toString('base64url');
  fails(() => verifyTicket(signed, new Map([[payload.kid, otherPublic]]), context, now), 'invalid_signature');
  const corrupt = Buffer.from(signed.sig, 'base64url'); corrupt[0] = corrupt[0]! ^ 1;
  fails(() => verifyTicket({ ...signed, sig: corrupt.toString('base64url') }, keys, context, now), 'invalid_signature');
});

test('time is UTC integer seconds, strictly issuedAt <= now < expiresAt, lifetime <= 900', () => {
  assert.deepEqual(verifyTicket(signed, keys, context, signed.issuedAt), payload);
  fails(() => verifyTicket(signed, keys, context, signed.issuedAt - 1), 'not_yet_valid');
  fails(() => verifyTicket(signed, keys, context, signed.expiresAt), 'expired');
  fails(() => signTicket({ ...payload, expiresAt: payload.issuedAt + 901 }, privateKey), 'invalid_format');
  fails(() => signTicket({ ...payload, expiresAt: payload.issuedAt }, privateKey), 'invalid_format');
  fails(() => verifyTicket(signed, keys, context, now + 0.5), 'invalid_format');
});

test('match, player, peer, seed, rule version and optional negotiated session key are bound', () => {
  for (const changed of [
    { matchId: 'different-match' }, { playerId: context.peerPlayerId }, { peerPlayerId: context.playerId },
    { seed: '123' }, { rulesVersion: 'bc-rules-2' }, { sessionPubKey: Buffer.alloc(32, 1).toString('base64url') },
  ]) fails(() => verifyTicket(signed, keys, { ...context, ...changed }, now), 'context_mismatch');
});

test('schema rejects unknown fields, malformed key/signature, duplicate slots and wrong signing key type', () => {
  fails(() => verifyTicket({ ...signed, algorithm: 'HS256' }, keys, context, now), 'invalid_format');
  fails(() => verifyTicket({ ...signed, sig: signed.sig + '=' }, keys, context, now), 'invalid_format');
  fails(() => verifyTicket({ ...signed, sig: Buffer.alloc(63).toString('base64url') }, keys, context, now), 'invalid_format');
  fails(() => signTicket({ ...payload, sessionPubKey: payload.sessionPubKey + '=' }, privateKey), 'invalid_format');
  fails(() => signTicket({ ...payload, items: [{ slot: 0, sku: 'item_haste', uses: 1 }, { slot: 0, sku: 'item_slow', uses: 2 }] }, privateKey), 'invalid_format');
  fails(() => signTicket({ ...payload, items: [{ slot: 8, sku: 'item_haste', uses: 1 }] }, privateKey), 'invalid_format');
  fails(() => signTicket({ ...payload, items: [{ slot: 0, sku: 'item_haste', uses: 100 }] }, privateKey), 'invalid_format');
  fails(() => signTicket({ ...payload, playerId: payload.peerPlayerId }, privateKey), 'invalid_format');
  fails(() => signTicket(payload, generateKeyPairSync('ec', { namedCurve: 'prime256v1' }).privateKey), 'invalid_format');
  fails(() => signTicket(payload, generateKeyPairSync('ed25519').publicKey), 'invalid_format');
});

test('uint64 seeds stay strings and reject overflow, signs, whitespace and leading zeroes', () => {
  for (const seed of ['18446744073709551616', '01', '+1', '-1', ' 1', '1.0', '', '1e3', 42]) {
    fails(() => signTicket({ ...payload, seed } as TicketPayload, privateKey), 'invalid_format');
  }
  assert.equal(signTicket({ ...payload, seed: '0' }, privateKey).seed, '0');
});

test('canonicalizer rejects ambiguous/non-JSON/excessive values instead of silently changing them', () => {
  for (const value of [NaN, Infinity, 1.1, Number.MAX_SAFE_INTEGER + 1, -0, undefined, 1n, new Date(),
    { value: undefined }, { nonNfc: 'e\u0301' }, { surrogate: '\ud800' }, { '非ASCII': 1 }, [,,],
    { get computed() { return 1; } }, { large: 'x'.repeat(17000) }]) {
    fails(() => canonicalBytes(value), 'invalid_format');
  }
  const cycle: Record<string, unknown> = {}; cycle.self = cycle;
  fails(() => canonicalBytes(cycle), 'invalid_format');
});
