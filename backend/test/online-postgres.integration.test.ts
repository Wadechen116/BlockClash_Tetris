import 'reflect-metadata';
import { after, before, describe, test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { readFile, readdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { Pool } from 'pg';
import { Database } from '../src/database';
import { AuthService } from '../src/auth.service';
import { EconomyService } from '../src/economy.service';
import { OnlineService } from '../src/online/online.service';
import { CURRENCY_POLICY } from '../src/currency-policy';

const connectionString = process.env.TEST_DATABASE_URL;
describe('PostgreSQL online reservation transactions (requires TEST_DATABASE_URL)', { skip: !connectionString }, () => {
  const schema = `online_${randomUUID().replaceAll('-', '')}`;
  let pool: Pool, database: Database, auth: AuthService, economy: EconomyService, online: OnlineService;
  before(async () => {
    pool = new Pool({ connectionString }); await pool.query(`CREATE SCHEMA ${schema}`);
    const sql = await pool.connect();
    try {
      await sql.query(`SET search_path TO ${schema}`);
      const directory = resolve(__dirname, '../migrations');
      for (const file of (await readdir(directory)).filter((file) => /^\d+_.*\.sql$/.test(file)).sort()) {
        await sql.query('BEGIN');
        try {
          await sql.query(await readFile(resolve(directory, file), 'utf8'));
          await sql.query('INSERT INTO schema_migrations(version) VALUES($1)', [Number(file.split('_')[0])]);
          await sql.query('COMMIT');
        } catch (error) { await sql.query('ROLLBACK'); throw error; }
      }
    } finally { sql.release(); }
    const url = new URL(connectionString!); url.searchParams.set('options', `-c search_path=${schema}`);
    const previous = process.env.DATABASE_URL; process.env.DATABASE_URL = url.toString();
    try { database = new Database(); }
    finally { if (previous === undefined) delete process.env.DATABASE_URL; else process.env.DATABASE_URL = previous; }
    await database.onModuleInit();
    economy = new EconomyService(database); auth = new AuthService(database, economy); online = new OnlineService(database);
  });
  after(async () => {
    online?.onModuleDestroy();
    if (database) await database.onModuleDestroy();
    if (pool) { await pool.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`); await pool.end(); }
  });
  async function fixture() {
    const one = await auth.createGuest('Reservation one'), two = await auth.createGuest('Reservation two');
    await economy.purchase(one.playerId, { sku: 'item_slow', qty: 3, purchaseId: randomUUID() });
    await economy.purchase(two.playerId, { sku: 'item_haste', qty: 2, purchaseId: randomUUID() });
    const input = { matchId: randomUUID(), workerId: randomUUID(), rulesVersion: 'bc-rules-1', players: [
      { playerId: one.playerId, team: 0, items: [{ slot: 0, sku: 'item_slow', uses: 2 }] },
      { playerId: two.playerId, team: 1, items: [{ slot: 0, sku: 'item_haste', uses: 1 }] },
    ] };
    const result = { matchId: input.matchId, results: input.players.map((player) => ({ playerId: player.playerId, won: player.team === 0 })),
      uses: [{ useId: randomUUID(), playerId: one.playerId, slot: 0, frame: 0, targetId: one.playerId }] };
    return { input, result, one, two };
  }

  test('concurrent exact reserve/commit retries hold and journal once and replay after deadline', async () => {
    const { input, result, one, two } = await fixture();
    const coins = (await economy.profile(one.playerId)).coins;
    const reserved = await Promise.all([online.reserve(input), online.reserve(input)]);
    assert.deepEqual(reserved[0], reserved[1]);
    assert.equal((await database.query("SELECT count(*)::int AS n FROM inventory_ledger WHERE reason='online.reserve' AND reference=$1", [input.matchId])).rows[0]!.n, 2);
    const replies = await Promise.all([online.commit(result), online.commit(result)]);
    assert.deepEqual(replies[0], replies[1]);
    assert.equal((await economy.profile(one.playerId)).coins, coins + CURRENCY_POLICY.matchRewards.win);
    assert.equal((await economy.profile(one.playerId)).inventory.find((row) => row.sku === 'item_slow')!.qty, 2);
    assert.equal((await economy.profile(two.playerId)).inventory.find((row) => row.sku === 'item_haste')!.qty, 2);
    assert.equal((await database.query("SELECT count(*)::int AS n FROM ledger WHERE reason='match_reward' AND reference=$1", [input.matchId])).rows[0]!.n, 2);
    await database.query("UPDATE online_matches SET expires_at=clock_timestamp()-interval '1 second' WHERE match_id=$1", [input.matchId]);
    assert.deepEqual(await online.commit(result), replies[0]);
    assert.deepEqual(await online.reserve(input), reserved[0]);
  });

  test('first expired commit persists refund before 409 and repeated GET/release never refunds twice', async () => {
    const { input, result, one } = await fixture(); await online.reserve(input);
    await database.query("UPDATE online_matches SET expires_at=clock_timestamp()-interval '1 second' WHERE match_id=$1", [input.matchId]);
    await assert.rejects(online.commit(result), (error: any) => error.code === 'reservation_expired');
    assert.equal((await online.reservation(input.matchId)).state, 'expired');
    assert.equal((await economy.profile(one.playerId)).inventory.find((row) => row.sku === 'item_slow')!.qty, 3);
    await online.release({ matchId: input.matchId, reason: 'shutdown' });
    assert.equal((await database.query("SELECT count(*)::int AS n FROM inventory_ledger WHERE reason='online.refund_expired' AND reference=$1", [input.matchId])).rows[0]!.n, 2);
    assert.equal((await database.query("SELECT count(*)::int AS n FROM ledger WHERE reason='match_reward' AND reference=$1", [input.matchId])).rows[0]!.n, 0);
  });

  test('late reward failure rolls back earlier refund/credit and leaves holdings available for release', async () => {
    const { input, result, one, two } = await fixture(); await online.reserve(input);
    // Test-only, journaled fault fixture: the second reward exceeds the supported balance cap.
    await database.transaction(async (sql) => {
      const before = (await sql.query('SELECT coins FROM accounts WHERE id=$1 FOR UPDATE', [two.playerId])).rows[0]!.coins;
      await sql.query('UPDATE accounts SET coins=1000000000 WHERE id=$1', [two.playerId]);
      await sql.query("INSERT INTO ledger(player_id,currency,delta,balance_after,reason,reference) VALUES($1,'coins',$2,1000000000,'test_fixture',$3)", [two.playerId, 1000000000 - Number(before), randomUUID()]);
    });
    const before = await economy.profile(one.playerId);
    await assert.rejects(online.commit(result), (error: any) => error.code === 'balance_limit');
    assert.deepEqual(await economy.profile(one.playerId), before);
    assert.equal((await online.reservation(input.matchId)).state, 'reserved');
    assert.equal((await database.query('SELECT 1 FROM online_reservations WHERE match_id=$1 AND finalized_at IS NOT NULL', [input.matchId])).rowCount, 0);
    assert.equal((await database.query("SELECT 1 FROM ledger WHERE reason='match_reward' AND reference=$1", [input.matchId])).rowCount, 0);
    await online.release({ matchId: input.matchId, reason: 'aborted' });
  });

  test('commit versus release races finalize once; legacy uppercase UUID identity cannot be reserved', async () => {
    const first = await fixture(); await online.reserve(first.input);
    const outcomes = await Promise.allSettled([online.commit(first.result), online.release({ matchId: first.input.matchId, reason: 'aborted' })]);
    assert.equal(outcomes.filter((row) => row.status === 'fulfilled').length, 1);
    const state = (await online.reservation(first.input.matchId)).state;
    assert.ok(state === 'settled' || state === 'released');
    assert.equal((await database.query('SELECT 1 FROM online_reservations WHERE match_id=$1 AND finalized_at IS NULL', [first.input.matchId])).rowCount, 0);
    const other = await fixture();
    await economy.settleMatch(other.input.matchId.toUpperCase(), other.result.results);
    await assert.rejects(online.reserve(other.input), (error: any) => error.code === 'idempotency_conflict');
    assert.equal((await database.query('SELECT 1 FROM online_matches WHERE match_id=$1', [other.input.matchId])).rowCount, 0);
  });
});
