import type { SqlConnection } from './database';

/** Annotate a mutation on the SAME connection/transaction that changes inventory.
 * SET LOCAL expires at commit/rollback. Unannotated SQL is still journaled by the trigger. */
export async function inventoryContext(sql: SqlConnection, reason: string, reference: string,
  details: Record<string, unknown> = {}): Promise<void> {
  if (typeof reason !== 'string' || typeof reference !== 'string'
    || !/^[a-z][a-z0-9_.:-]{0,47}$/.test(reason) || reference.length < 1 || reference.length > 160
    || /[\p{Cc}\p{Cf}]/u.test(reference)) throw new Error('Invalid inventory journal context.');
  if (!details || typeof details !== 'object' || Array.isArray(details)) throw new Error('Invalid inventory journal details.');
  const context = JSON.stringify({ reason, reference, details });
  if (Buffer.byteLength(context, 'utf8') > 8192) throw new Error('Inventory journal context is too large.');
  await sql.query("SELECT set_config('tetris.inventory_context',$1,true)", [context]);
}

export const reconciliationQueries = {
  inventoryBalances: `WITH totals AS (
    SELECT player_id,sku,sum(delta) AS ledger_quantity FROM inventory_ledger GROUP BY player_id,sku
  ) SELECT COALESCE(i.player_id,l.player_id) AS player_id,COALESCE(i.sku,l.sku) AS sku,
    COALESCE(i.qty,0) AS quantity,COALESCE(l.ledger_quantity,0) AS ledger_quantity
    FROM inventory i FULL JOIN totals l ON l.player_id=i.player_id AND l.sku=i.sku
    WHERE COALESCE(i.qty,0)<>COALESCE(l.ledger_quantity,0)`,
  inventoryChain: `WITH history AS (
    SELECT id,player_id,sku,qty_before,qty_after,delta,
      lag(qty_after,1,0) OVER(PARTITION BY player_id,sku ORDER BY id) AS previous_after
    FROM inventory_ledger
  ) SELECT * FROM history WHERE qty_before<>previous_after OR qty_after<>qty_before+delta`,
  currencyBalances: `SELECT a.id AS player_id,c.currency,
    CASE c.currency WHEN 'coins' THEN a.coins ELSE a.gems END AS balance,
    COALESCE(sum(l.delta),0) AS ledger_balance
    FROM accounts a CROSS JOIN (VALUES ('coins'),('gems')) c(currency)
    LEFT JOIN ledger l ON l.player_id=a.id AND l.currency=c.currency
    GROUP BY a.id,c.currency,a.coins,a.gems
    HAVING CASE c.currency WHEN 'coins' THEN a.coins ELSE a.gems END<>COALESCE(sum(l.delta),0)`,
  currencyChain: `WITH history AS (
    SELECT id,player_id,currency,delta,balance_after,
      sum(delta) OVER(PARTITION BY player_id,currency ORDER BY id ROWS UNBOUNDED PRECEDING) AS running_balance
    FROM ledger
  ) SELECT * FROM history WHERE balance_after<>running_balance`,
  purchaseDebits: `SELECT p.player_id,p.purchase_id,p.sku,p.qty,p.unit_price,p.currency,l.id AS ledger_id,l.delta
    FROM purchases p LEFT JOIN ledger l ON l.player_id=p.player_id AND l.reason='purchase'
      AND l.reference=p.purchase_id AND l.currency=p.currency
    WHERE l.id IS NULL OR l.delta<>-(p.unit_price*p.qty)`,
} as const;

export interface ReconciliationCheck { passed: boolean; totalIssues: string; sample: Record<string, unknown>[] }
export type ReconciliationReport = Record<keyof typeof reconciliationQueries, ReconciliationCheck>;

/** All queries are read-only. Call within one REPEATABLE READ READ ONLY transaction so a
 * concurrent purchase cannot appear between checks. Reports sample size separately from total. */
export async function reconcileLedger(sql: SqlConnection, sampleLimit = 100): Promise<ReconciliationReport> {
  if (!Number.isSafeInteger(sampleLimit) || sampleLimit < 1 || sampleLimit > 1000) throw new Error('Invalid reconciliation sample limit.');
  const report = {} as ReconciliationReport;
  for (const name of Object.keys(reconciliationQueries) as (keyof typeof reconciliationQueries)[]) {
    const result = await sql.query(`SELECT count(*) OVER()::text AS total_issues,to_jsonb(issue) AS issue
      FROM (${reconciliationQueries[name]}) issue LIMIT $1`, [sampleLimit]);
    report[name] = { passed: result.rows.length === 0, totalIssues: String(result.rows[0]?.total_issues ?? '0'),
      sample: result.rows.map((row) => row.issue as Record<string, unknown>) };
  }
  return report;
}
