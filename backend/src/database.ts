import { Injectable, OnModuleDestroy, OnModuleInit } from '@nestjs/common';
import { Pool, QueryResult, QueryResultRow } from 'pg';
import { runTransaction } from './transaction';

export const SCHEMA_VERSION = 5;

export interface SqlConnection {
  query<R extends QueryResultRow = QueryResultRow>(sql: string, values?: unknown[]): Promise<QueryResult<R>>;
}

@Injectable()
export class Database implements OnModuleInit, OnModuleDestroy, SqlConnection {
  private readonly pool: Pool;
  constructor() {
    if (!process.env.DATABASE_URL) throw new Error('DATABASE_URL is required.');
    this.pool = new Pool({ connectionString: process.env.DATABASE_URL, max: 10,
      connectionTimeoutMillis: 5000, idleTimeoutMillis: 30000,
      ssl: process.env.PGSSL === 'require' ? { rejectUnauthorized: true } : undefined });
    this.pool.on('error', () => console.error(JSON.stringify({ event: 'database_pool_error' })));
  }
  async onModuleInit(): Promise<void> {
    const result = await this.query('SELECT version FROM schema_migrations ORDER BY version DESC LIMIT 1');
    if (result.rows[0]?.version !== SCHEMA_VERSION) throw new Error('Unsupported database schema. Run migrations first.');
  }
  async onModuleDestroy(): Promise<void> { await this.pool.end(); }
  query<R extends QueryResultRow = QueryResultRow>(sql: string, values: unknown[] = []): Promise<QueryResult<R>> {
    return this.pool.query<R>(sql, values);
  }
  async transaction<T>(work: (connection: SqlConnection) => Promise<T>): Promise<T> {
    // SQL-only callback: may be replayed after confirmed rollback. See runTransaction contract.
    return runTransaction(this.pool, work);
  }
}
