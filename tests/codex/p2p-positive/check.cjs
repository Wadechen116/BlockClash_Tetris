'use strict';
// Windows: run check.cmd after build.cmd and npm --prefix backend run build.
const assert = require('node:assert/strict');
const { spawn, execFileSync, spawnSync } = require('node:child_process');
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const t = require('../../../backend/dist/p2p/transcript');
const { signTicket } = require('../../../backend/dist/p2p/crypto');
const { itemRules } = require('../../../backend/dist/item-rules');
const { CURRENCY_POLICY } = require('../../../backend/dist/currency-policy');
assert(!process.env.DATABASE_URL && !process.env.TEST_DATABASE_URL, 'Unset database URLs before this database-free check.');
assert.notEqual(process.env.NODE_ENV, 'production');
const root = path.resolve(__dirname, '../../..');
const out = path.join(root, 'build-codex-positive');
const executable = process.argv[2] || path.join(out, 'bc-positive-replay.exe');
const enrollment = process.argv.includes('--enrollment');
const hostId = '11111111-1111-4111-8111-111111111111', guestId = '22222222-2222-4222-8222-222222222222';
const ids = [hostId, guestId];
const key = hex => crypto.createPrivateKey({ key: Buffer.concat([Buffer.from('302e020100300506032b657004220420', 'hex'), Buffer.from(hex, 'hex')]), format: 'der', type: 'pkcs8' });
const raw = key => crypto.createPublicKey(key).export({ format: 'der', type: 'spki' }).subarray(-32).toString('base64url');
const exported = JSON.parse(execFileSync(executable, ['export'], { encoding: 'utf8', timeout: 30000 }));
assert.equal(exported.finalFrame, 5586); assert.equal(exported.winner, 0);
const issuer = key('9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60');
const sessions = [key('11'.repeat(32)), key('22'.repeat(32))];
const now = Math.floor(Date.now() / 1000), matchId = 'p2p-v3-positive-0001', kid = 'test-rfc8032-1';
const items = [{ slot: 0, sku: 'item_slow', uses: 2 }, { slot: 1, sku: 'item_haste', uses: 2 }, { slot: 2, sku: 'item_obscure', uses: 1 }];
const tickets = ids.map((playerId, slot) => signTicket({ v: 1, kid, ticketId: `positive-v3-ticket-${slot}`, matchId, seed: '4242',
  playerId, peerPlayerId: ids[1 - slot], items, rulesVersion: 'bc-rules-1', sessionPubKey: raw(sessions[slot]), issuedAt: now, expiresAt: now + 900 }, issuer));
const log = t.parseInputLog(exported.inputLog, exported.finalFrame);
const summary = t.parseSummary({ v: 1, matchId, ticketIds: tickets.map(t => t.ticketId), finalFrame: exported.finalFrame,
  inputLogHash: log.hash, finalStateHash: exported.finalStateHash, winnerId: hostId, rulesVersion: 'bc-rules-1' });
const artifact = { warning: 'PUBLIC TEST KEYS; loopback SQL model only. Not a production receipt.', issuer: { kid, publicKey: raw(issuer) }, entry: {
  registration: { matchId, p2pCode: 'V3TEST01', seed: '4242', rulesVersion: 'bc-rules-1', players: ids.map((playerId, i) => ({ playerId, sessionPubKey: raw(sessions[i]) })) },
  rules: itemRules(), summary, summaryHash: t.summaryHash(summary), inputLogHash: log.hash, inputLog: log.rows, tickets,
  signatures: ids.map((player_id, i) => ({ player_id, session_sig: crypto.sign(null, t.resultSigningBytes(summary), sessions[i]).toString('base64url') })), expiresAt: now + 1800 } };
const artifactPath = path.join(out, 'signed-v3.json');
fs.writeFileSync(artifactPath, JSON.stringify(artifact));
const nativeVerify = value => {
  const file = path.join(out, 'claimed-v3.json'); fs.writeFileSync(file, JSON.stringify(value));
  return spawnSync(executable, ['verify', file], { encoding: 'utf8', timeout: 30000 });
};
let verified = nativeVerify(artifact);
assert.equal(verified.status, 0, verified.stdout + verified.stderr);
const initial = JSON.parse(verified.stdout); assert.equal(initial.kind, 0);
for (const change of [a => { a.entry.inputLog[0][1] ^= 1; }, a => { a.entry.signatures[0].session_sig = 'A'.repeat(86); }, a => { a.issuer.publicKey = raw(sessions[0]); }]) {
  const bad = structuredClone(artifact); change(bad);
  const result = nativeVerify(bad); assert.equal(result.status, 6, result.stderr);
  assert.notEqual(JSON.parse(result.stdout).kind, 0);
}
console.log('PASS: V3 5586-frame replay, tickets, both signatures; tampered log/signature/issuer rejected.');

const port = 17833, base = `http://127.0.0.1:${port}`;
let hostLog = '';
const host = spawn(process.execPath, [path.join(root, 'tests/codex/ab-smoke/host.cjs')], { cwd: root,
  env: { ...process.env, BC_AB_SMOKE_PORT: String(port), BC_AB_SMOKE_TTL_SECONDS: '60',
    BC_AB_REPLAY_ARTIFACT: enrollment ? '' : artifactPath, BC_AB_P2P_ENROLLMENT: enrollment ? '1' : '' }, stdio: ['ignore', 'pipe', 'pipe'] });
host.stdout.on('data', data => { hostLog += data; }); host.stderr.on('data', data => { hostLog += data; });
async function call(route, body, expected = 200, bearer = 'ab-smoke-worker-key-not-for-production-20261202') {
  const response = await fetch(base + route, { method: body === undefined ? 'GET' : 'POST', redirect: 'error',
    headers: { authorization: `Bearer ${bearer}`, 'content-type': 'application/json' },
    body: body === undefined ? undefined : JSON.stringify(body), signal: AbortSignal.timeout(10000) });
  const value = await response.json(); assert.equal(response.status, expected, JSON.stringify(value)); return value;
}
(async () => {
  try {
    await new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(Error(`Fixture readiness timeout: ${hostLog}`)), 10000);
      host.once('error', e => { clearTimeout(timer); reject(e); });
      host.once('exit', code => { clearTimeout(timer); reject(Error(`Fixture exited ${code}: ${hostLog}`)); });
      host.stdout.on('data', () => { if (hostLog.includes('ab_smoke_ready')) { clearTimeout(timer); resolve(); } });
    });
    const before = await call('/fixture/state'); assert.equal(before.database, false);
    if (enrollment) {
      const registered = await call('/internal/v1/p2p/matches/register', artifact.entry.registration);
      assert.equal(registered.state, 'registered');
      assert.deepEqual(await call('/internal/v1/p2p/matches/register', artifact.entry.registration), registered);
      await call('/v1/p2p/tickets', {}, 401, 'c'.repeat(64));
      const issued = [];
      for (let i = 0; i < 2; ++i) {
        const request = { p2pCode: 'V3TEST01', sessionPubKey: raw(sessions[i]), items, requestId: crypto.randomUUID() };
        const response = await call('/v1/p2p/tickets', request, 200, (i ? 'b' : 'a').repeat(64));
        assert.deepEqual(await call('/v1/p2p/tickets', request, 200, (i ? 'b' : 'a').repeat(64)), response);
        issued.push(response.ticket);
      }
      artifact.entry.tickets = issued;
      artifact.entry.summary.ticketIds = issued.map(ticket => ticket.ticketId);
      artifact.entry.summaryHash = t.summaryHash(artifact.entry.summary);
      artifact.entry.signatures = ids.map((player_id, i) => ({ player_id,
        session_sig: crypto.sign(null, t.resultSigningBytes(artifact.entry.summary), sessions[i]).toString('base64url') }));
      const body = i => ({ summary: artifact.entry.summary, inputLog: log.rows, sessionSig: artifact.entry.signatures[i].session_sig });
      await call('/v1/p2p/settle', { ...body(0), sessionSig: 'A'.repeat(86) }, 403, 'a'.repeat(64));
      for (let i = 0; i < 2; ++i) {
        const submitted = await call('/v1/p2p/settle', body(i), 200, (i ? 'b' : 'a').repeat(64));
        assert.equal(submitted.state, i ? 'pending_verification' : 'pending_peer');
      }
      console.log('PASS: real register, AuthService/PlayerGuard, ticket signing+idempotent reservation, both signed result submissions; invalid token/signature refused.');
    }
    const workerId = crypto.randomUUID();
    const response = await call('/internal/v1/p2p/verifications/claim', { workerId, requestId: crypto.randomUUID() });
    assert.equal(response.matches.length, 1);
    const claim = response.matches[0];
    assert.equal(claim.summary.finalStateHash, exported.finalStateHash);
    verified = nativeVerify({ issuer: artifact.issuer, entry: claim });
    assert.equal(verified.status, 0, verified.stdout + verified.stderr);
    const decision = JSON.parse(verified.stdout);
    const verdict = { ...decision.verdict, workerId, claimToken: claim.claimToken };
    const settled = await call('/internal/v1/p2p/verified', verdict);
    assert.equal(settled.state, 'settled');
    const snapshot = await call('/fixture/state');
    assert.deepEqual(await call('/internal/v1/p2p/verified', verdict), settled);
    const replayed = await call('/fixture/state');
    for (const field of ['accounts', 'inventory', 'ledger', 'inventoryEvents', 'reservations', 'settlements'])
      assert.deepEqual(replayed.lease[field], snapshot.lease[field], `duplicate ${field}`);
    assert.equal(snapshot.lease.settlements, 1);
    assert.deepEqual(snapshot.lease.accounts.map(a => a.coins), [500 + CURRENCY_POLICY.matchRewards.win, 500 + CURRENCY_POLICY.matchRewards.other]);
    const expectedUsed = [[0, 2, 1], [1, 0, 0]];
    for (const [p, playerId] of ids.entries()) for (const [slot, item] of items.entries()) {
      const reservation = snapshot.lease.reservations.find(r => r.player_id === playerId && r.slot === slot);
      assert.equal(reservation.consumed, expectedUsed[p][slot]);
      assert.equal(snapshot.lease.inventory.find(i => i.player_id === playerId && i.sku === item.sku).qty, (enrollment ? 100 : item.uses) - expectedUsed[p][slot]);
    }
    await call('/internal/v1/p2p/verified', { ...verdict, claimToken: 'A'.repeat(43) }, 409);
    fs.writeFileSync(path.join(out, enrollment ? 'enrollment-result.json' : 'positive-result.json'), JSON.stringify({ testOnly: true, database: false, enrollment, frames: 5586,
      finalStateHash: exported.finalStateHash, verdict: decision.verdict, settlement: settled, exactReplayNoDuplicate: true }, null, 2));
    console.log('PASS: real Nest HTTP claim -> production C++ verifier -> fenced verified -> settlement; 4 item uses, unused refunds, rewards once, exact replay, wrong token rejected. Storage: SQL model, not PostgreSQL.');
  } finally { host.kill(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
