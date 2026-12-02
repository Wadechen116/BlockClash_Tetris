import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { SqlConnection } from '../src/database';
import { inventoryContext, reconcileLedger, reconciliationQueries } from '../src/inventory-ledger';

function fakeSql(rows: Record<string, unknown>[] = []) {
  const calls: { text: string; values?: unknown[] }[] = [];
  const sql = { query: async (text: string, values?: unknown[]) => {
    calls.push({ text, values });
    return { rows, rowCount: rows.length };
  } } as unknown as SqlConnection;
  return { sql, calls };
}

test('inventory context is transaction-local and values stay SQL parameters', async () => {
  const { sql, calls } = fakeSql();
  const reference = "purchase:';SELECT 1--";
  await inventoryContext(sql, 'purchase', reference, { sku: 'item_haste', quantity: 3 });
  assert.equal(calls.length, 1);
  assert.equal(calls[0]!.text, "SELECT set_config('tetris.inventory_context',$1,true)");
  assert.deepEqual(JSON.parse(calls[0]!.values![0] as string), {
    reason: 'purchase', reference, details: { sku: 'item_haste', quantity: 3 },
  });
  assert.equal(calls[0]!.text.includes(reference), false);
});

test('invalid or oversized journal annotations fail before any database mutation', async () => {
  const { sql, calls } = fakeSql();
  await assert.rejects(inventoryContext(sql, undefined as any, 'reference'));
  await assert.rejects(inventoryContext(sql, 'purchase', undefined as any));
  await assert.rejects(inventoryContext(sql, 'bad reason', 'reference'));
  await assert.rejects(inventoryContext(sql, 'purchase', 'x'.repeat(161)));
  await assert.rejects(inventoryContext(sql, 'purchase', 'ref\nvalue'));
  await assert.rejects(inventoryContext(sql, 'purchase', 'ref', [] as any));
  await assert.rejects(inventoryContext(sql, 'purchase', 'ref', { payload: 'x'.repeat(8192) }));
  assert.equal(calls.length, 0);
});

test('reconciliation runs only the fixed SELECT checks and bounds sample size independently', async () => {
  const { sql, calls } = fakeSql([{ total_issues: '1500', issue: { player_id: 'player', qty_before: 7 } }]);
  const report = await reconcileLedger(sql, 25);
  assert.deepEqual(Object.keys(report).sort(), Object.keys(reconciliationQueries).sort());
  assert.equal(calls.length, 5);
  for (const call of calls) {
    assert.match(call.text, /^SELECT count\(\*\) OVER\(\)::text/);
    assert.deepEqual(call.values, [25]);
    assert.doesNotMatch(call.text, /\b(?:INSERT|UPDATE|DELETE|TRUNCATE)\b/i);
  }
  for (const check of Object.values(report)) {
    assert.equal(check.passed, false);
    assert.equal(check.totalIssues, '1500');
    assert.equal(check.sample.length, 1);
  }
});

test('clean report distinguishes zero issues from a truncated nonzero sample', async () => {
  const { sql } = fakeSql();
  for (const check of Object.values(await reconcileLedger(sql))) {
    assert.deepEqual(check, { passed: true, totalIssues: '0', sample: [] });
  }
  await assert.rejects(reconcileLedger(sql, 0));
  await assert.rejects(reconcileLedger(sql, 1001));
  await assert.rejects(reconcileLedger(sql, 1.5));
});
