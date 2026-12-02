import { ApiError } from './errors';
import type { SqlConnection } from './database';

export const RETRYABLE_TRANSACTION_STATES = ['40P01', '40001', '55P03'] as const;
type RetryableState = typeof RETRYABLE_TRANSACTION_STATES[number];
type Phase = 'begin' | 'configure' | 'work' | 'commit';

export interface TransactionClient extends SqlConnection { release(error?: Error | boolean): void }
export interface TransactionPool { connect(): Promise<TransactionClient> }
export interface RetryEvent {
  event: 'database_transaction_retry' | 'database_transaction_exhausted' | 'database_transaction_failed';
  attempt: number;
  phase: Phase;
  sqlState?: string;
  rollbackConfirmed: boolean;
  delayMs?: number;
}
export interface TransactionOptions {
  /** Total attempts, including the first execution; restricted to 1–5. */
  maxAttempts?: number;
  /** Injectable only for deterministic tests; production uses bounded randomized backoff. */
  sleep?: (milliseconds: number) => Promise<void>;
  random?: () => number;
  log?: (event: RetryEvent) => void;
}

/** Safe for diagnostics: never exposes SQL, parameters, connection details or error text. */
export function sqlStateOf(error: unknown): string | undefined {
  if (!error || typeof error !== 'object') return undefined;
  const state = 'sqlState' in error ? error.sqlState : 'code' in error ? error.code : undefined;
  return typeof state === 'string' && /^[0-9A-Z]{5}$/.test(state) ? state : undefined;
}

export class TransactionBusyError extends ApiError {
  readonly retryAfterSeconds = 1;
  constructor(public readonly sqlState: RetryableState) {
    super('transaction_busy', 'Transaction contention prevented completion. Retry the same request identifier.', 503);
  }
}

/**
 * Runs a PostgreSQL transaction. The callback may execute SQL only through the supplied
 * connection, must await every query, and must propagate SQL errors. It may run again after
 * a confirmed rollback: do not send network requests, messages, file writes or other external
 * side effects from it. Compute stable request/idempotency identifiers before calling this.
 * A lost COMMIT response is an unknown outcome and is never automatically replayed here.
 */
export async function runTransaction<T>(pool: TransactionPool, work: (connection: SqlConnection) => Promise<T>,
  options: TransactionOptions = {}): Promise<T> {
  const maxAttempts = options.maxAttempts ?? 3;
  if (!Number.isInteger(maxAttempts) || maxAttempts < 1 || maxAttempts > 5) throw new Error('Invalid transaction attempt limit.');
  const sleep = options.sleep ?? ((ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms)));
  const random = options.random ?? Math.random;
  const log = options.log ?? ((event: RetryEvent) => console.warn(JSON.stringify(event)));
  for (let attempt = 1; attempt <= maxAttempts; attempt++) {
    // Failed acquisition has no transaction whose rollback can be confirmed; do not retry it.
    const connection = await pool.connect();
    let phase: Phase = 'begin';
    let failure: unknown;
    let rollbackConfirmed = false;
    let state: string | undefined;
    let mayRetry = false;
    let discard = false;
    try {
      await connection.query('BEGIN');
      phase = 'configure';
      await connection.query("SET LOCAL lock_timeout = '5s'");
      await connection.query("SET LOCAL statement_timeout = '10s'");
      phase = 'work';
      const value = await work(connection);
      phase = 'commit';
      const committed = await connection.query('COMMIT');
      // A swallowed SQL failure can turn COMMIT into ROLLBACK. Never report that as success.
      if (committed.command !== 'COMMIT') throw new ApiError('transaction_aborted', 'Transaction did not commit.', 503);
      return value;
    } catch (error) {
      failure = error;
      state = sqlStateOf(error);
      try {
        const rolledBack = await connection.query('ROLLBACK');
        rollbackConfirmed = rolledBack.command === 'ROLLBACK';
        if (!rollbackConfirmed) discard = true;
      } catch { discard = true; }
      const retryable = !(error instanceof ApiError)
        && RETRYABLE_TRANSACTION_STATES.some((candidate) => candidate === state);
      // Only an explicit PostgreSQL contention error AND acknowledged rollback permit retry.
      // A successful cleanup after an ambiguous COMMIT network error cannot disambiguate it.
      mayRetry = retryable && rollbackConfirmed;
      if (phase === 'commit' && !retryable) discard = true;
    } finally {
      // A failed rollback/ambiguous COMMIT client is destroyed instead of returned to the pool.
      connection.release(discard || undefined);
    }
    if (mayRetry && state) {
      if (attempt === maxAttempts) {
        log({ event: 'database_transaction_exhausted', attempt, phase, sqlState: state, rollbackConfirmed });
        throw new TransactionBusyError(state as RetryableState);
      }
      const baseMs = Math.min(200, 50 * 2 ** (attempt - 1));
      const sample = random();
      const fraction = Number.isFinite(sample) ? Math.max(0, Math.min(1, sample)) : 0.5;
      const delayMs = Math.round(baseMs * (0.5 + fraction * 0.5));
      log({ event: 'database_transaction_retry', attempt, phase, sqlState: state, rollbackConfirmed, delayMs });
      await sleep(delayMs);
      continue;
    }
    if (!(failure instanceof ApiError)) {
      log({ event: 'database_transaction_failed', attempt, phase, ...(state ? { sqlState: state } : {}), rollbackConfirmed });
    }
    throw failure;
  }
  throw new Error('Transaction attempt limit reached.');
}
