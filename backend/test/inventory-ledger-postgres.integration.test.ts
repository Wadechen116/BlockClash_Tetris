import 'reflect-metadata';
import { after, before, describe, test } from 'node:test';
import assert from 'node:assert/strict';
import { generateKeyPairSync, randomUUID } from 'node:crypto';
import { readFile, readdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { Pool } from 'pg';
import { AuthService } from '../src/auth.service';
import { Database } from '../src/database';
import { EconomyService } from '../src/economy.service';
import { inventoryContext, reconcileLedger } from '../src/inventory-ledger';
import { P2pService } from '../src/p2p/p2p.service';

const connectionString = process.env.TEST_DATABASE_URL;
describe('append-only ledgers and inventory reconciliation (requires TEST_DATABASE_URL)', { skip: !connectionString }, () => {
  const schema = `ledger_test_${randomUUID().replaceAll('-', '')}`;
  const existingPlayer = randomUUID();
  let pool: Pool, database: Database, economy: EconomyService, auth: AuthService;

  before(async () => {
    pool = new Pool({ connectionString });
    await pool.query(`CREATE SCHEMA ${schema}`);
    const connection = await pool.connect();
    try {
      await connection.query(`SET search_path TO ${schema}`);
      const directory = resolve(__dirname, '../migrations');
      const files = (await readdir(directory)).filter((file) => /^\d+_.*\.sql$/.test(file)).sort();
      for (const file of files) {
        const version = Number(file.split('_')[0]);
        await connection.query('BEGIN');
        try {
          if (version === 4) {
            await connection.query('INSERT INTO accounts(id,name,coins) VALUES($1,$2,100)', [existingPlayer, 'Before schema 4']);
            await connection.query("INSERT INTO ledger(player_id,currency,delta,balance_after,reason,reference) VALUES($1,'coins',100,100,'test_grant','pre-migration')", [existingPlayer]);
            await connection.query("INSERT INTO inventory(player_id,sku,qty) VALUES($1,'neon',1),($1,'item_haste',3),($1,'item_slow',0)", [existingPlayer]);
          }
          await connection.query(await readFile(resolve(directory, file), 'utf8'));
          await connection.query('INSERT INTO schema_migrations(version) VALUES($1)', [version]);
          await connection.query('COMMIT');
        } catch (error) {
          await connection.query('ROLLBACK');
          throw error;
        }
      }
    } finally { connection.release(); }
    const url = new URL(connectionString!);
    url.searchParams.set('options', `-c search_path=${schema}`);
    const original = process.env.DATABASE_URL;
    process.env.DATABASE_URL = url.toString();
    try { database = new Database(); } finally {
      if (original === undefined) delete process.env.DATABASE_URL; else process.env.DATABASE_URL = original;
    }
    await database.onModuleInit();
    economy = new EconomyService(database);
    auth = new AuthService(database, economy);
  });
  after(async () => {
    if (database) await database.onModuleDestroy();
    if (pool) { await pool.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`); await pool.end(); }
  });

  async function assertClean(): Promise<void> {
    const connection = await pool.connect();
    try {
      await connection.query(`SET search_path TO ${schema}`);
      await connection.query('BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY');
      const report = await reconcileLedger(connection);
      await connection.query('COMMIT');
      for (const [name, check] of Object.entries(report)) assert.equal(check.passed, true, `${name}: ${JSON.stringify(check)}`);
    } catch (error) { await connection.query('ROLLBACK'); throw error; }
    finally { connection.release(); }
  }

  test('migration captures existing positive and zero balances as explicit cutover baselines', async () => {
    const rows = (await database.query('SELECT sku,delta,qty_before,qty_after,operation,reason,details FROM inventory_ledger WHERE player_id=$1 ORDER BY sku', [existingPlayer])).rows;
    assert.equal(rows.length, 3);
    for (const row of rows) {
      assert.equal(row.operation, 'baseline');
      assert.equal(row.reason, 'migration_baseline');
      assert.equal(row.qty_before, 0);
      assert.equal(row.delta, row.qty_after);
      assert.equal(row.details.historicalEventsReconstructed, false);
    }
    assert.equal(rows.find((row) => row.sku === 'item_slow')!.qty_after, 0);
    await assertClean();
  });

  test('guest grant, purchase replay and consumption replay journal each effective mutation once', async () => {
    const guest = await auth.createGuest('Ledger flows');
    const request = { sku: 'item_haste', qty: 2, purchaseId: 'ledger-purchase-0001' };
    await Promise.all(Array.from({ length: 5 }, () => economy.purchase(guest.playerId, request)));
    const context = { matchId: 'ledger-match-0001', targetId: guest.playerId, rulesVersion: 'bc-rules-1' };
    await Promise.all(Array.from({ length: 5 }, () => economy.consumeItem(guest.playerId, 'item_haste', 'ledger-use-0001', context)));
    const rows = (await database.query('SELECT sku,delta,qty_before,qty_after,reason,reference FROM inventory_ledger WHERE player_id=$1 ORDER BY id', [guest.playerId])).rows;
    assert.deepEqual(rows.map((row) => [row.sku, row.delta, row.reason]), [
      ['neon', 1, 'guest_grant'], ['item_haste', 2, 'purchase'], ['item_haste', -1, 'item_consume'],
    ]);
    assert.equal(rows[1]!.reference, request.purchaseId);
    assert.equal(rows[2]!.qty_before, 2);
    assert.equal(rows[2]!.qty_after, 1);
    await assertClean();
  });

  test('unannotated direct SQL is journaled, deletes return to zero, and no-op updates do not add deltas', async () => {
    const guest = await auth.createGuest('Direct SQL');
    await database.query("INSERT INTO inventory(player_id,sku,qty) VALUES($1,'item_slow',3)", [guest.playerId]);
    await database.query("UPDATE inventory SET qty=qty+2 WHERE player_id=$1 AND sku='item_slow'", [guest.playerId]);
    await database.query("UPDATE inventory SET qty=qty WHERE player_id=$1 AND sku='item_slow'", [guest.playerId]);
    await database.query("DELETE FROM inventory WHERE player_id=$1 AND sku='item_slow'", [guest.playerId]);
    const rows = (await database.query("SELECT delta,qty_before,qty_after,operation,reason,reference FROM inventory_ledger WHERE player_id=$1 AND sku='item_slow' ORDER BY id", [guest.playerId])).rows;
    assert.deepEqual(rows.map((row) => row.delta), [3, 2, -5]);
    assert.deepEqual(rows.map((row) => row.operation), ['insert', 'update', 'delete']);
    assert.ok(rows.every((row) => row.reason === `inventory.${row.operation}` && row.reference.startsWith('tx:')));
    await assertClean();
  });

  test('ledger mutation, direct journal insertion, inventory truncation and identity rewrites fail closed', async () => {
    const guest = await auth.createGuest('Tamper guard');
    const immutable = (error: any) => error.code === '42501';
    for (const table of ['ledger', 'inventory_ledger']) {
      await assert.rejects(database.query(`UPDATE ${table} SET reason='changed' WHERE player_id=$1`, [guest.playerId]), immutable);
      await assert.rejects(database.query(`DELETE FROM ${table} WHERE player_id=$1`, [guest.playerId]), immutable);
      await assert.rejects(database.query(`TRUNCATE ${table}`), immutable);
    }
    await assert.rejects(database.query("INSERT INTO inventory_ledger(player_id,sku,delta,qty_before,qty_after,operation,reason,reference) VALUES($1,'neon',1,0,1,'insert','forged','direct')", [guest.playerId]), immutable);
    await assert.rejects(database.query('TRUNCATE inventory'), immutable);
    await assert.rejects(database.query("UPDATE inventory SET sku='ocean' WHERE player_id=$1 AND sku='neon'", [guest.playerId]), (error: any) => error.code === '22023');
    await assertClean();
  });

  test('inventory mutation and journal share rollback, including journal annotation failures', async () => {
    const guest = await auth.createGuest('Rollback');
    const before = (await database.query('SELECT count(*)::int AS n FROM inventory_ledger WHERE player_id=$1', [guest.playerId])).rows[0]!.n;
    await assert.rejects(database.transaction(async (sql) => {
      await inventoryContext(sql, 'fault_test', 'rollback-001');
      await sql.query("UPDATE inventory SET qty=qty+4 WHERE player_id=$1 AND sku='neon'", [guest.playerId]);
      throw new Error('Injected failure after mutation');
    }));
    await assert.rejects(database.transaction(async (sql) => {
      await sql.query("SELECT set_config('tetris.inventory_context','{}',true)");
      await sql.query("UPDATE inventory SET qty=qty+4 WHERE player_id=$1 AND sku='neon'", [guest.playerId]);
    }), (error: any) => error.code === '22023');
    assert.equal((await database.query('SELECT count(*)::int AS n FROM inventory_ledger WHERE player_id=$1', [guest.playerId])).rows[0]!.n, before);
    assert.equal((await economy.profile(guest.playerId)).inventory.find((row) => row.sku === 'neon')!.qty, 1);
    await assertClean();
  });

  test('P2P reservation and rejection refund are journaled once across replay', async () => {
    const host = await auth.createGuest('Reservation host'), guest = await auth.createGuest('Reservation peer');
    await economy.purchase(host.playerId, { sku: 'item_haste', qty: 2, purchaseId: 'ledger-reserve-buy' });
    const issuer = generateKeyPairSync('ed25519');
    const hostKey = generateKeyPairSync('ed25519'), guestKey = generateKeyPairSync('ed25519');
    const pub = (key: typeof hostKey) => key.publicKey.export({ type: 'spki', format: 'der' }).subarray(-32).toString('base64url');
    const matchId = `ledger-${randomUUID()}`, p2pCode = randomUUID().replaceAll('-', '').slice(0, 10).toUpperCase();
    const p2p = new P2pService(database, economy);
    const previousPem = process.env.P2P_TICKET_PRIVATE_KEY_PEM, previousKid = process.env.P2P_TICKET_KEY_ID;
    process.env.P2P_TICKET_PRIVATE_KEY_PEM = issuer.privateKey.export({ type: 'pkcs8', format: 'pem' }).toString();
    process.env.P2P_TICKET_KEY_ID = 'ledger-test-key';
    try {
      await p2p.register({ matchId, p2pCode, seed: '123', rulesVersion: 'bc-rules-1',
        players: [{ playerId: host.playerId, sessionPubKey: pub(hostKey) }, { playerId: guest.playerId, sessionPubKey: pub(guestKey) }] });
      const request = { p2pCode, sessionPubKey: pub(hostKey), items: [{ slot: 0, sku: 'item_haste', uses: 2 }], requestId: `reserve-${randomUUID()}` };
      await p2p.issueTicket(host.playerId, request);
      await p2p.issueTicket(host.playerId, request);
      await p2p.reject({ matchId, reason: 'ledger-test' });
      await p2p.reject({ matchId, reason: 'ledger-test' });
      const rows = (await database.query("SELECT delta FROM inventory_ledger WHERE player_id=$1 AND sku='item_haste' ORDER BY id", [host.playerId])).rows;
      assert.deepEqual(rows.map((row) => row.delta), [2, -2, 2]);
      await assertClean();
    } finally {
      p2p.onModuleDestroy();
      if (previousPem === undefined) delete process.env.P2P_TICKET_PRIVATE_KEY_PEM; else process.env.P2P_TICKET_PRIVATE_KEY_PEM = previousPem;
      if (previousKid === undefined) delete process.env.P2P_TICKET_KEY_ID; else process.env.P2P_TICKET_KEY_ID = previousKid;
    }
  });

  test('read-only reconciliation detects an unjournaled currency change without repairing it', async () => {
    const guest = await auth.createGuest('Currency drift');
    await database.query('UPDATE accounts SET coins=coins+1 WHERE id=$1', [guest.playerId]);
    const report = await reconcileLedger(database);
    assert.equal(report.currencyBalances.passed, false);
    assert.ok(report.currencyBalances.sample.some((row) => row.player_id === guest.playerId));
    assert.equal((await economy.profile(guest.playerId)).coins, 501);
    // Restore through a compensating ledger entry, never edit/delete an existing ledger row.
    await database.query("INSERT INTO ledger(player_id,currency,delta,balance_after,reason,reference) VALUES($1,'coins',1,501,'test_reconcile','drift-detection')", [guest.playerId]);
    await assertClean();
  });
});
