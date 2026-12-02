import { Pool, PoolClient } from 'pg';
import { reconcileLedger } from '../src/inventory-ledger';

// Operator command, not a public route. No repairs or balance adjustments are performed.
async function main(): Promise<void> {
  if (!process.env.DATABASE_URL) throw new Error('Database configuration is required.');
  const pool = new Pool({ connectionString: process.env.DATABASE_URL, max: 1,
    connectionTimeoutMillis: 5000,
    ssl: process.env.PGSSL === 'require' ? { rejectUnauthorized: true } : undefined });
  let connection: PoolClient | undefined;
  try {
    connection = await pool.connect();
    await connection.query('BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY');
    await connection.query("SET LOCAL statement_timeout = '30s'");
    const checks = await reconcileLedger(connection);
    await connection.query('COMMIT');
    const passed = Object.values(checks).every((check) => check.passed);
    console.log(JSON.stringify({ event: 'ledger_reconciliation', passed, checks }));
    if (!passed) process.exitCode = 1;
  } catch (error) {
    if (connection) await connection.query('ROLLBACK').catch(() => undefined);
    throw error;
  } finally {
    connection?.release();
    await pool.end();
  }
}

main().catch((error: unknown) => {
  const descriptor = error && typeof error === 'object' ? Object.getOwnPropertyDescriptor(error, 'code') : undefined;
  const code = descriptor && 'value' in descriptor ? descriptor.value : undefined;
  console.error(JSON.stringify({ event: 'ledger_reconciliation_failed',
    ...(typeof code === 'string' && /^[0-9A-Z]{5}$/.test(code) ? { sqlstate: code } : {}) }));
  process.exitCode = 2;
});
