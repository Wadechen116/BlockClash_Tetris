import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createHash, generateKeyPairSync, sign } from 'node:crypto';
import { ApiError } from '../src/errors';
import { registration, ticketRequest, verdict } from '../src/p2p/contracts';
import { canonicalBytes, SignedTicket } from '../src/p2p/crypto';
import { consumptionFromLog, parseInputLog, parseSummary, RESULT_DOMAIN, resultSigningBytes, summaryHash, verifyResultSignature } from '../src/p2p/transcript';

const host = '11111111-1111-4111-8111-111111111111', guest = '22222222-2222-4222-8222-222222222222';
const pair = generateKeyPairSync('ed25519');
const otherPair = generateKeyPairSync('ed25519');
const raw = pair.publicKey.export({ format: 'der', type: 'spki' }).subarray(-32).toString('base64url');
const otherRaw = otherPair.publicKey.export({ format: 'der', type: 'spki' }).subarray(-32).toString('base64url');
const fail = (fn: () => unknown, code?: string) => assert.throws(fn, (error) => error instanceof ApiError && (!code || error.code === code));
const registrationInput = { matchId: 'p2p-unit-match', p2pCode: 'ABC123', seed: '18446744073709551615', rulesVersion: 'bc-rules-1', players: [{ playerId: host, sessionPubKey: raw }, { playerId: guest, sessionPubKey: otherRaw }] };

test('P2P registration requires exact two distinct registered identities and canonical session keys', () => {
  assert.deepEqual(registration(registrationInput), registrationInput);
  fail(() => registration({ ...registrationInput, players: [registrationInput.players[0], registrationInput.players[0]] }));
  fail(() => registration({ ...registrationInput, seed: '18446744073709551616' }), 'invalid_seed');
  fail(() => registration({ ...registrationInput, rulesVersion: 'future-rules' }), 'unsupported_rules');
  fail(() => registration({ ...registrationInput, p2pCode: 'abc123' }), 'invalid_code');
  fail(() => registration({ ...registrationInput, extra: true }));
});

test('loadout limits prevent unsupported/duplicate slots, bad counts and unregistered key encoding', () => {
  const request = { p2pCode: 'ABC123', sessionPubKey: raw, items: [{ slot: 0, sku: 'item_haste', uses: 2 }], requestId: 'request-0001' };
  assert.deepEqual(ticketRequest(request), request);
  fail(() => ticketRequest({ ...request, items: [...request.items, ...request.items] }), 'invalid_items');
  fail(() => ticketRequest({ ...request, items: [{ slot: 0, sku: 'ocean', uses: 1 }] }), 'unsupported_item');
  fail(() => ticketRequest({ ...request, sessionPubKey: raw + '=' }));
  for (const uses of [0, 100, 1.5, '1']) fail(() => ticketRequest({ ...request, items: [{ slot: 0, sku: 'item_haste', uses }] }));
});

test('canonical input logs preserve array order but canonicalize item object keys', () => {
  const log = parseInputLog([[0, 1, 2], [1, 0, 0, [{ target: 1, slot: 3, player: 0 }]]], 2);
  assert.equal(log.canonical.toString(), '[[0,1,2],[1,0,0,[{"player":0,"slot":3,"target":1}]]]');
  assert.equal(log.hash, createHash('sha256').update(log.canonical).digest('hex'));
  assert.equal(parseInputLog([[0, 1, 2], [1, 0, 0, [{ slot: 3, player: 0, target: 1 }]]], 2).hash, log.hash);
  assert.notEqual(parseInputLog([[0, 2, 1], [1, 0, 0, [{ slot: 3, player: 0, target: 1 }]]], 2).hash, log.hash);
  fail(() => parseInputLog([[1, 0, 0]], 1), 'invalid_log');
  fail(() => parseInputLog([[0, 256, 0]], 1));
  fail(() => parseInputLog([[0, 0, 0], [2, 0, 0]], 2), 'invalid_log');
  fail(() => parseInputLog([[0, 0, 0]], 2), 'invalid_log');
  fail(() => parseInputLog([], 0));
  fail(() => parseInputLog([[0, 0, 0, [{ player: 0, slot: 0, target: 1, clientPrice: 1 }]]], 1));
});

test('54000-frame transcript is bounded and uses a dedicated encoding beyond ticket canonicalizer size', () => {
  const rows = Array.from({ length: 54000 }, (_, frame) => [frame, 0, 0]);
  const log = parseInputLog(rows, 54000);
  assert.equal(log.rows.length, 54000);
  assert.ok(log.canonical.length > 16384 && log.canonical.length < 2 * 1024 * 1024);
  fail(() => parseInputLog(rows, 54001));
});

test('both peers must sign exactly the domain-bound result summary with their own session key', () => {
  const log = parseInputLog([[0, 0, 0]], 1);
  const summary = parseSummary({ v: 1, matchId: 'p2p-unit-match', ticketIds: ['ticket-host', 'ticket-guest'], finalFrame: 1,
    inputLogHash: log.hash, finalStateHash: 'a'.repeat(64), winnerId: host, rulesVersion: 'bc-rules-1' });
  assert.deepEqual(resultSigningBytes(summary), Buffer.concat([RESULT_DOMAIN, canonicalBytes(summary)]));
  assert.equal(summaryHash(summary), createHash('sha256').update(canonicalBytes(summary)).digest('hex'));
  const signature = sign(null, resultSigningBytes(summary), pair.privateKey).toString('base64url');
  verifyResultSignature(summary, signature, raw);
  fail(() => verifyResultSignature(summary, signature, otherRaw), 'invalid_signature');
  fail(() => verifyResultSignature({ ...summary, winnerId: guest }, signature, raw), 'invalid_signature');
  fail(() => verifyResultSignature(summary, signature + '=', raw));
  fail(() => parseSummary({ ...summary, finalStateHash: '12345678' }), 'invalid_hash');
  fail(() => parseSummary({ ...summary, coins: 999 }));
});

test('transcript item counts are per-slot bounded and aggregate by player/SKU for settlement', () => {
  const tickets = [{ playerId: host, items: [{ slot: 3, sku: 'item_slow', uses: 1 }] }, { playerId: guest, items: [] }] as unknown as [SignedTicket, SignedTicket];
  const log = parseInputLog([[0, 0, 0, [{ player: 0, slot: 3, target: 0 }]], [1, 0, 0]], 2);
  assert.deepEqual(consumptionFromLog(log, tickets), [{ playerId: host, sku: 'item_slow', uses: 1 }]);
  fail(() => consumptionFromLog(parseInputLog([[0, 0, 0, [{ player: 1, slot: 3, target: 0 }]]], 1), tickets), 'invalid_item_use');
  fail(() => consumptionFromLog(parseInputLog([[0, 0, 0, [{ player: 0, slot: 3, target: 0 }]], [1, 0, 0, [{ player: 0, slot: 3, target: 0 }]]], 2), tickets), 'invalid_item_use');
  fail(() => consumptionFromLog(parseInputLog([[0, 0, 0, [{ player: 0, slot: 3, target: 1 }]]], 1), tickets), 'invalid_item_use');
});

test('verified verdict list is canonical, bounded, unique and cannot add client-specified rewards', () => {
  const valid = { matchId: 'p2p-unit-match', summaryHash: 'a'.repeat(64), inputLogHash: 'b'.repeat(64), winnerId: null,
    consumed: [{ playerId: host, sku: 'item_slow', uses: 1 }] };
  assert.deepEqual(verdict(valid), valid);
  fail(() => verdict({ ...valid, consumed: [...valid.consumed, ...valid.consumed] }), 'invalid_consumed');
  fail(() => verdict({ ...valid, coins: 1000 }));
});
