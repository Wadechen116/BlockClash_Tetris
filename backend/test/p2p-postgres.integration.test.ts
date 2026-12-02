import 'reflect-metadata';
import { after, before, describe, test } from 'node:test';
import assert from 'node:assert/strict';
import { generateKeyPairSync, randomUUID, sign } from 'node:crypto';
import { readFile, readdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { Pool } from 'pg';
import { AuthService } from '../src/auth.service';
import { Database } from '../src/database';
import { EconomyService } from '../src/economy.service';
import { P2pService } from '../src/p2p/p2p.service';
import { parseInputLog, parseSummary, resultSigningBytes, summaryHash } from '../src/p2p/transcript';

const connectionString = process.env.TEST_DATABASE_URL;
describe('P2P PostgreSQL reservations and two-peer verification pipeline (requires TEST_DATABASE_URL)', { skip: !connectionString }, () => {
  const schema = `p2p_test_${randomUUID().replaceAll('-', '')}`;
  const issuer = generateKeyPairSync('ed25519');
  const previousPem = process.env.P2P_TICKET_PRIVATE_KEY_PEM, previousKid = process.env.P2P_TICKET_KEY_ID;
  let pool: Pool, database: Database, economy: EconomyService, auth: AuthService, p2p: P2pService;
  before(async () => {
    pool = new Pool({ connectionString });
    await pool.query(`CREATE SCHEMA ${schema}`);
    const client = await pool.connect();
    try {
      await client.query(`SET search_path TO ${schema}`);
      const files = (await readdir(resolve(__dirname, '../migrations'))).filter((file) => /^\d+_.+\.sql$/.test(file)).sort();
      for (const file of files) {
        await client.query('BEGIN');
        try {
          await client.query(await readFile(resolve(__dirname, '../migrations', file), 'utf8'));
          await client.query('INSERT INTO schema_migrations(version) VALUES($1)', [Number(file.slice(0, 3))]);
          await client.query('COMMIT');
        } catch (error) {
          await client.query('ROLLBACK');
          throw error;
        }
      }
    } finally { client.release(); }
    const url = new URL(connectionString!); url.searchParams.set('options', `-c search_path=${schema}`);
    const oldUrl = process.env.DATABASE_URL; process.env.DATABASE_URL = url.toString();
    try { database = new Database(); } finally {
      if (oldUrl === undefined) delete process.env.DATABASE_URL; else process.env.DATABASE_URL = oldUrl;
    }
    await database.onModuleInit();
    economy = new EconomyService(database); auth = new AuthService(database, economy); p2p = new P2pService(database, economy);
    process.env.P2P_TICKET_PRIVATE_KEY_PEM = issuer.privateKey.export({ type: 'pkcs8', format: 'pem' }).toString();
    process.env.P2P_TICKET_KEY_ID = 'integration-test-issuer';
  });
  after(async () => {
    if (previousPem === undefined) delete process.env.P2P_TICKET_PRIVATE_KEY_PEM; else process.env.P2P_TICKET_PRIVATE_KEY_PEM = previousPem;
    if (previousKid === undefined) delete process.env.P2P_TICKET_KEY_ID; else process.env.P2P_TICKET_KEY_ID = previousKid;
    if (p2p) p2p.onModuleDestroy();
    if (database) await database.onModuleDestroy();
    if (pool) { await pool.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`); await pool.end(); }
  });

  async function fixture() {
    const host = await auth.createGuest('P2P Host'), guest = await auth.createGuest('P2P Guest');
    const hostKey = generateKeyPairSync('ed25519'), guestKey = generateKeyPairSync('ed25519');
    const raw = (key: typeof hostKey) => key.publicKey.export({ type: 'spki', format: 'der' }).subarray(-32).toString('base64url');
    const matchId = `p2p-${randomUUID()}`, p2pCode = randomUUID().replaceAll('-', '').slice(0, 10).toUpperCase();
    const registration = { matchId, p2pCode, seed: '18446744073709551615', rulesVersion: 'bc-rules-1',
      players: [{ playerId: host.playerId, sessionPubKey: raw(hostKey) }, { playerId: guest.playerId, sessionPubKey: raw(guestKey) }] };
    await p2p.register(registration);
    await economy.purchase(host.playerId, { sku: 'item_haste', qty: 2, purchaseId: 'p2p-host-buy' });
    await economy.purchase(guest.playerId, { sku: 'item_slow', qty: 1, purchaseId: 'p2p-guest-buy' });
    const hostRequest = { p2pCode, sessionPubKey: raw(hostKey), items: [{ slot: 0, sku: 'item_haste', uses: 2 }], requestId: `ticket-${randomUUID()}` };
    const guestRequest = { p2pCode, sessionPubKey: raw(guestKey), items: [{ slot: 1, sku: 'item_slow', uses: 1 }], requestId: `ticket-${randomUUID()}` };
    return { host, guest, hostKey, guestKey, matchId, registration, hostRequest, guestRequest };
  }

  test('registration/ticket are immutable, exact retries reserve once and consume no coins', async () => {
    const f = await fixture();
    assert.equal((await p2p.register(f.registration) as any).state, 'registered');
    await assert.rejects(p2p.register({ ...f.registration, seed: '1' }), (error: any) => error.code === 'idempotency_conflict');
    const issued = await Promise.all([p2p.issueTicket(f.host.playerId, f.hostRequest), p2p.issueTicket(f.host.playerId, f.hostRequest)]);
    assert.deepEqual(issued[0], issued[1]);
    assert.equal((await economy.profile(f.host.playerId)).coins, 430);
    assert.equal((await economy.profile(f.host.playerId)).inventory.some((item) => item.sku === 'item_haste'), false);
    assert.equal((await database.query('SELECT count(*)::int AS n FROM p2p_reservations WHERE match_id=$1', [f.matchId])).rows[0]!.n, 1);
    await assert.rejects(p2p.issueTicket(f.host.playerId, { ...f.hostRequest, items: [] }), (error: any) => error.code === 'idempotency_conflict');
    await assert.rejects(p2p.issueTicket(f.guest.playerId, { ...f.guestRequest, sessionPubKey: f.hostRequest.sessionPubKey }), (error: any) => error.code === 'session_key_mismatch');
  });

  test('missing signer configuration fails closed without reserving inventory', async () => {
    const f = await fixture(), key = process.env.P2P_TICKET_PRIVATE_KEY_PEM;
    delete process.env.P2P_TICKET_PRIVATE_KEY_PEM;
    try { await assert.rejects(p2p.issueTicket(f.host.playerId, f.hostRequest), (error: any) => error.code === 'p2p_unavailable'); }
    finally { process.env.P2P_TICKET_PRIVATE_KEY_PEM = key; }
    assert.equal((await economy.profile(f.host.playerId)).inventory.find((item) => item.sku === 'item_haste')!.qty, 2);
  });

  test('two matching peer signatures await independent verdict; accepted verdict refunds unused and credits once', async () => {
    const f = await fixture();
    const hostTicket: any = await p2p.issueTicket(f.host.playerId, f.hostRequest);
    const guestTicket: any = await p2p.issueTicket(f.guest.playerId, f.guestRequest);
    const inputLog = [[0, 0, 0, [{ player: 0, slot: 0, target: 1 }]], [1, 0, 0]];
    const log = parseInputLog(inputLog, 2);
    const summary = parseSummary({ v: 1, matchId: f.matchId, ticketIds: [hostTicket.ticket.ticketId, guestTicket.ticket.ticketId], finalFrame: 2,
      inputLogHash: log.hash, finalStateHash: 'a'.repeat(64), winnerId: f.host.playerId, rulesVersion: 'bc-rules-1' });
    const submit = (key: typeof f.hostKey) => ({ summary, inputLog, sessionSig: sign(null, resultSigningBytes(summary), key.privateKey).toString('base64url') });
    assert.equal((await p2p.submit(f.host.playerId, submit(f.hostKey)) as any).state, 'pending_peer');
    const verification = { matchId: f.matchId, summaryHash: summaryHash(summary), inputLogHash: log.hash, winnerId: f.host.playerId,
      consumed: [{ playerId: f.host.playerId, sku: 'item_haste', uses: 1 }] };
    await assert.rejects(p2p.verified(verification), (error: any) => error.code === 'verdict_mismatch');
    await assert.rejects(p2p.submit(f.guest.playerId, submit(f.hostKey)), (error: any) => error.code === 'invalid_signature');
    assert.equal((await p2p.submit(f.guest.playerId, submit(f.guestKey)) as any).state, 'pending_verification');
    assert.equal((await economy.profile(f.host.playerId)).coins, 430);
    await assert.rejects(p2p.verified({ ...verification, consumed: [] }), (error: any) => error.code === 'consumption_mismatch');
    const replies = await Promise.all([p2p.verified(verification), p2p.verified(verification)]);
    assert.deepEqual(replies[0], replies[1]);
    assert.equal((await economy.profile(f.host.playerId)).coins, 455);
    assert.equal((await economy.profile(f.guest.playerId)).coins, 470);
    assert.equal((await economy.profile(f.host.playerId)).inventory.find((item) => item.sku === 'item_haste')!.qty, 1);
    assert.equal((await economy.profile(f.guest.playerId)).inventory.find((item) => item.sku === 'item_slow')!.qty, 1);
    await assert.rejects(p2p.verified({ ...verification, winnerId: f.guest.playerId }), (error: any) => error.code === 'idempotency_conflict');
    await assert.rejects(economy.settleMatch(f.matchId, [{ playerId: f.host.playerId, won: true }, { playerId: f.guest.playerId, won: false }]));
  });

  test('expired/rejected matches refund reservations once without rewards', async () => {
    const f = await fixture();
    await p2p.issueTicket(f.host.playerId, f.hostRequest);
    await database.query("UPDATE p2p_matches SET expires_at=now()-interval '1 second' WHERE match_id=$1", [f.matchId]);
    await p2p.sweepExpired(); await p2p.sweepExpired();
    assert.equal((await p2p.state(f.host.playerId, f.matchId) as any).state, 'expired');
    assert.equal((await economy.profile(f.host.playerId)).coins, 430);
    assert.equal((await economy.profile(f.host.playerId)).inventory.find((item) => item.sku === 'item_haste')!.qty, 2);
    const other = await fixture();
    await p2p.issueTicket(other.host.playerId, other.hostRequest);
    const one = await p2p.reject({ matchId: other.matchId, reason: 'invalid_replay' });
    assert.deepEqual(await p2p.reject({ matchId: other.matchId, reason: 'invalid_replay' }), one);
    assert.equal((await economy.profile(other.host.playerId)).inventory.find((item) => item.sku === 'item_haste')!.qty, 2);
    await assert.rejects(p2p.reject({ matchId: other.matchId, reason: 'other_reason' }));
  });

  test('registration cannot reuse an ordinary settled match ID', async () => {
    const f = await fixture(), taken = `ordinary-${randomUUID()}`;
    await economy.settleMatch(taken, [{ playerId: f.host.playerId, won: true }, { playerId: f.guest.playerId, won: false }]);
    await assert.rejects(p2p.register({ ...f.registration, matchId: taken, p2pCode: randomUUID().slice(0, 8).toUpperCase() }), (error: any) => error.code === 'idempotency_conflict');
  });
});
