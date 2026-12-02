import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { QueryResult, QueryResultRow } from 'pg';
import { ApiError } from '../src/errors';
import { runTransaction, sqlStateOf, TransactionBusyError } from '../src/transaction';
import type { RetryEvent, TransactionClient, TransactionPool } from '../src/transaction';

interface Plan { writeError?: unknown; commitError?: unknown; rollbackError?: unknown; commitCommand?: string; rollbackCommand?: string }
class FakeClient implements TransactionClient {
  releases = 0;
  constructor(readonly id: number, readonly plan: Plan, readonly events: string[]) {}
  async query<R extends QueryResultRow = QueryResultRow>(sql: string): Promise<QueryResult<R>> {
    this.events.push(`${this.id}:${sql}`);
    if (sql === 'WRITE' && this.plan.writeError) throw this.plan.writeError;
    if (sql === 'COMMIT' && this.plan.commitError) throw this.plan.commitError;
    if (sql === 'ROLLBACK' && this.plan.rollbackError) throw this.plan.rollbackError;
    const command = sql === 'COMMIT' ? this.plan.commitCommand ?? 'COMMIT'
      : sql === 'ROLLBACK' ? this.plan.rollbackCommand ?? 'ROLLBACK' : 'SELECT';
    return { command, rows: [], fields: [], oid: 0, rowCount: 0 };
  }
  release(error?: Error | boolean): void {
    this.releases++;
    this.events.push(`${this.id}:release:${error ? 'discard' : 'clean'}`);
    assert.equal(this.releases, 1, 'each acquired client must be released exactly once');
  }
}
class FakePool implements TransactionPool {
  readonly clients: FakeClient[] = [];
  constructor(readonly plans: Plan[], readonly events: string[]) {}
  async connect(): Promise<TransactionClient> {
    const index = this.clients.length;
    const plan = this.plans[index];
    assert.ok(plan, 'unexpected additional connection/transaction attempt');
    this.events.push(`connect:${index + 1}`);
    const client = new FakeClient(index + 1, plan, this.events);
    this.clients.push(client);
    return client;
  }
}
const pgError = (code: string) => Object.assign(new Error('private SQL and password must not be logged'),
  { code, detail: 'private SQL statement and account parameters', connection: 'postgresql://secret' });
function harness(plans: Plan[]) {
  const events: string[] = [], logs: RetryEvent[] = [];
  const pool = new FakePool(plans, events);
  return { pool, events, logs, options: { random: () => 0,
    sleep: async (ms: number) => { events.push(`sleep:${ms}`); }, log: (entry: RetryEvent) => { logs.push(entry); } } };
}
const count = (events: string[], suffix: string) => events.filter((event) => event.endsWith(suffix)).length;

for (const code of ['40P01', '40001', '55P03']) {
  test(`PostgreSQL ${code} retries only after acknowledged rollback and released connection`, async () => {
    const h = harness([{ writeError: pgError(code) }, {}]);
    let callbacks = 0;
    const result = await runTransaction(h.pool, async (sql) => { callbacks++; await sql.query('WRITE'); return 'saved'; }, h.options);
    assert.equal(result, 'saved');
    assert.equal(callbacks, 2);
    assert.equal(count(h.events, ':ROLLBACK'), 1);
    assert.equal(count(h.events, ':COMMIT'), 1);
    assert.equal(count(h.events, ':release:clean'), 2);
    assert.ok(h.events.indexOf('1:ROLLBACK') < h.events.indexOf('1:release:clean'));
    assert.ok(h.events.indexOf('1:release:clean') < h.events.indexOf('sleep:25'));
    assert.ok(h.events.indexOf('sleep:25') < h.events.indexOf('connect:2'));
    assert.deepEqual(h.logs, [{ event: 'database_transaction_retry', attempt: 1, phase: 'work',
      sqlState: code, rollbackConfirmed: true, delayMs: 25 }]);
    assert.doesNotMatch(JSON.stringify(h.logs), /private|password|postgresql|statement/);
  });
}

test('contention exhaustion rolls back/releases all three attempts and returns bounded retry metadata', async () => {
  const h = harness(Array.from({ length: 3 }, () => ({ writeError: pgError('40P01') })));
  await assert.rejects(() => runTransaction(h.pool, async (sql) => { await sql.query('WRITE'); }, h.options),
    (error: unknown) => error instanceof TransactionBusyError && error.getStatus() === 503
      && error.code === 'transaction_busy' && error.sqlState === '40P01' && error.retryAfterSeconds === 1);
  assert.equal(h.pool.clients.length, 3);
  assert.equal(count(h.events, ':ROLLBACK'), 3);
  assert.equal(count(h.events, ':release:clean'), 3);
  assert.equal(count(h.events, ':COMMIT'), 0);
  assert.deepEqual(h.events.filter((event) => event.startsWith('sleep:')), ['sleep:25', 'sleep:50']);
  assert.equal(h.logs.at(-1)?.event, 'database_transaction_exhausted');
});

test('business ApiError is never retried even if its code resembles a retryable SQLSTATE', async () => {
  const h = harness([{}]);
  const businessError = new ApiError('40P01', 'Business rejection.', 409);
  await assert.rejects(() => runTransaction(h.pool, async () => { throw businessError; }, h.options), (error) => error === businessError);
  assert.equal(h.pool.clients.length, 1);
  assert.equal(count(h.events, ':ROLLBACK'), 1);
  assert.equal(count(h.events, ':release:clean'), 1);
  assert.equal(count(h.events, ':COMMIT'), 0);
  assert.equal(h.logs.length, 0);
});

test('unconfirmed rollback prevents retry and destroys the failed connection', async () => {
  for (const rollback of [{ rollbackError: new Error('network failure') }, { rollbackCommand: 'UNKNOWN' }]) {
    const original = pgError('40001');
    const h = harness([{ writeError: original, ...rollback }]);
    await assert.rejects(() => runTransaction(h.pool, async (sql) => { await sql.query('WRITE'); }, h.options), (error) => error === original);
    assert.equal(h.pool.clients.length, 1);
    assert.equal(count(h.events, ':ROLLBACK'), 1);
    assert.equal(count(h.events, ':release:discard'), 1);
    assert.equal(h.events.some((event) => event.startsWith('sleep:')), false);
    assert.equal(h.logs[0]?.rollbackConfirmed, false);
  }
});

test('lost COMMIT response never replays work or repeats COMMIT even when cleanup succeeds', async () => {
  const ambiguous = Object.assign(new Error('private network description'), { code: 'ECONNRESET' });
  const h = harness([{ commitError: ambiguous }]);
  let effects = 0;
  await assert.rejects(() => runTransaction(h.pool, async (sql) => { effects++; await sql.query('WRITE'); }, h.options), (error) => error === ambiguous);
  assert.equal(effects, 1);
  assert.equal(h.pool.clients.length, 1);
  assert.equal(count(h.events, ':COMMIT'), 1);
  assert.equal(count(h.events, ':ROLLBACK'), 1);
  assert.equal(count(h.events, ':release:discard'), 1);
  assert.equal(h.logs[0]?.phase, 'commit');
  assert.equal(h.logs[0]?.sqlState, undefined);
  assert.doesNotMatch(JSON.stringify(h.logs), /private|ECONNRESET/);
});

test('explicit PostgreSQL COMMIT serialization failure can retry only after confirmed rollback', async () => {
  const h = harness([{ commitError: pgError('40001') }, {}]);
  await runTransaction(h.pool, async (sql) => { await sql.query('WRITE'); }, h.options);
  assert.equal(count(h.events, ':COMMIT'), 2);
  assert.equal(count(h.events, ':ROLLBACK'), 1);
  assert.equal(count(h.events, ':release:clean'), 2);
  assert.equal(h.logs[0]?.phase, 'commit');
});

test('a COMMIT returning ROLLBACK is not reported as success or automatically replayed', async () => {
  const h = harness([{ commitCommand: 'ROLLBACK' }]);
  await assert.rejects(() => runTransaction(h.pool, async () => 'not committed', h.options),
    (error: unknown) => error instanceof ApiError && error.code === 'transaction_aborted');
  assert.equal(count(h.events, ':COMMIT'), 1);
  assert.equal(count(h.events, ':release:discard'), 1);
  assert.equal(h.pool.clients.length, 1);
});

test('non-retryable SQL errors and connection acquisition failures do not replay', async () => {
  const fatal = pgError('23505');
  const h = harness([{ writeError: fatal }]);
  await assert.rejects(() => runTransaction(h.pool, async (sql) => { await sql.query('WRITE'); }, h.options), (error) => error === fatal);
  assert.equal(count(h.events, ':release:clean'), 1);
  assert.equal(h.logs[0]?.sqlState, '23505');
  let attempts = 0;
  await assert.rejects(() => runTransaction({ connect: async () => { attempts++; throw pgError('55P03'); } }, async () => 1, h.options));
  assert.equal(attempts, 1);
  assert.equal(sqlStateOf({ code: 'private connection details' }), undefined);
});
