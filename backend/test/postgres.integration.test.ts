import 'reflect-metadata';
import { after, before, describe, test } from 'node:test';
import assert from 'node:assert/strict';
import { readFile, readdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { randomUUID } from 'node:crypto';
import { Pool } from 'pg';
import { AuthService, hashToken } from '../src/auth.service';
import { Database } from '../src/database';
import { EconomyService } from '../src/economy.service';

const connectionString = process.env.TEST_DATABASE_URL;
describe('PostgreSQL economy transactions (requires TEST_DATABASE_URL)', { skip: !connectionString }, () => {
  const schema = `test_${randomUUID().replaceAll('-', '')}`;
  let pool: Pool;
  let database: Database;
  let economy: EconomyService;
  let auth: AuthService;

  before(async () => {
    pool = new Pool({ connectionString });
    await pool.query(`CREATE SCHEMA ${schema}`);
    const connection = await pool.connect();
    try {
      await connection.query(`SET search_path TO ${schema}`);
      const directory = resolve(__dirname, '../migrations');
      for (const file of (await readdir(directory)).filter((file) => /^\d+_.*\.sql$/.test(file)).sort()) {
        await connection.query('BEGIN');
        try {
          await connection.query(await readFile(resolve(directory, file), 'utf8'));
          await connection.query('INSERT INTO schema_migrations(version) VALUES($1)', [Number(file.split('_')[0])]);
          await connection.query('COMMIT');
        } catch (error) {
          await connection.query('ROLLBACK');
          throw error;
        }
      }
    } finally { connection.release(); }
    const url = new URL(connectionString!);
    url.searchParams.set('options', `-c search_path=${schema}`);
    const originalUrl = process.env.DATABASE_URL;
    process.env.DATABASE_URL = url.toString();
    try { database = new Database(); } finally {
      if (originalUrl === undefined) delete process.env.DATABASE_URL; else process.env.DATABASE_URL = originalUrl;
    }
    await database.onModuleInit();
    economy = new EconomyService(database);
    auth = new AuthService(database, economy);
  });
  after(async () => {
    if (database) await database.onModuleDestroy();
    if (pool) {
      await pool.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`);
      await pool.end();
    }
  });

  test('guest token is hashed, sessions resume and logout revokes', async () => {
    const guest = await auth.createGuest('測試玩家');
    assert.match(guest.token, /^[a-f0-9]{64}$/);
    assert.equal(guest.profile.coins, 500);
    assert.equal((await auth.authenticate(guest.token)).id, guest.playerId);
    const stored = (await database.query('SELECT token_hash FROM sessions WHERE player_id=$1', [guest.playerId])).rows[0];
    assert.equal(stored!.token_hash, hashToken(guest.token));
    assert.notEqual(stored!.token_hash, guest.token);
    await assert.rejects(auth.authenticate('f'.repeat(64)), (error: any) => error.code === 'invalid_token');
    await database.query("UPDATE sessions SET expires_at=now()-interval '1 second' WHERE player_id=$1", [guest.playerId]);
    await assert.rejects(auth.authenticate(guest.token));
    await database.query("UPDATE sessions SET expires_at=now()+interval '1 hour' WHERE player_id=$1", [guest.playerId]);
    await auth.revoke(guest.token);
    await assert.rejects(auth.authenticate(guest.token));
  });

  test('concurrent identical requests debit once and replay exact original response', async () => {
    const guest = await auth.createGuest('Replay');
    const request = { sku: 'item_haste', qty: 2, purchaseId: 'purchase-replay-01' };
    const responses = await Promise.all(Array.from({ length: 5 }, () => economy.purchase(guest.playerId, request)));
    responses.forEach((response) => assert.deepEqual(response, responses[0]));
    assert.equal((await economy.profile(guest.playerId)).coins, 430);
    assert.equal((await database.query('SELECT count(*)::int AS n FROM ledger WHERE player_id=$1 AND reason=$2', [guest.playerId, 'purchase'])).rows[0]!.n, 1);
    await economy.purchase(guest.playerId, { sku: 'item_slow', qty: 1, purchaseId: 'purchase-other-01' });
    assert.deepEqual(await economy.purchase(guest.playerId, request), responses[0]);
    await assert.rejects(economy.purchase(guest.playerId, { ...request, sku: 'item_slow' }), (error: any) => error.code === 'idempotency_conflict');
  });

  test('concurrent purchases cannot overdraw; rejected purchase has no inventory or order', async () => {
    const guest = await auth.createGuest('Balance');
    const results = await Promise.allSettled([
      economy.purchase(guest.playerId, { sku: 'item_haste', qty: 10, purchaseId: 'purchase-balance-A' }),
      economy.purchase(guest.playerId, { sku: 'item_haste', qty: 10, purchaseId: 'purchase-balance-B' }),
    ]);
    assert.equal(results.filter((result) => result.status === 'fulfilled').length, 1);
    const profile = await economy.profile(guest.playerId);
    assert.equal(profile.coins, 150);
    assert.equal(profile.inventory.find((item) => item.sku === 'item_haste')!.qty, 10);
    assert.equal((await database.query('SELECT count(*)::int AS n FROM purchases WHERE player_id=$1', [guest.playerId])).rows[0]!.n, 1);
  });

  test('equipment ownership and consumable use idempotency are enforced', async () => {
    const guest = await auth.createGuest('Inventory');
    await assert.rejects(economy.equip(guest.playerId, { slot: 'theme', sku: 'ocean' }));
    await economy.purchase(guest.playerId, { sku: 'ocean', qty: 1, purchaseId: 'purchase-ocean-01' });
    assert.equal((await economy.equip(guest.playerId, { slot: 'theme', sku: 'ocean' })).equipped.theme, 'ocean');
    await assert.rejects(economy.purchase(guest.playerId, { sku: 'ocean', qty: 1, purchaseId: 'purchase-ocean-02' }));
    await economy.purchase(guest.playerId, { sku: 'item_haste', qty: 1, purchaseId: 'purchase-item-01' });
    const context = { matchId: 'online-match-0001', targetId: guest.playerId, rulesVersion: 'bc-rules-1' };
    const used = await economy.consumeItem(guest.playerId, 'item_haste', 'use-item-0001', context);
    assert.deepEqual(await economy.consumeItem(guest.playerId, 'item_haste', 'use-item-0001', context), used);
    await assert.rejects(economy.consumeItem(guest.playerId, 'item_slow', 'use-item-0001', context));
    await assert.rejects(economy.consumeItem(guest.playerId, 'item_haste', 'use-item-0001', { ...context, matchId: 'online-match-0002' }), (error: any) => error.code === 'idempotency_conflict');
    await assert.rejects(economy.consumeItem(guest.playerId, 'item_haste', 'use-item-0002', context));
    assert.equal((await economy.profile(guest.playerId)).inventory.some((item) => item.sku === 'item_haste'), false);
  });

  test('authoritative settlement credits once and rejects changed outcomes', async () => {
    const one = await auth.createGuest('Winner'), two = await auth.createGuest('Other');
    const results = [{ playerId: one.playerId, won: true }, { playerId: two.playerId, won: false }];
    const replies = await Promise.all([economy.settleMatch('match-settle-0001', results), economy.settleMatch('match-settle-0001', [...results].reverse())]);
    assert.deepEqual(replies[0], replies[1]);
    assert.equal((await economy.profile(one.playerId)).coins, 525);
    assert.equal((await economy.profile(two.playerId)).coins, 510);
    await assert.rejects(economy.settleMatch('match-settle-0001', results.map((row) => ({ ...row, won: !row.won }))));
  });
});
