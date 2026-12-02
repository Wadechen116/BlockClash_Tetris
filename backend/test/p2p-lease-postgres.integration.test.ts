import 'reflect-metadata';
import { after, afterEach, before, describe, test } from 'node:test';
import assert from 'node:assert/strict';
import { generateKeyPairSync, randomUUID, sign } from 'node:crypto';
import { readFile, readdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import { Pool } from 'pg';
import { AuthService } from '../src/auth.service';
import { Database } from '../src/database';
import { EconomyService } from '../src/economy.service';
import { P2pService } from '../src/p2p/p2p.service';
import { parseInputLog, parseSummary, resultSigningBytes, summaryHash } from '../src/p2p/transcript';

const connectionString = process.env.TEST_DATABASE_URL;
const code = (expected: string) => (error: any) => error.code === expected;
describe('PostgreSQL verifier lease fencing and lock races (requires TEST_DATABASE_URL)', { skip: !connectionString }, () => {
  const schema = `lease_test_${randomUUID().replaceAll('-', '')}`;
  const envNames = ['P2P_VERIFIER_LEASES_ENABLED', 'P2P_TICKET_PRIVATE_KEY_PEM', 'P2P_TICKET_KEY_ID'] as const;
  const originalEnv = Object.fromEntries(envNames.map((name) => [name, process.env[name]]));
  let pool: Pool, database: Database, economy: EconomyService, auth: AuthService, service: P2pService;
  before(async () => {
    pool = new Pool({ connectionString });
    await pool.query(`CREATE SCHEMA ${schema}`);
    const client = await pool.connect();
    try {
      await client.query(`SET search_path TO ${schema}`);
      const directory = resolve(__dirname, '../migrations');
      for (const file of (await readdir(directory)).filter((file) => /^\d+_.*\.sql$/.test(file)).sort()) {
        await client.query('BEGIN');
        try {
          await client.query(await readFile(resolve(directory, file), 'utf8'));
          await client.query('INSERT INTO schema_migrations(version) VALUES($1)', [Number(file.split('_')[0])]);
          await client.query('COMMIT');
        } catch (error) { await client.query('ROLLBACK'); throw error; }
      }
    } finally { client.release(); }
    const url = new URL(connectionString!); url.searchParams.set('options', `-c search_path=${schema}`);
    const original = process.env.DATABASE_URL; process.env.DATABASE_URL = url.toString();
    try { database = new Database(); } finally {
      if (original === undefined) delete process.env.DATABASE_URL; else process.env.DATABASE_URL = original;
    }
    await database.onModuleInit();
    economy = new EconomyService(database); auth = new AuthService(database, economy); service = new P2pService(database, economy);
    const issuer = generateKeyPairSync('ed25519');
    process.env.P2P_TICKET_PRIVATE_KEY_PEM = issuer.privateKey.export({ type: 'pkcs8', format: 'pem' }).toString();
    process.env.P2P_TICKET_KEY_ID = 'lease-integration-test'; process.env.P2P_VERIFIER_LEASES_ENABLED = 'true';
  });
  afterEach(async () => {
    if (!database) return;
    // Isolated fixture cleanup uses the actual expiration/refund path, not inventory edits.
    await database.query("UPDATE p2p_matches SET expires_at=clock_timestamp()-interval '1 hour' WHERE state IN ('registered','ready','pending_peer','pending_verification')");
    await service.sweepExpired();
  });
  after(async () => {
    for (const name of envNames) {
      if (originalEnv[name] === undefined) delete process.env[name]; else process.env[name] = originalEnv[name];
    }
    service?.onModuleDestroy();
    if (database) await database.onModuleDestroy();
    if (pool) { await pool.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`); await pool.end(); }
  });

  async function fixture() {
    const host = await auth.createGuest('Lease host'), guest = await auth.createGuest('Lease peer');
    const hostKey = generateKeyPairSync('ed25519'), guestKey = generateKeyPairSync('ed25519');
    const pub = (key: typeof hostKey) => key.publicKey.export({ type: 'spki', format: 'der' }).subarray(-32).toString('base64url');
    const matchId = `lease-${randomUUID()}`, p2pCode = randomUUID().replaceAll('-', '').slice(0, 10).toUpperCase();
    await service.register({ matchId, p2pCode, seed: '123', rulesVersion: 'bc-rules-1',
      players: [{ playerId: host.playerId, sessionPubKey: pub(hostKey) }, { playerId: guest.playerId, sessionPubKey: pub(guestKey) }] });
    await economy.purchase(host.playerId, { sku: 'item_haste', qty: 1, purchaseId: `purchase-${randomUUID()}` });
    const hostTicket: any = await service.issueTicket(host.playerId, { p2pCode, sessionPubKey: pub(hostKey), items: [{ slot: 0, sku: 'item_haste', uses: 1 }], requestId: `ticket-${randomUUID()}` });
    const guestTicket: any = await service.issueTicket(guest.playerId, { p2pCode, sessionPubKey: pub(guestKey), items: [], requestId: `ticket-${randomUUID()}` });
    const inputLog = [[0, 0, 0]];
    const log = parseInputLog(inputLog, 1);
    const summary = parseSummary({ v: 1, matchId, ticketIds: [hostTicket.ticket.ticketId, guestTicket.ticket.ticketId], finalFrame: 1,
      inputLogHash: log.hash, finalStateHash: 'a'.repeat(64), winnerId: host.playerId, rulesVersion: 'bc-rules-1' });
    for (const [playerId, key] of [[host.playerId, hostKey], [guest.playerId, guestKey]] as const) {
      await service.submit(playerId, { summary, inputLog, sessionSig: sign(null, resultSigningBytes(summary), key.privateKey).toString('base64url') });
    }
    return { matchId, host, guest, verdict: { matchId, summaryHash: summaryHash(summary), inputLogHash: log.hash, winnerId: host.playerId, consumed: [] } };
  }
  async function claim(workerId = randomUUID(), requestId = randomUUID()): Promise<any> {
    return service.claimVerification({ workerId, requestId });
  }
  function ownership(entry: any) { return { matchId: entry.registration.matchId, workerId: entry.workerId, claimToken: entry.claimToken }; }

  test('empty uncertain retry stays empty and nonempty concurrent retries bind one attempt and response', async () => {
    const empty = { workerId: randomUUID(), requestId: randomUUID() };
    assert.deepEqual(await service.claimVerification(empty), { matches: [] });
    const f = await fixture();
    assert.deepEqual(await service.claimVerification(empty), { matches: [] });
    const request = { workerId: randomUUID(), requestId: randomUUID() };
    const attempts = await Promise.allSettled(Array.from({ length: 5 }, () => service.claimVerification(request)));
    const success = attempts.find((result) => result.status === 'fulfilled') as PromiseFulfilledResult<any>;
    assert.ok(success);
    for (const result of attempts) if (result.status === 'rejected') assert.equal(result.reason.code, 'verification_busy');
    assert.deepEqual(await service.claimVerification(request), success.value);
    assert.equal(success.value.matches[0].registration.matchId, f.matchId);
    assert.equal((await database.query('SELECT attempt FROM p2p_verifier_jobs WHERE match_id=$1', [f.matchId])).rows[0]!.attempt, 1);
  });
  test('competing workers get different locked work and cannot hold two live claims each', async () => {
    await fixture(); await fixture();
    const [one, two] = await Promise.all([claim(), claim()]);
    assert.equal(one.matches.length, 1); assert.equal(two.matches.length, 1);
    assert.notEqual(one.matches[0].registration.matchId, two.matches[0].registration.matchId);
    await assert.rejects(claim(one.matches[0].workerId), code('worker_busy'));
  });
  test('expired token cannot renew/finalize or acquire different work on a replayed request', async () => {
    const f = await fixture(); const entry = (await claim()).matches[0];
    await database.query("UPDATE p2p_verifier_jobs SET lease_until=clock_timestamp()-interval '2 seconds' WHERE match_id=$1", [f.matchId]);
    await assert.rejects(service.renewVerification(ownership(entry)), code('claim_expired'));
    await assert.rejects(service.reject({ ...ownership(entry), reason: 'invalid_replay' }), code('claim_expired'));
    const replacement = (await claim()).matches[0]; assert.equal(replacement.attempt, 2);
    await assert.rejects(claim(entry.workerId, entry.requestId), code('claim_expired'));
    assert.equal((await economy.profile(f.host.playerId)).inventory.some((row) => row.sku === 'item_haste'), false); // Lease timeout alone never refunds.
  });
  test('relinquish is replay-safe after reassignment and a changed reason conflicts', async () => {
    const f = await fixture(); const entry = (await claim()).matches[0];
    const request = { ...ownership(entry), reason: 'transient_failure' };
    const response = await service.relinquishVerification(request);
    await database.query("UPDATE p2p_verifier_jobs SET next_attempt_at=clock_timestamp()-interval '1 second' WHERE match_id=$1", [f.matchId]);
    const replacement = (await claim()).matches[0];
    assert.deepEqual(await service.relinquishVerification(request), response);
    await assert.rejects(service.relinquishVerification({ ...request, reason: 'shutdown' }), code('idempotency_conflict'));
    assert.equal((await database.query('SELECT worker_id FROM p2p_verifier_jobs WHERE match_id=$1', [f.matchId])).rows[0]!.worker_id, replacement.workerId);
  });
  test('eighth operational failure quarantines without refund, later work remains claimable', async () => {
    const f = await fixture();
    for (let attempt = 1; attempt <= 8; ++attempt) {
      const entry = (await claim()).matches[0]; assert.equal(entry.attempt, attempt);
      const response: any = await service.relinquishVerification({ ...ownership(entry), reason: 'unsupported_worker' });
      assert.equal(response.quarantined, attempt === 8);
      await database.query("UPDATE p2p_verifier_jobs SET next_attempt_at=clock_timestamp()-interval '1 second' WHERE match_id=$1", [f.matchId]);
    }
    assert.deepEqual(await service.verificationLeaseStats(), { quarantined: 1 });
    assert.equal((await economy.profile(f.host.playerId)).inventory.some((row) => row.sku === 'item_haste'), false);
    const healthy = await fixture(); assert.equal((await claim()).matches[0].registration.matchId, healthy.matchId);
  });
  test('terminal verdict replays only for the winning ownership, including after lease/deadline expiry', async () => {
    const f = await fixture(); const entry = (await claim()).matches[0];
    const request = { ...f.verdict, ...ownership(entry) };
    const response = await service.verified(request);
    await database.query("UPDATE p2p_matches SET expires_at=clock_timestamp()-interval '1 hour' WHERE match_id=$1", [f.matchId]);
    assert.deepEqual(await service.verified(request), response);
    await assert.rejects(service.verified({ ...request, workerId: randomUUID() }), code('claim_expired'));
    await assert.rejects(service.verified({ ...request, winnerId: f.guest.playerId }), code('idempotency_conflict'));
    assert.equal((await economy.profile(f.host.playerId)).coins, f.host.profile.coins - 35 + 25);
    assert.equal((await database.query("SELECT count(*)::int AS n FROM ledger WHERE player_id=$1 AND reason='match_reward'", [f.host.playerId])).rows[0]!.n, 1);
    assert.equal(JSON.stringify(await service.state(f.host.playerId, f.matchId)).includes(entry.claimToken), false);
  });
  test('original deadline crossing during account lock wait commits refund but no rejection or reward', async () => {
    const f = await fixture();
    await database.query("UPDATE p2p_matches SET expires_at=clock_timestamp()+interval '1 second' WHERE match_id=$1", [f.matchId]);
    const entry = (await claim()).matches[0];
    const locker = await pool.connect();
    try {
      await locker.query(`SET search_path TO ${schema}`); await locker.query('BEGIN');
      await locker.query('SELECT id FROM accounts WHERE id=ANY($1::uuid[]) ORDER BY id FOR UPDATE', [[f.host.playerId, f.guest.playerId]]);
      const pending = service.reject({ ...ownership(entry), reason: 'invalid_replay' }).then((value) => ({ value, error: undefined }), (error) => ({ value: undefined, error }));
      await delay(1200); await locker.query('COMMIT');
      assert.equal((await pending).error?.code, 'claim_expired');
      assert.equal((await database.query('SELECT state FROM p2p_matches WHERE match_id=$1', [f.matchId])).rows[0]!.state, 'expired');
      assert.equal((await economy.profile(f.host.playerId)).inventory.find((row) => row.sku === 'item_haste')!.qty, 1);
      assert.equal((await economy.profile(f.host.playerId)).coins, 465);
    } finally { await locker.query('ROLLBACK').catch(() => undefined); locker.release(); }
  });
});
