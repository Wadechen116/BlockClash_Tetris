// HTTP contract smoke against the explicitly marked loopback SQL-MODEL fixture only.
// No database/process installation or host startup. No positive P2P replay/reward claim.
'use strict';

const { randomUUID } = require('node:crypto');
const { isDeepStrictEqual } = require('node:util');

const PUBLIC_TEST_KEY = 'ab-smoke-worker-key-not-for-production-20261202';
const key = process.env.BC_AB_SMOKE_INTERNAL_KEY || PUBLIC_TEST_KEY;
const port = Number(process.env.BC_AB_SMOKE_PORT || 17832);
const hostPlayer = '11111111-1111-4111-8111-111111111111';
const guestPlayer = '22222222-2222-4222-8222-222222222222';
const p2pMatch = 'p2p-wire-smoke-0001';
let httpRequests = 0;
let passed = 0;

function ensure(condition, label) { if (!condition) throw new Error(label); }
function same(actual, expected, label) { ensure(isDeepStrictEqual(actual, expected), label); }
function pass(check) { ++passed; console.log(JSON.stringify({ status: 'PASS', check })); }

async function request(method, path, body, { status = 200, authenticated = true, code } = {}) {
  const headers = { accept: 'application/json' };
  if (authenticated) headers.authorization = `Bearer ${key}`;
  if (body !== undefined) headers['content-type'] = 'application/json';
  ++httpRequests;
  const response = await fetch(`http://127.0.0.1:${port}${path}`, {
    method, headers, body: body === undefined ? undefined : JSON.stringify(body),
    signal: AbortSignal.timeout(10000), redirect: 'error',
  });
  // Claim responses have a deliberately larger bound than shop/ordinary WS responses.
  const reader = response.body?.getReader();
  const chunks = [];
  let bytes = 0;
  if (reader) {
    while (true) {
      const result = await reader.read();
      if (result.done) break;
      bytes += result.value.byteLength;
      if (bytes > 3 * 1024 * 1024) {
        await reader.cancel();
        throw new Error(`Response exceeds smoke receive bound: ${method} ${path}`);
      }
      chunks.push(Buffer.from(result.value));
    }
  }
  let value;
  try { value = JSON.parse(Buffer.concat(chunks).toString('utf8')); }
  catch { throw new Error(`Expected JSON response: ${method} ${path}`); }
  // Keep failures concise: never print complete bodies, Authorization or claim tokens.
  ensure(response.status === status, `Unexpected HTTP status ${response.status}, expected ${status}: ${method} ${path}`);
  if (code) ensure(value?.error?.code === code, `Unexpected error contract: ${method} ${path}`);
  return value;
}

async function onlineChecks() {
  const workerId = randomUUID();
  const matchId = randomUUID();
  const reserve = { matchId, workerId, rulesVersion: 'bc-rules-1', players: [
    { playerId: hostPlayer, team: 0, items: [{ slot: 1, sku: 'item_haste', uses: 2 }, { slot: 0, sku: 'item_slow', uses: 2 }] },
    { playerId: guestPlayer, team: 1, items: [] },
  ] };
  const first = await request('POST', '/internal/v1/matches/reserve', reserve);
  ensure(first.matchId === matchId && first.state === 'reserved', 'A reserve receipt');
  ensure(Number.isSafeInteger(first.expiresAt) && first.expiresAt > 0, 'A reserve deadline');
  ensure(first.rules?.rulesVersion === 'bc-rules-1', 'A immutable rules version');
  same(first.players, [
    { playerId: hostPlayer, team: 0, items: [{ slot: 0, sku: 'item_slow', uses: 2 }, { slot: 1, sku: 'item_haste', uses: 2 }] },
    { playerId: guestPlayer, team: 1, items: [] },
  ], 'A normalized team/loadout receipt');
  same(await request('POST', '/internal/v1/matches/reserve', reserve), first, 'A reserve exact replay');
  pass('A reserve and immutable replay');

  const commit = { matchId, results: [{ playerId: hostPlayer, won: true }, { playerId: guestPlayer, won: false }], uses: [
    { useId: randomUUID(), playerId: hostPlayer, slot: 0, frame: 120, targetId: hostPlayer }, // slow is self.
    { useId: randomUUID(), playerId: hostPlayer, slot: 1, frame: 240, targetId: guestPlayer }, // haste targets enemy.
  ] };
  const settled = await request('POST', '/internal/v1/matches/commit', commit);
  ensure(settled.matchId === matchId && settled.state === 'settled', 'A commit state');
  same(settled.results, [{ playerId: hostPlayer, coins: 25, mmrDelta: 0 }, { playerId: guestPlayer, coins: 10, mmrDelta: 0 }], 'A fixed virtual-coin reward receipt');
  same(await request('POST', '/internal/v1/matches/commit', commit), settled, 'A commit exact replay');
  const reconciled = await request('GET', `/internal/v1/matches/${matchId}/reservation`);
  ensure(reconciled.state === 'settled', 'A settled reconciliation state');
  same(reconciled.terminal, settled, 'A settled reconciliation receipt');
  pass('A valid item targets, commit, replay and reconciliation');

  const releaseId = randomUUID();
  await request('POST', '/internal/v1/matches/reserve', { matchId: releaseId, workerId, rulesVersion: 'bc-rules-1', players: [
    { playerId: hostPlayer, team: 0, items: [] },
    { playerId: guestPlayer, team: 1, items: [{ slot: 2, sku: 'item_obscure', uses: 3 }] },
  ] });
  const release = { matchId: releaseId, reason: 'aborted' };
  const released = await request('POST', '/internal/v1/matches/release', release);
  same(released, { matchId: releaseId, state: 'released', reason: 'aborted' }, 'A release receipt');
  same(await request('POST', '/internal/v1/matches/release', release), released, 'A release exact replay');
  const releaseState = await request('GET', `/internal/v1/matches/${releaseId}/reservation`);
  ensure(releaseState.state === 'released', 'A released reconciliation state');
  same(releaseState.terminal, released, 'A released reconciliation receipt');
  pass('A separate reservation release and replay');
}

async function leaseChecks() {
  const workerId = randomUUID(), requestId = randomUUID();
  const claimRequest = { workerId, requestId };
  const claimed = await request('POST', '/internal/v1/p2p/verifications/claim', claimRequest);
  ensure(Array.isArray(claimed.matches) && claimed.matches.length === 1, 'B synthetic pending fixture must provide one claim');
  const entry = claimed.matches[0];
  ensure(entry.registration?.matchId === p2pMatch && entry.workerId === workerId && entry.requestId === requestId, 'B claim identity binding');
  ensure(typeof entry.claimToken === 'string' && /^[A-Za-z0-9_-]{43}$/.test(entry.claimToken), 'B claim token encoding');
  const tokenBytes = Buffer.from(entry.claimToken, 'base64url');
  ensure(tokenBytes.length === 32 && tokenBytes.toString('base64url') === entry.claimToken, 'B canonical token bytes');
  ensure(Number.isSafeInteger(entry.leaseUntil) && Number.isSafeInteger(entry.attempt) && entry.attempt > 0, 'B lease deadline/attempt shape');
  same(await request('POST', '/internal/v1/p2p/verifications/claim', claimRequest), claimed, 'B claim exact replay');
  pass('B synthetic claim and uncertain-request replay');

  const owner = { matchId: p2pMatch, workerId, claimToken: entry.claimToken };
  const renewed = await request('POST', '/internal/v1/p2p/verifications/renew', owner);
  ensure(renewed.matchId === p2pMatch && Number.isSafeInteger(renewed.leaseUntil)
    && renewed.leaseUntil >= entry.leaseUntil, 'B renewal is monotonic');
  // Claim-request replay remains its immutable original receipt, even after a renewal.
  same(await request('POST', '/internal/v1/p2p/verifications/claim', claimRequest), claimed, 'B claim replay after renewal');
  pass('B lease renewal and immutable original claim receipt');

  const relinquish = { ...owner, reason: 'transient_failure' };
  const released = await request('POST', '/internal/v1/p2p/verifications/relinquish', relinquish);
  ensure(released.matchId === p2pMatch && released.state === 'pending_verification'
    && Number.isSafeInteger(released.nextAttemptAt) && typeof released.quarantined === 'boolean', 'B relinquishment/backoff contract');
  same(await request('POST', '/internal/v1/p2p/verifications/relinquish', relinquish), released, 'B relinquishment exact replay');
  await request('POST', '/internal/v1/p2p/verifications/renew', owner, { status: 409, code: 'claim_expired' });
  pass('B relinquishment, immutable retry and old-owner fencing');
  // Deliberately no fragile sub-second backoff timing assertion and no /verified or /reject:
  // this synthetic transcript is not a known legal replay and cannot justify positive rewards.
}

async function main() {
  ensure(process.env.NODE_ENV !== 'production', 'Smoke runner is forbidden in production mode');
  ensure(Number.isInteger(port) && port >= 1024 && port <= 65535, 'Invalid loopback fixture port');
  ensure(/^[\x21-\x7e]{32,512}$/.test(key), 'Invalid fixture test-key format');
  const marker = await request('GET', '/fixture/state');
  ensure(marker?.testOnly === true && marker?.storage === 'in-memory-sql-model' && marker?.database === false,
    'Target is not the explicit database-free A/B fixture; refusing mutations');
  pass('Explicit fixture identity verified before mutations');

  await request('POST', '/internal/v1/p2p/verifications/claim', { workerId: randomUUID(), requestId: randomUUID() },
    { status: 401, authenticated: false, code: 'internal_unauthorized' });
  await request('POST', '/internal/v1/p2p/verifications/claim', { workerId: 'not-a-uuid', requestId: randomUUID() },
    { status: 400, code: 'invalid_request' });
  await request('POST', '/internal/v1/matches/reserve', { unexpected: true }, { status: 400, code: 'invalid_request' });
  pass('Internal authentication and strict input errors');

  await onlineChecks();
  await leaseChecks();
  console.log(JSON.stringify({ status: 'PASS', suite: 'A/B HTTP fixture smoke', checks: passed, httpRequests,
    storage: 'in-memory-sql-model', database: false, positiveP2pReplayVerified: false }));
}
main().catch((error) => {
  // Assertions deliberately use fixed labels instead of serializing expected/actual objects.
  console.error(JSON.stringify({ status: 'FAIL', suite: 'A/B HTTP fixture smoke',
    check: error instanceof Error ? error.message : 'Unknown smoke failure', httpRequests }));
  process.exitCode = 1;
});
