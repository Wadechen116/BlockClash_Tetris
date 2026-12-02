import { createHash, randomBytes, timingSafeEqual } from 'node:crypto';
import { Database, SqlConnection } from '../database';
import { ApiError } from '../errors';
import { claimRequest, leaseBackoff, LeaseOwner, leaseRequest, leasesEnabled, relinquishRequest } from './lease-contracts';

interface LeaseJob {
  match_id: string; attempt: number; next_attempt_at: Date; quarantined: boolean;
  worker_id: string | null; claim_request_id: string | null; claim_token_hash: string | null;
  lease_until: Date | null; terminal_worker_id: string | null; terminal_token_hash: string | null;
  usable?: boolean; match_expired?: boolean;
}
export interface LeaseMatch { match_id: string; state: string; expires_at: Date; registration: unknown;
  summary: unknown; summary_hash: string | null; input_log_hash: string | null; input_log: unknown }
type ClaimResponse = { matches: Record<string, unknown>[] };
const terminal = new Set(['settled', 'rejected', 'expired']);
const scanLimit = 32;
const tokenHash = (token: string): string => createHash('sha256').update(token, 'utf8').digest('hex');
function equalHash(hash: string | null, token: string): boolean {
  if (!hash || !/^[a-f0-9]{64}$/.test(hash)) return false;
  return timingSafeEqual(Buffer.from(hash, 'hex'), Buffer.from(tokenHash(token), 'hex'));
}
function expired(): ApiError { return new ApiError('claim_expired', 'Verifier claim is no longer usable.', 409); }
function busy(): ApiError { return new ApiError('verification_busy', 'Verifier coordination is busy. Retry the same request.', 503); }
export class LeaseMatchExpired extends ApiError {
  constructor() { super('claim_expired', 'Match deadline has passed.', 409); }
}

/** Caller finalization MUST hold match advisory lock + match row lock on this same SQL tx.
 * Other methods acquire locks in request/worker -> match advisory -> match row -> job order. */
export class VerifierLeases {
  private cursor?: { next: string; created: string; id: string };
  constructor(private readonly database: Database) {}
  private requireEnabled(): void {
    if (!leasesEnabled()) throw new ApiError('leases_disabled', 'Verifier lease mode is disabled.', 503);
  }
  private async tryAdvisory(sql: SqlConnection, value: string): Promise<boolean> {
    return (await sql.query('SELECT pg_try_advisory_xact_lock(hashtextextended($1,0)) AS acquired', [value])).rows[0]?.acquired === true;
  }
  private async tryMatch(sql: SqlConnection, matchId: string): Promise<LeaseMatch | undefined> {
    if (!await this.tryAdvisory(sql, `match:${matchId.toLowerCase()}`)) return undefined;
    return (await sql.query('SELECT * FROM p2p_matches WHERE match_id=$1 FOR UPDATE SKIP LOCKED', [matchId])).rows[0] as LeaseMatch | undefined;
  }
  private async job(sql: SqlConnection, matchId: string): Promise<LeaseJob | undefined> {
    return (await sql.query(`SELECT j.*,j.lease_until>clock_timestamp() AND m.expires_at>clock_timestamp() AS usable,
      m.expires_at<=clock_timestamp() AS match_expired FROM p2p_verifier_jobs j JOIN p2p_matches m USING(match_id)
      WHERE j.match_id=$1 FOR UPDATE OF j`, [matchId])).rows[0] as LeaseJob | undefined;
  }
  private owns(job: LeaseJob | undefined, owner: LeaseOwner): boolean {
    return !!job && job.worker_id === owner.workerId && !job.quarantined && job.usable === true && equalHash(job.claim_token_hash, owner.claimToken);
  }
  private async cleanup(sql: SqlConnection): Promise<void> {
    // SKIP LOCKED plus LIMIT bounds retention maintenance and never waits for another worker.
    for (const table of ['p2p_verifier_claim_requests', 'p2p_verifier_relinquishments']) {
      await sql.query(`DELETE FROM ${table} WHERE ctid IN
        (SELECT ctid FROM ${table} WHERE retain_until<=clock_timestamp() ORDER BY retain_until LIMIT 32 FOR UPDATE SKIP LOCKED)`);
    }
  }

  async claim(input: unknown, buildEntry: (sql: SqlConnection, match: LeaseMatch) => Promise<Record<string, unknown>>): Promise<ClaimResponse> {
    this.requireEnabled();
    const request = claimRequest(input);
    return this.database.transaction(async (sql) => {
      if (!await this.tryAdvisory(sql, `p2p-claim-request:${request.requestId}`)) throw busy();
      const prior = (await sql.query('SELECT worker_id,match_id,response FROM p2p_verifier_claim_requests WHERE request_id=$1', [request.requestId])).rows[0];
      if (prior) {
        if (prior.worker_id !== request.workerId) throw new ApiError('idempotency_conflict', 'Claim request ID belongs to another worker.', 409);
        if (!prior.match_id) return prior.response as ClaimResponse;
        const match = await this.tryMatch(sql, prior.match_id);
        if (!match) throw busy();
        const job = await this.job(sql, prior.match_id);
        const entry = (prior.response as ClaimResponse).matches[0];
        if (terminal.has(match.state) || !entry || !this.owns(job, { workerId: request.workerId, claimToken: String(entry.claimToken) })
            || job!.claim_request_id !== request.requestId) throw expired();
        return prior.response as ClaimResponse;
      }
      if (!await this.tryAdvisory(sql, `p2p-verifier-worker:${request.workerId}`)) throw busy();
      const held = await sql.query(`SELECT j.match_id FROM p2p_verifier_jobs j JOIN p2p_matches m USING(match_id)
        WHERE j.worker_id=$1 AND j.lease_until>clock_timestamp() AND m.expires_at>clock_timestamp()
          AND m.state='pending_verification' AND NOT j.quarantined LIMIT 1`, [request.workerId]);
      if (held.rowCount) throw new ApiError('worker_busy', 'Worker already owns a live verification claim.', 409);
      await this.cleanup(sql);
      const candidates = () => sql.query(`SELECT m.match_id,
        COALESCE(j.next_attempt_at,m.created_at)::text AS next_cursor,m.created_at::text AS created_cursor
        FROM p2p_matches m LEFT JOIN p2p_verifier_jobs j USING(match_id)
        WHERE m.state='pending_verification' AND m.finalized_at IS NULL AND m.expires_at>clock_timestamp()
          AND NOT COALESCE(j.quarantined,false)
          AND (j.lease_until IS NULL OR j.lease_until<=clock_timestamp())
          AND (COALESCE(j.next_attempt_at,m.created_at)<=clock_timestamp() OR j.lease_until<=clock_timestamp())
          AND ($1::timestamptz IS NULL OR (COALESCE(j.next_attempt_at,m.created_at),m.created_at,m.match_id)>($1::timestamptz,$2::timestamptz,$3::varchar))
        ORDER BY COALESCE(j.next_attempt_at,m.created_at),m.created_at,m.match_id LIMIT 32`,
      [this.cursor?.next ?? null, this.cursor?.created ?? null, this.cursor?.id ?? null]);
      let rows = (await candidates()).rows;
      if (!rows.length && this.cursor) { this.cursor = undefined; rows = (await candidates()).rows; }
      for (const candidate of rows.slice(0, scanLimit)) {
        this.cursor = { next: candidate.next_cursor, created: candidate.created_cursor, id: candidate.match_id };
        const match = await this.tryMatch(sql, candidate.match_id);
        if (!match || match.state !== 'pending_verification') continue;
        if (!(await sql.query('SELECT 1 FROM p2p_matches WHERE match_id=$1 AND expires_at>clock_timestamp()', [match.match_id])).rowCount) continue;
        await sql.query('INSERT INTO p2p_verifier_jobs(match_id,next_attempt_at) VALUES($1,clock_timestamp()) ON CONFLICT(match_id) DO NOTHING', [match.match_id]);
        let job = (await this.job(sql, match.match_id))!;
        if (job.quarantined || job.usable) continue;
        if (job.worker_id) {
          // Anchor timeout backoff to the old lease boundary, not to discovery/poll frequency.
          await sql.query(`UPDATE p2p_verifier_jobs SET next_attempt_at=lease_until+$2*interval '1 second',
            quarantined=(attempt>=8),worker_id=NULL,claim_request_id=NULL,claim_token_hash=NULL,lease_until=NULL WHERE match_id=$1`,
          [match.match_id, leaseBackoff(job.attempt)]);
          job = (await this.job(sql, match.match_id))!;
        }
        if (job.quarantined || job.attempt >= 8) continue;
        if (!(await sql.query('SELECT 1 FROM p2p_verifier_jobs WHERE match_id=$1 AND next_attempt_at<=clock_timestamp()', [match.match_id])).rowCount) continue;
        const token = randomBytes(32).toString('base64url');
        const assigned = (await sql.query(`UPDATE p2p_verifier_jobs SET attempt=attempt+1,worker_id=$2,claim_request_id=$3,
          claim_token_hash=$4,lease_until=LEAST(clock_timestamp()+interval '60 seconds',(SELECT expires_at FROM p2p_matches WHERE match_id=$1))
          WHERE match_id=$1 AND (SELECT expires_at FROM p2p_matches WHERE match_id=$1)>clock_timestamp()
          RETURNING attempt,extract(epoch FROM lease_until)::double precision AS lease_epoch`,
        [match.match_id, request.workerId, request.requestId, tokenHash(token)])).rows[0];
        if (!assigned) continue;
        const entry = { ...await buildEntry(sql, match), ...request, claimToken: token,
          leaseUntil: Math.floor(Number(assigned.lease_epoch)), attempt: assigned.attempt };
        const response = { matches: [entry] };
        await sql.query('INSERT INTO p2p_verifier_claim_requests(request_id,worker_id,match_id,response) VALUES($1,$2,$3,$4::jsonb)',
          [request.requestId, request.workerId, match.match_id, JSON.stringify(response)]);
        return response;
      }
      if (rows.length < scanLimit) this.cursor = undefined;
      const response = { matches: [] };
      await sql.query('INSERT INTO p2p_verifier_claim_requests(request_id,worker_id,response) VALUES($1,$2,$3::jsonb)',
        [request.requestId, request.workerId, JSON.stringify(response)]);
      return response;
    });
  }

  async renew(input: unknown): Promise<unknown> {
    this.requireEnabled(); const request = leaseRequest(input);
    return this.database.transaction(async (sql) => {
      const match = await this.tryMatch(sql, request.matchId);
      if (!match) {
        if (!(await sql.query('SELECT 1 FROM p2p_matches WHERE match_id=$1', [request.matchId])).rowCount) throw new ApiError('match_not_found', 'Match does not exist.', 404);
        throw busy();
      }
      const job = await this.job(sql, request.matchId);
      if (match.state !== 'pending_verification' || !this.owns(job, request)) throw expired();
      const row = (await sql.query(`UPDATE p2p_verifier_jobs SET lease_until=LEAST(
        GREATEST(lease_until,clock_timestamp()+interval '60 seconds'),(SELECT expires_at FROM p2p_matches WHERE match_id=$1))
        WHERE match_id=$1 AND lease_until>clock_timestamp() RETURNING extract(epoch FROM lease_until)::double precision AS lease_epoch`, [request.matchId])).rows[0];
      if (!row) throw expired();
      return { matchId: request.matchId, leaseUntil: Math.floor(Number(row.lease_epoch)) };
    });
  }

  async relinquish(input: unknown): Promise<unknown> {
    this.requireEnabled(); const request = relinquishRequest(input); const hash = tokenHash(request.claimToken);
    return this.database.transaction(async (sql) => {
      const match = await this.tryMatch(sql, request.matchId);
      if (!match) {
        if (!(await sql.query('SELECT 1 FROM p2p_matches WHERE match_id=$1', [request.matchId])).rowCount) throw new ApiError('match_not_found', 'Match does not exist.', 404);
        throw busy();
      }
      const prior = (await sql.query('SELECT * FROM p2p_verifier_relinquishments WHERE token_hash=$1', [hash])).rows[0];
      if (prior) {
        if (prior.worker_id !== request.workerId || prior.match_id !== request.matchId) throw expired();
        if (prior.reason !== request.reason) throw new ApiError('idempotency_conflict', 'Relinquish reason is immutable.', 409);
        return prior.response;
      }
      const job = await this.job(sql, request.matchId);
      if (match.state !== 'pending_verification' || !this.owns(job, request)) throw expired();
      const row = (await sql.query(`UPDATE p2p_verifier_jobs SET next_attempt_at=clock_timestamp()+$2*interval '1 second',
        quarantined=(attempt>=8),worker_id=NULL,claim_request_id=NULL,claim_token_hash=NULL,lease_until=NULL
        WHERE match_id=$1 AND lease_until>clock_timestamp()
          AND (SELECT expires_at FROM p2p_matches WHERE match_id=$1)>clock_timestamp()
        RETURNING extract(epoch FROM next_attempt_at)::double precision AS next_epoch,quarantined`,
      [request.matchId, leaseBackoff(job!.attempt)])).rows[0];
      if (!row) throw expired();
      const response = { matchId: request.matchId, state: 'pending_verification', nextAttemptAt: Math.floor(Number(row.next_epoch)), quarantined: row.quarantined };
      await sql.query('INSERT INTO p2p_verifier_relinquishments(token_hash,match_id,worker_id,reason,response) VALUES($1,$2,$3,$4,$5::jsonb)',
        [hash, request.matchId, request.workerId, request.reason, JSON.stringify(response)]);
      return response;
    });
  }

  async assertFinalization(sql: SqlConnection, matchId: string, state: string, owner?: LeaseOwner): Promise<void> {
    const job = await this.job(sql, matchId);
    // A pre-upgrade, never-claimed terminal result may be recovered read-only after a flag
    // rollout. The caller still compares the complete stored semantic verdict before return.
    if (!job?.attempt && !owner && (state === 'settled' || state === 'rejected')) return;
    // An operational flag rollback must not turn already-leased matches back into tokenless work.
    if (!leasesEnabled() && !job?.attempt) { if (owner) throw expired(); return; }
    if (!owner) throw new ApiError('claim_required', 'Verifier claim ownership is required.', 409);
    if (terminal.has(state)) {
      if (job?.terminal_worker_id !== owner.workerId || !equalHash(job?.terminal_token_hash ?? null, owner.claimToken)) throw expired();
      return;
    }
    // job() is the final SQL observation: it reads ownership, token hash, lease and immutable
    // match deadline together with DB clock. Never reuse its usable bit after another query.
    if (job?.match_expired) throw new LeaseMatchExpired();
    if (state !== 'pending_verification' || !this.owns(job, owner)) throw expired();
  }
  async finalized(sql: SqlConnection, matchId: string, owner?: LeaseOwner): Promise<void> {
    if (!owner) return;
    await sql.query(`UPDATE p2p_verifier_jobs SET terminal_worker_id=$2,terminal_token_hash=$3,
      worker_id=NULL,claim_request_id=NULL,claim_token_hash=NULL,lease_until=NULL WHERE match_id=$1`,
    [matchId, owner.workerId, tokenHash(owner.claimToken)]);
  }
  async stats(): Promise<{ quarantined: number }> {
    const row = (await this.database.query(`SELECT count(*)::int AS n FROM p2p_verifier_jobs j JOIN p2p_matches m USING(match_id)
      WHERE m.state='pending_verification' AND m.expires_at>clock_timestamp()
      AND (j.quarantined OR (j.attempt>=8 AND j.lease_until<=clock_timestamp()))`)).rows[0];
    return { quarantined: Number(row?.n ?? 0) };
  }
}
