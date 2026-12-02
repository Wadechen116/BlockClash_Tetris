import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { Database, SqlConnection } from '../src/database';
import type { EconomyService } from '../src/economy.service';
import { P2pService } from '../src/p2p/p2p.service';

interface Reservation { player_id: string; sku: string; slot: number; uses: number; consumed: number | null; finalized_at: Date | null }
interface RecordState {
  match_id: string; state: string; expires_at: Date; start_deadline: Date | null;
  finalized_at: Date | null; terminal_response: unknown; reservations: Reservation[]; refunded: number;
  expires_at_cursor?: string;
}
function match(id: string, extra: Partial<RecordState> = {}): RecordState {
  return { match_id: id, state: 'ready', expires_at: new Date(Date.now() - 10000), start_deadline: null,
    finalized_at: null, terminal_response: null, refunded: 0,
    reservations: [{ player_id: 'player-z', sku: 'item_haste', slot: 0, uses: 2, consumed: null, finalized_at: null }], ...extra };
}
const ACTIVE = new Set(['registered', 'ready', 'pending_peer', 'pending_verification']);
function timestampMicros(value: Date | string): bigint {
  if (value instanceof Date) return BigInt(value.getTime()) * 1000n;
  const fraction = /\.(\d+)/.exec(value)?.[1] ?? '';
  return BigInt(new Date(value).getTime()) * 1000n + BigInt((fraction + '000000').slice(3, 6));
}

/**
 * A deliberately small transactional fake: mutations are local until commit and discarded on
 * failure. It models advisory/row busy conditions and captures SQL order, not PostgreSQL itself.
 */
class RefundDatabase {
  readonly rows = new Map<string, RecordState>();
  readonly advisory = new Set<string>();
  readonly rowBusy = new Set<string>();
  readonly failures = new Map<string, unknown>();
  readonly commits: string[] = [];
  readonly rollbacks: string[] = [];
  readonly calls: { tx: number | null; sql: string; values: unknown[] }[] = [];
  private nextTx = 0;
  constructor(records: RecordState[]) { records.forEach((record) => this.rows.set(record.match_id, structuredClone(record))); }
  service(): P2pService { return new P2pService(this as unknown as Database, {} as EconomyService); }

  async query(sql: string, values: unknown[] = []) {
    this.calls.push({ tx: null, sql, values });
    assert.match(sql, /^SELECT match_id,expires_at::text AS expires_at_cursor FROM p2p_matches/);
    assert.match(sql, /finalized_at IS NULL/);
    assert.match(sql, /state IN \('registered','ready','pending_peer','pending_verification'\)/);
    assert.match(sql, /expires_at<=now\(\).*state='registered' AND start_deadline<=now\(\)/s);
    assert.match(sql, /ORDER BY expires_at,match_id LIMIT 50$/);
    assert.doesNotMatch(sql, /FOR UPDATE/); // Never lock candidate rows before advisory locks.
    const [cursorText, cursorId] = values as [string | null, string | null];
    const now = Date.now();
    const rows = [...this.rows.values()].filter((row) => !row.finalized_at && ACTIVE.has(row.state)
      && (row.expires_at.getTime() <= now || (row.state === 'registered' && !!row.start_deadline && row.start_deadline.getTime() <= now))
      && (!cursorText || timestampMicros(row.expires_at_cursor ?? row.expires_at) > timestampMicros(cursorText)
        || (timestampMicros(row.expires_at_cursor ?? row.expires_at) === timestampMicros(cursorText) && row.match_id > cursorId!)))
      .sort((a, b) => {
        const one = timestampMicros(a.expires_at_cursor ?? a.expires_at), two = timestampMicros(b.expires_at_cursor ?? b.expires_at);
        return one < two ? -1 : one > two ? 1 : a.match_id < b.match_id ? -1 : a.match_id > b.match_id ? 1 : 0;
      })
      .slice(0, 50).map((row) => ({ match_id: row.match_id, expires_at_cursor: row.expires_at_cursor ?? row.expires_at.toISOString() }));
    return { rows, rowCount: rows.length };
  }

  async transaction<T>(work: (sql: SqlConnection) => Promise<T>): Promise<T> {
    const tx = ++this.nextTx;
    let held: string | undefined, local: RecordState | undefined;
    const query = async (sql: string, values: unknown[] = []): Promise<any> => {
      this.calls.push({ tx, sql, values });
      if (sql.startsWith('SELECT pg_try_advisory_xact_lock')) {
        const id = String(values[0]).slice('match:'.length);
        if (this.advisory.has(id)) return { rows: [{ acquired: false }], rowCount: 1 };
        this.advisory.add(id); held = id;
        const existing = this.rows.get(id);
        if (existing) local = structuredClone(existing);
        return { rows: [{ acquired: true }], rowCount: 1 };
      }
      if (sql.startsWith('SELECT * FROM p2p_matches')) {
        assert.equal(values[0], held);
        assert.match(sql, /FOR UPDATE SKIP LOCKED$/);
        return { rows: local && !this.rowBusy.has(held!) ? [local] : [], rowCount: local ? 1 : 0 };
      }
      assert.ok(local && held, 'Row/account/refund queries must follow advisory acquisition.');
      if (sql.startsWith('SELECT player_id,slot,session_pub_key')) {
        return { rows: [{ player_id: 'player-z', slot: 0 }, { player_id: 'player-a', slot: 1 }], rowCount: 2 };
      }
      if (sql.startsWith('SELECT id FROM accounts')) return { rows: [{ id: values[0] }], rowCount: 1 };
      if (sql.startsWith('SELECT * FROM p2p_reservations')) return { rows: local.reservations.filter((entry) => !entry.finalized_at), rowCount: local.reservations.length };
      if (sql.startsWith("SELECT set_config('tetris.inventory_context'")) return { rows: [], rowCount: 1 };
      if (sql.startsWith('INSERT INTO inventory')) { local.refunded += Number(values[2]); return { rows: [], rowCount: 1 }; }
      if (sql.startsWith('UPDATE p2p_reservations')) {
        const row = local.reservations.find((entry) => entry.player_id === values[1] && entry.slot === values[2])!;
        row.consumed = Number(values[3]); row.finalized_at = new Date();
        return { rows: [], rowCount: 1 };
      }
      if (sql.startsWith("UPDATE p2p_matches SET state='expired'")) {
        if (this.failures.has(held)) throw this.failures.get(held);
        local.state = 'expired'; local.finalized_at = new Date(); local.terminal_response = JSON.parse(String(values[1]));
        return { rows: [], rowCount: 1 };
      }
      throw new Error('Fake received unexpected SQL.');
    };
    try {
      const result = await work({ query } as SqlConnection);
      if (local && held) { this.rows.set(held, local); this.commits.push(held); }
      return result;
    } catch (error) {
      if (held) this.rollbacks.push(held);
      throw error;
    } finally { if (held) this.advisory.delete(held); }
  }
}

test('a failed refund rolls back entirely, later candidates still complete, and retries never double-refund', async (t) => {
  const database = new RefundDatabase([match('match-fail-0001'), match('match-good-0002')]);
  const secret = 'secret-token-postgresql-password';
  database.failures.set('match-fail-0001', Object.assign(new Error(secret), {
    code: '40001', detail: `SQL contains ${secret}`, query: `UPDATE inventory '${secret}'`, connectionString: secret,
  }));
  const logs: string[] = [];
  t.mock.method(console, 'error', (...values: unknown[]) => logs.push(values.join(' ')));
  const service = database.service();
  assert.deepEqual(await service.sweepExpired(), { expired: 1 });
  const failed = database.rows.get('match-fail-0001')!;
  assert.equal(failed.refunded, 0);
  assert.equal(failed.finalized_at, null);
  assert.equal(failed.reservations[0]!.finalized_at, null);
  assert.equal(database.rows.get('match-good-0002')!.refunded, 2);
  assert.deepEqual(database.rollbacks, ['match-fail-0001']);
  assert.equal(logs.length, 1);
  assert.deepEqual(JSON.parse(logs[0]!), { event: 'p2p_expiry_candidate_failed', matchId: 'match-fail-0001', sqlstate: '40001' });
  assert.ok(!logs.join('').includes(secret));
  database.failures.clear();
  assert.deepEqual(await service.sweepExpired(), { expired: 1 });
  assert.deepEqual(await service.sweepExpired(), { expired: 0 });
  assert.equal(database.rows.get('match-fail-0001')!.refunded, 2);
  assert.equal(database.rows.get('match-good-0002')!.refunded, 2);
});

test('sweep lock order is try advisory, match row, sorted accounts, then atomic refund/finalization', async () => {
  const database = new RefundDatabase([match('match-lock-0001')]);
  await database.service().sweepExpired();
  const tx = database.calls.filter((call) => call.tx !== null);
  assert.match(tx[0]!.sql, /^SELECT pg_try_advisory_xact_lock/);
  assert.match(tx[1]!.sql, /^SELECT \* FROM p2p_matches.*FOR UPDATE SKIP LOCKED$/);
  const accountCalls = tx.filter((call) => call.sql.startsWith('SELECT id FROM accounts'));
  assert.deepEqual(accountCalls.map((call) => call.values[0]), ['player-a', 'player-z']);
  assert.ok(tx.indexOf(accountCalls[0]!) > 1);
  assert.ok(tx.findIndex((call) => call.sql.startsWith('INSERT INTO inventory')) > tx.indexOf(accountCalls[1]!));
  const contextIndex = tx.findIndex((call) => call.sql.startsWith("SELECT set_config('tetris.inventory_context'"));
  assert.ok(contextIndex > tx.indexOf(accountCalls[1]!));
  assert.ok(contextIndex < tx.findIndex((call) => call.sql.startsWith('INSERT INTO inventory')));
  assert.deepEqual(JSON.parse(String(tx[contextIndex]!.values[0])), { reason: 'p2p.refund_expired', reference: 'match-lock-0001',
    details: { playerId: 'player-z', sku: 'item_haste', slot: 0, reservedUses: 2, consumedUses: 0 } });
  assert.match(tx.at(-1)!.sql, /^UPDATE p2p_matches SET state='expired'/);
});

test('busy advisory/row candidates are skipped without blocking later refunds and stay retriable', async () => {
  const database = new RefundDatabase([match('match-advisory-busy'), match('match-row-busy-01'), match('match-success-01')]);
  database.advisory.add('match-advisory-busy'); database.rowBusy.add('match-row-busy-01');
  const service = database.service();
  assert.deepEqual(await service.sweepExpired(), { expired: 1 });
  assert.equal(database.rows.get('match-advisory-busy')!.finalized_at, null);
  assert.equal(database.rows.get('match-row-busy-01')!.finalized_at, null);
  assert.equal(database.calls.some((call) => call.sql.startsWith('SELECT * FROM p2p_matches') && call.values[0] === 'match-advisory-busy'), false);
  database.advisory.clear(); database.rowBusy.clear();
  assert.deepEqual(await service.sweepExpired(), { expired: 2 });
});

test('separate workers share match exclusion and finalize stale candidate snapshots at most once', async () => {
  const database = new RefundDatabase([match('match-worker-0001'), match('match-worker-0002')]);
  const [one, two] = await Promise.all([database.service().sweepExpired(), database.service().sweepExpired()]);
  assert.equal(one.expired + two.expired, 2);
  for (const row of database.rows.values()) assert.equal(row.refunded, 2);
  assert.deepEqual(await database.service().sweepExpired(), { expired: 0 });
});

test('overlapping calls on one worker do not launch another sweep', async () => {
  const database = new RefundDatabase([match('match-single-worker')]);
  const service = database.service();
  const results = await Promise.all([service.sweepExpired(), service.sweepExpired()]);
  assert.deepEqual(results.map((result) => result.expired).sort(), [0, 1]);
  assert.equal(database.calls.filter((call) => call.tx === null).length, 1);
  assert.equal(database.rows.get('match-single-worker')!.refunded, 2);
});

test('a failed candidate query releases the local sweep guard for the next run', async (t) => {
  const database = new RefundDatabase([match('match-query-retry')]);
  const original = database.query.bind(database);
  let calls = 0;
  t.mock.method(database, 'query', async (sql: string, values?: unknown[]) => {
    if (!calls++) throw Object.assign(new Error('database password must not be logged'), { code: '08006' });
    return original(sql, values);
  });
  const service = database.service();
  await assert.rejects(service.sweepExpired());
  assert.deepEqual(await service.sweepExpired(), { expired: 1 });
});

test('soft monotonic budget stops only between transactions and resumes from the last attempted candidate', async (t) => {
  const database = new RefundDatabase([match('match-budget-0001'), match('match-budget-0002'), match('match-budget-0003')]);
  let clockCalls = 0;
  t.mock.method(performance, 'now', () => ++clockCalls <= 2 ? 0 : 25001);
  const service = database.service();
  assert.deepEqual(await service.sweepExpired(), { expired: 1 });
  assert.equal(database.commits.length, 1);
  assert.deepEqual(await service.sweepExpired(), { expired: 2 });
  for (const row of database.rows.values()) assert.equal(row.refunded, 2);
});

test('candidate filters include overdue start deadline only for registered matches and exclude terminal/future rows', async () => {
  const future = new Date(Date.now() + 100000);
  const past = new Date(Date.now() - 1000);
  const database = new RefundDatabase([
    match('match-start-overdue', { state: 'registered', expires_at: future, start_deadline: past }),
    match('match-ready-future', { state: 'ready', expires_at: future, start_deadline: past }),
    match('match-terminal-01', { state: 'settled' }),
    match('match-finalized-01', { finalized_at: past }),
    match('match-future-0001', { expires_at: future }),
    match('match-overdue-001'),
  ]);
  assert.deepEqual(await database.service().sweepExpired(), { expired: 2 });
  assert.equal(database.rows.get('match-start-overdue')!.refunded, 2);
  assert.equal(database.rows.get('match-overdue-001')!.refunded, 2);
  for (const id of ['match-ready-future', 'match-terminal-01', 'match-finalized-01', 'match-future-0001']) assert.equal(database.rows.get(id)!.refunded, 0);
});

test('full microsecond cursor passes 50 poison rows at the same .123456 timestamp and wraps to retry', async (t) => {
  const expires = new Date('2020-01-02T03:04:05.123Z');
  const rawTimestamp = '2020-01-02 03:04:05.123456+00';
  const records = Array.from({ length: 51 }, (_, index) => match(`match-page-${String(index).padStart(4, '0')}`, { expires_at: expires, expires_at_cursor: rawTimestamp }));
  const database = new RefundDatabase(records);
  for (const row of records.slice(0, 50)) database.failures.set(row.match_id, { code: '55P03' });
  t.mock.method(console, 'error', () => undefined);
  const service = database.service();
  assert.deepEqual(await service.sweepExpired(), { expired: 0 });
  assert.equal(database.rollbacks.length, 50);
  assert.deepEqual(await service.sweepExpired(), { expired: 1 });
  const secondPage = database.calls.filter((call) => call.tx === null)[1]!;
  assert.equal(secondPage.values[0], rawTimestamp);
  assert.equal(secondPage.values[1], 'match-page-0049');
  assert.equal(database.rows.get('match-page-0050')!.refunded, 2);
  database.failures.clear();
  assert.deepEqual(await service.sweepExpired(), { expired: 50 });
  for (const row of database.rows.values()) assert.equal(row.refunded, 2);
});

test('unsafe SQLSTATE fields and error getters are not logged or evaluated', async (t) => {
  const database = new RefundDatabase([match('match-error-0001'), match('match-error-0002'), match('match-error-0003')]);
  const malicious = { message: 'credential-DO-NOT-LOG', code: 'postgresql://credential-DO-NOT-LOG' };
  let getterRead = false;
  const getter = { get code() { getterRead = true; throw new Error('getter-secret'); }, detail: 'private-query' };
  database.failures.set('match-error-0001', malicious); database.failures.set('match-error-0002', getter);
  const logs: string[] = [];
  t.mock.method(console, 'error', (...values: unknown[]) => logs.push(values.join(' ')));
  assert.deepEqual(await database.service().sweepExpired(), { expired: 1 });
  assert.equal(getterRead, false);
  assert.ok(logs.every((line) => !line.includes('credential') && !line.includes('secret') && !line.includes('query')));
  logs.forEach((line) => assert.deepEqual(Object.keys(JSON.parse(line)).sort(), ['event', 'matchId']));
});

test('a broken log sink cannot interrupt independent refunds', async (t) => {
  const database = new RefundDatabase([match('match-log-failure'), match('match-log-success')]);
  database.failures.set('match-log-failure', { code: '23514', detail: 'private database detail' });
  t.mock.method(console, 'error', () => { throw new Error('log sink closed'); });
  assert.deepEqual(await database.service().sweepExpired(), { expired: 1 });
  assert.equal(database.rows.get('match-log-failure')!.finalized_at, null);
  assert.equal(database.rows.get('match-log-success')!.refunded, 2);
});
