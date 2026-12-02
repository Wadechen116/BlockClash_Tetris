import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { Database, SqlConnection } from '../src/database';
import { EconomyService } from '../src/economy.service';
import { ApiError } from '../src/errors';

const player = '11111111-1111-4111-8111-111111111111';
const other = '22222222-2222-4222-8222-222222222222';
const matchId = 'abcdefab-cdef-4abc-8def-abcdefabcdef';
const sku = 'item_slow';
type Step = { sql: RegExp; values?: unknown[]; rows?: Record<string, unknown>[]; inspect?: (values: unknown[]) => void };

/** Explicit SQL transcript around the REAL EconomyService. This verifies application boundaries
 * and lock/query ordering, not PostgreSQL execution, constraints or concurrency behavior. */
class SequentialDatabase {
  readonly calls: { sql: string; values: unknown[] }[] = [];
  committed = 0;
  rolledBack = 0;
  constructor(private readonly steps: Step[]) {}
  private async query(sql: string, values: unknown[] = []): Promise<any> {
    const step = this.steps[this.calls.length];
    assert.ok(step, `Unexpected query after the specified boundary: ${sql}`);
    this.calls.push({ sql, values });
    assert.match(sql, step.sql);
    if (step.values) assert.deepEqual(values, step.values);
    step.inspect?.(values);
    const rows = step.rows ?? [];
    return { rows, rowCount: rows.length };
  }
  async transaction<T>(work: (sql: SqlConnection) => Promise<T>): Promise<T> {
    try {
      const value = await work({ query: this.query.bind(this) } as SqlConnection);
      ++this.committed;
      return value;
    } catch (error) { ++this.rolledBack; throw error; }
  }
  service(): EconomyService { return new EconomyService(this as unknown as Database); }
  complete(): void { assert.equal(this.calls.length, this.steps.length, 'Expected SQL transcript was not completed.'); }
}

function capSteps(): Step[] {
  return [
    { sql: /^SELECT id FROM accounts WHERE id=\$1 FOR UPDATE$/, values: [player], rows: [{ id: player }] },
    { sql: /^SELECT sku,qty,response FROM purchases/, values: [player, 'purchase-cap-0001'] },
    { sql: /^SELECT \* FROM catalog WHERE sku=\$1 AND active=true FOR SHARE$/, values: [sku],
      rows: [{ sku, kind: 'item', price: '35', currency: 'coins', stackable: true, version: 1 }] },
    { sql: /^SELECT qty FROM inventory WHERE player_id=\$1 AND sku=\$2$/, values: [player, sku], rows: [{ qty: 999990 }] },
    { sql: /SELECT COALESCE\(sum\(uses\),0\) AS qty FROM p2p_reservations WHERE player_id=\$1 AND sku=\$2 AND finalized_at IS NULL$/,
      values: [player, sku], rows: [{ qty: '6' }] },
    { sql: /SELECT COALESCE\(sum\(uses\),0\) AS qty FROM online_reservations WHERE player_id=\$1 AND sku=\$2 AND finalized_at IS NULL$/,
      values: [player, sku], rows: [{ qty: '3' }] },
  ];
}
const errorCode = (code: string) => (error: unknown) => error instanceof ApiError && error.code === code && error.getStatus() === 409;

test('purchase cap includes available plus BOTH unfinished online and P2P holdings before any debit', async () => {
  const database = new SequentialDatabase(capSteps());
  // 999990 available + 6 P2P + 3 online + 2 new = 1000001.
  // Omitting EITHER reservation family would incorrectly allow the purchase/refund overflow.
  await assert.rejects(database.service().purchase(player, { sku, qty: 2, purchaseId: 'purchase-cap-0001' }), errorCode('inventory_limit'));
  database.complete();
  assert.equal(database.committed, 0);
  assert.equal(database.rolledBack, 1);
  assert.equal(database.calls.some((call) => /^(INSERT|UPDATE|DELETE)/.test(call.sql)), false);
});

test('purchase can exactly reach combined capacity while journaling/debiting only the new available unit', async () => {
  const expectedProfile = { id: player, name: 'Boundary player', coins: 965, gems: 0, mmr: 1000,
    equipped: { theme: 'neon', skin: 'default' }, inventory: [{ sku, qty: 999991 }] };
  const database = new SequentialDatabase([
    ...capSteps(),
    { sql: /^UPDATE accounts SET coins=coins-\$2 WHERE id=\$1 AND coins>=\$2 RETURNING coins AS balance$/, values: [player, 35], rows: [{ balance: '965' }] },
    { sql: /^SELECT set_config\('tetris.inventory_context',\$1,true\)$/, inspect: (values) => {
      assert.deepEqual(JSON.parse(String(values[0])), { reason: 'purchase', reference: 'purchase-cap-0001', details: { sku, quantity: 1 } });
    } },
    { sql: /^INSERT INTO inventory/, values: [player, sku, 1] },
    { sql: /^INSERT INTO ledger/, values: [player, 'coins', -35, '965', 'purchase', 'purchase-cap-0001'] },
    { sql: /SELECT a\.id,a\.name,a\.coins,a\.gems,a\.mmr,a\.theme,a\.skin,[\s\S]*FROM accounts a WHERE a\.id=\$1$/,
      values: [player], rows: [{ id: player, name: 'Boundary player', coins: '965', gems: '0', mmr: 1000,
        theme: 'neon', skin: 'default', inventory: [{ sku, qty: 999991 }] }] },
    { sql: /^INSERT INTO purchases/, inspect: (values) => {
      assert.deepEqual(values.slice(0, 7), [player, 'purchase-cap-0001', sku, 1, '35', 'coins', 1]);
      assert.deepEqual(JSON.parse(String(values[7])), { purchaseId: 'purchase-cap-0001', profile: expectedProfile });
    } },
  ]);
  const response = await database.service().purchase(player, { sku, qty: 1, purchaseId: 'purchase-cap-0001' });
  assert.deepEqual(response, { purchaseId: 'purchase-cap-0001', profile: expectedProfile });
  database.complete(); assert.equal(database.committed, 1); assert.equal(database.rolledBack, 0);
});

for (const operation of ['consume', 'settle'] as const) {
  for (const suppliedId of [matchId, matchId.toUpperCase()]) {
  test(`legacy ${operation} rejects online reservations before account access (${suppliedId === matchId ? 'lowercase' : 'uppercase'} UUID)`, async () => {
    const database = new SequentialDatabase([
      { sql: /^SELECT pg_advisory_xact_lock\(hashtextextended\(\$1,0\)\)$/, values: [`match:${matchId}`] },
      { sql: /^SELECT match_id FROM online_matches WHERE match_id::text=\$1$/, values: [matchId], rows: [{ match_id: matchId }] },
    ]);
    const service = database.service();
    const pending = operation === 'consume'
      ? service.consumeItem(player, sku, 'legacy-use-0001', { matchId: suppliedId, targetId: player, rulesVersion: 'bc-rules-1' })
      : service.settleMatch(suppliedId, [{ playerId: player, won: true }, { playerId: other, won: false }]);
    await assert.rejects(pending, errorCode('reservation_required'));
    database.complete();
    assert.equal(database.calls.length, 2);
    assert.equal(database.committed, 0); assert.equal(database.rolledBack, 1);
    assert.equal(database.calls.some((call) => /FROM accounts|FROM inventory|FROM item_consumptions|FROM match_settlements|^(INSERT|UPDATE|DELETE)/.test(call.sql)), false);
  });
  }
}

test('nonreserved legacy consume still reaches its existing idempotent receipt using a non-UUID match identifier', async () => {
  const legacyMatchId = 'legacy-nonuuid-match';
  const context = { matchId: legacyMatchId, targetId: player, rulesVersion: 'bc-rules-1' };
  const saved = { useId: 'legacy-use-replay', sku, profile: { id: player, coins: 400 } };
  const database = new SequentialDatabase([
    { sql: /^SELECT pg_advisory_xact_lock/, values: [`match:${legacyMatchId}`] },
    { sql: /^SELECT match_id FROM online_matches WHERE match_id::text=\$1$/, values: [legacyMatchId] },
    { sql: /^SELECT match_id FROM p2p_matches WHERE match_id=\$1$/, values: [legacyMatchId] },
    { sql: /^SELECT id FROM accounts WHERE id=\$1 FOR UPDATE$/, values: [player], rows: [{ id: player }] },
    { sql: /^SELECT sku,context,response FROM item_consumptions/, values: [player, 'legacy-use-replay'], rows: [{ sku, context, response: saved }] },
  ]);
  assert.deepEqual(await database.service().consumeItem(player, sku, 'legacy-use-replay', context), saved);
  database.complete(); assert.equal(database.committed, 1);
  assert.equal(database.calls.some((call) => /^(INSERT|UPDATE|DELETE)/.test(call.sql)), false);
});

test('legacy consume cannot bypass registered P2P ticket holdings or debit available items', async () => {
  const database = new SequentialDatabase([
    { sql: /^SELECT pg_advisory_xact_lock\(hashtextextended\(\$1,0\)\)$/, values: [`match:${matchId}`] },
    { sql: /^SELECT match_id FROM online_matches WHERE match_id::text=\$1$/, values: [matchId] },
    { sql: /^SELECT match_id FROM p2p_matches WHERE match_id=\$1$/, values: [matchId], rows: [{ match_id: matchId }] },
  ]);
  await assert.rejects(database.service().consumeItem(player, sku, 'legacy-p2p-bypass',
    { matchId, targetId: player, rulesVersion: 'bc-rules-1' }), errorCode('p2p_verification_required'));
  database.complete();
  assert.equal(database.calls.length, 3);
  assert.equal(database.committed, 0); assert.equal(database.rolledBack, 1);
  assert.equal(database.calls.some((call) => /FROM accounts|FROM inventory|FROM item_consumptions|^(INSERT|UPDATE|DELETE)/.test(call.sql)), false);
});

test('nonreserved legacy settlement still replays the prior terminal response without new rewards', async () => {
  const legacyMatchId = 'legacy-nonuuid-match';
  const results = [{ playerId: player, won: true }, { playerId: other, won: false }];
  const saved = { matchId: legacyMatchId, results: [{ playerId: player, coins: 25, mmrDelta: 0 }, { playerId: other, coins: 10, mmrDelta: 0 }] };
  const database = new SequentialDatabase([
    { sql: /^SELECT pg_advisory_xact_lock/, values: [`match:${legacyMatchId}`] },
    { sql: /^SELECT match_id FROM online_matches WHERE match_id::text=\$1$/, values: [legacyMatchId] },
    { sql: /^SELECT match_id FROM p2p_matches WHERE match_id=\$1$/, values: [legacyMatchId] },
    { sql: /^SELECT request,response FROM match_settlements/, values: [legacyMatchId], rows: [{ request: results, response: saved }] },
  ]);
  assert.deepEqual(await database.service().settleMatch(legacyMatchId, [...results].reverse()), saved);
  database.complete(); assert.equal(database.committed, 1);
  assert.equal(database.calls.some((call) => /FROM accounts|^(INSERT|UPDATE|DELETE)/.test(call.sql)), false);
});
