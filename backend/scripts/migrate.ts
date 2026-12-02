import { readFile, readdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { Pool } from 'pg';

async function main(): Promise<void> {
  if (!process.env.DATABASE_URL) throw new Error('DATABASE_URL is required.');
  const pool = new Pool({ connectionString: process.env.DATABASE_URL,
    ssl: process.env.PGSSL === 'require' ? { rejectUnauthorized: true } : undefined });
  const connection = await pool.connect();
  try {
    await connection.query('SELECT pg_advisory_lock(718245601)');
    await connection.query('CREATE TABLE IF NOT EXISTS schema_migrations(version integer PRIMARY KEY, applied_at timestamptz NOT NULL DEFAULT now())');
    const directory = resolve(__dirname, '../migrations');
    const files = (await readdir(directory)).filter((file) => /^\d+_.+\.sql$/.test(file)).sort();
    for (const file of files) {
      const version = Number(file.split('_')[0]);
      if ((await connection.query('SELECT 1 FROM schema_migrations WHERE version=$1', [version])).rowCount) continue;
      await connection.query('BEGIN');
      try {
        await connection.query(await readFile(resolve(directory, file), 'utf8'));
        await connection.query('INSERT INTO schema_migrations(version) VALUES($1)', [version]);
        await connection.query('COMMIT');
        console.log(`Applied migration ${version}`);
      } catch (error) {
        await connection.query('ROLLBACK');
        throw error;
      }
    }
  } finally {
    await connection.query('SELECT pg_advisory_unlock(718245601)').catch(() => undefined);
    connection.release();
    await pool.end();
  }
}
main().catch(() => { console.error('Migration failed. Verify PostgreSQL connectivity, credentials and schema history.'); process.exitCode = 1; });
