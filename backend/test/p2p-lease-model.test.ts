import 'reflect-metadata';
import { afterEach, test } from 'node:test';
import assert from 'node:assert/strict';
import { randomBytes, randomUUID } from 'node:crypto';
import type { Database, SqlConnection } from '../src/database';
import type { EconomyService } from '../src/economy.service';
import { P2pService } from '../src/p2p/p2p.service';
import { LeaseMatch, LeaseMatchExpired, VerifierLeases } from '../src/p2p/verifier-leases';

const priorFlag = process.env.P2P_VERIFIER_LEASES_ENABLED;
afterEach(() => {
  if (priorFlag === undefined) delete process.env.P2P_VERIFIER_LEASES_ENABLED;
  else process.env.P2P_VERIFIER_LEASES_ENABLED = priorFlag;
});
const result = (rows: any[] = []) => ({ rows, rowCount: rows.length });

/** Transactional SQL model for API decisions and rollback, NOT PostgreSQL/lock evidence.
 * The integration suite separately exercises actual PostgreSQL when explicitly configured. */
class LeaseDatabase {
  now = Date.UTC(2026, 11, 2);
  matches = new Map<string, any>(); jobs = new Map<string, any>(); claims = new Map<string, any>(); releases = new Map<string, any>();
  busy = new Set<string>(); rowBusy = new Set<string>();
  calls: { sql: string; values: unknown[] }[] = [];
  private tail: Promise<void> = Promise.resolve();
  add(id = `lease-${randomUUID()}`, remaining = 1800000) {
    this.matches.set(id, { match_id: id, state: 'pending_verification', expires_at: new Date(this.now + remaining),
      created_at: new Date(this.now), registration: { matchId: id }, finalized_at: null, summary: {}, summary_hash: 'a'.repeat(64), input_log_hash: 'b'.repeat(64), input_log: [] });
    return id;
  }
  async transaction<T>(work: (sql: SqlConnection) => Promise<T>): Promise<T> {
    let release!: () => void;
    const previous = this.tail;
    this.tail = new Promise<void>((resolve) => { release = resolve; });
    await previous;
    const saved = structuredClone([this.matches, this.jobs, this.claims, this.releases]);
    try { return await work(this as unknown as SqlConnection); }
    catch (error) { [this.matches, this.jobs, this.claims, this.releases] = saved; throw error; }
    finally { release(); }
  }
  async query(sql: string, values: unknown[] = []): Promise<any> {
    this.calls.push({ sql, values });
    const id = String(values[0]);
    const match = this.matches.get(id);
    const job = this.jobs.get(id);
    if (sql.startsWith('SELECT pg_try_advisory')) return result([{ acquired: !this.busy.has(id) }]);
    if (sql.startsWith('SELECT pg_advisory')) return result();
    if (sql.startsWith('SELECT * FROM p2p_matches')) return result(match && !this.rowBusy.has(id) ? [structuredClone(match)] : []);
    if (sql.startsWith('SELECT worker_id,match_id,response')) return result(this.claims.has(id) ? [structuredClone(this.claims.get(id))] : []);
    if (sql.startsWith('SELECT j.*')) return result(job ? [{ ...structuredClone(job), usable: !!job.lease_until && job.lease_until.getTime() > this.now && match.expires_at.getTime() > this.now, match_expired: match.expires_at.getTime() <= this.now }] : []);
    if (sql.startsWith('SELECT j.match_id')) return result([...this.jobs.values()].filter((row) => row.worker_id === values[0] && row.lease_until?.getTime() > this.now
      && this.matches.get(row.match_id)?.state === 'pending_verification' && this.matches.get(row.match_id).expires_at.getTime() > this.now && !row.quarantined).slice(0, 1));
    if (sql.startsWith('DELETE FROM p2p_verifier_')) {
      const table = sql.includes('claim_requests') ? this.claims : this.releases;
      [...table].filter(([, row]) => row.retained <= this.now).slice(0, 32).forEach(([key]) => table.delete(key));
      return result();
    }
    if (sql.startsWith('SELECT m.match_id,')) {
      const cursor = values[0] ? [new Date(String(values[0])).getTime(), new Date(String(values[1])).getTime(), String(values[2])] : undefined;
      const rows = [...this.matches.values()].map((m) => ({ m, j: this.jobs.get(m.match_id) })).filter(({ m, j }) => m.state === 'pending_verification' && !m.finalized_at
        && m.expires_at.getTime() > this.now && !j?.quarantined && (!j?.lease_until || j.lease_until.getTime() <= this.now)
        && ((j?.next_attempt_at?.getTime() ?? m.created_at.getTime()) <= this.now || j?.lease_until?.getTime() <= this.now))
        .map(({ m, j }) => ({ match_id: m.match_id, next_cursor: (j?.next_attempt_at ?? m.created_at).toISOString(), created_cursor: m.created_at.toISOString() }))
        .sort((a, b) => a.next_cursor.localeCompare(b.next_cursor) || a.created_cursor.localeCompare(b.created_cursor) || a.match_id.localeCompare(b.match_id))
        .filter((row) => !cursor || new Date(row.next_cursor).getTime() > cursor[0]!
          || (new Date(row.next_cursor).getTime() === cursor[0] && (new Date(row.created_cursor).getTime() > cursor[1]!
          || (new Date(row.created_cursor).getTime() === cursor[1] && row.match_id > cursor[2]!))));
      return result(rows.slice(0, 32));
    }
    if (sql.startsWith('SELECT 1 FROM p2p_matches')) return result(match && (!sql.includes('expires_at>') || match.expires_at.getTime() > this.now) ? [{}] : []);
    if (sql.startsWith('INSERT INTO p2p_verifier_jobs')) {
      if (!job) this.jobs.set(id, { match_id: id, attempt: 0, next_attempt_at: new Date(this.now), quarantined: false,
        worker_id: null, claim_request_id: null, claim_token_hash: null, lease_until: null, terminal_worker_id: null, terminal_token_hash: null });
      return result();
    }
    if (sql.startsWith('SELECT 1 FROM p2p_verifier_jobs')) return result(job.next_attempt_at.getTime() <= this.now ? [{}] : []);
    if (sql.startsWith('UPDATE p2p_verifier_jobs SET attempt=')) {
      if (match.expires_at.getTime() <= this.now) return result();
      Object.assign(job, { attempt: job.attempt + 1, worker_id: values[1], claim_request_id: values[2], claim_token_hash: values[3], lease_until: new Date(Math.min(this.now + 60000, match.expires_at.getTime())) });
      return result([{ attempt: job.attempt, lease_epoch: job.lease_until.getTime() / 1000 }]);
    }
    if (sql.startsWith('UPDATE p2p_verifier_jobs SET next_attempt_at=')) {
      const timeout = sql.includes('next_attempt_at=lease_until+');
      if (!timeout && (!job.lease_until || job.lease_until.getTime() <= this.now || match.expires_at.getTime() <= this.now)) return result();
      const due = (timeout ? job.lease_until.getTime() : this.now) + Number(values[1]) * 1000;
      Object.assign(job, { next_attempt_at: new Date(due), quarantined: job.attempt >= 8, worker_id: null, claim_request_id: null, claim_token_hash: null, lease_until: null });
      return result([{ next_epoch: due / 1000, quarantined: job.quarantined }]);
    }
    if (sql.startsWith('UPDATE p2p_verifier_jobs SET lease_until=')) {
      if (!job.lease_until || job.lease_until.getTime() <= this.now) return result();
      job.lease_until = new Date(Math.min(Math.max(job.lease_until.getTime(), this.now + 60000), match.expires_at.getTime()));
      return result([{ lease_epoch: job.lease_until.getTime() / 1000 }]);
    }
    if (sql.startsWith('INSERT INTO p2p_verifier_claim_requests')) {
      const nonempty = values.length === 4;
      this.claims.set(id, { worker_id: values[1], match_id: nonempty ? values[2] : null, response: JSON.parse(String(values[nonempty ? 3 : 2])), retained: this.now + 86400000 });
      return result();
    }
    if (sql.startsWith('SELECT * FROM p2p_verifier_relinquishments')) return result(this.releases.has(id) ? [structuredClone(this.releases.get(id))] : []);
    if (sql.startsWith('INSERT INTO p2p_verifier_relinquishments')) {
      this.releases.set(id, { match_id: values[1], worker_id: values[2], reason: values[3], response: JSON.parse(String(values[4])), retained: this.now + 86400000 }); return result();
    }
    if (sql.startsWith('SELECT expires_at<=')) return result([{ expired: match.expires_at.getTime() <= this.now }]);
    if (sql.startsWith('UPDATE p2p_verifier_jobs SET terminal_worker_id=')) {
      Object.assign(job, { terminal_worker_id: values[1], terminal_token_hash: values[2], worker_id: null, claim_request_id: null, claim_token_hash: null, lease_until: null }); return result();
    }
    if (sql.startsWith('SELECT count(*)::int AS n FROM p2p_verifier_jobs')) return result([{ n: [...this.jobs.values()].filter((row) => this.matches.get(row.match_id).state === 'pending_verification'
      && this.matches.get(row.match_id).expires_at.getTime() > this.now && (row.quarantined || (row.attempt >= 8 && row.lease_until?.getTime() <= this.now))).length }]);
    if (sql.startsWith("UPDATE p2p_matches SET state='expired'")) { match.state = 'expired'; match.terminal_response = JSON.parse(String(values[1])); return result(); }
    throw new Error(`Unmodeled SQL: ${sql.slice(0, 70)}`);
  }
  leases() { return new VerifierLeases(this as unknown as Database); }
}
const build = async (_sql: SqlConnection, match: LeaseMatch) => ({ registration: match.registration, rules: {}, summary: {},
  summaryHash: 'a'.repeat(64), inputLogHash: 'b'.repeat(64), inputLog: [], tickets: [], signatures: [], expiresAt: Math.floor(match.expires_at.getTime() / 1000) });
const claim = (leases: VerifierLeases, workerId = randomUUID(), requestId = randomUUID()) => leases.claim({ workerId, requestId }, build);
const owner = (entry: any) => ({ matchId: entry.registration.matchId, workerId: entry.workerId, claimToken: entry.claimToken });
const code = (expected: string) => (error: any) => error.code === expected;
function enabled() { process.env.P2P_VERIFIER_LEASES_ENABLED = 'true'; }

test('uncertain nonempty claims replay exactly; empty claims never acquire newly arrived work', async () => {
  enabled(); const db = new LeaseDatabase(); const leases = db.leases();
  const emptyRequest = { workerId: randomUUID(), requestId: randomUUID() };
  assert.deepEqual(await leases.claim(emptyRequest, build), { matches: [] });
  db.add(); assert.deepEqual(await leases.claim(emptyRequest, build), { matches: [] });
  const request = { workerId: randomUUID(), requestId: randomUUID() };
  const first = await leases.claim(request, build), retry = await leases.claim(request, async () => { throw new Error('Must not rebuild a snapshot'); });
  assert.deepEqual(first, retry); assert.equal(first.matches.length, 1);
  assert.match(String(first.matches[0]!.claimToken), /^[A-Za-z0-9_-]{43}$/);
  assert.equal(db.jobs.values().next().value.attempt, 1);
  await assert.rejects(leases.claim({ ...request, workerId: randomUUID() }, build), code('idempotency_conflict'));
});
test('worker busy and competing workers never allocate a second live ownership', async () => {
  enabled(); const db = new LeaseDatabase(); db.add(); db.add(); const leases = db.leases();
  const first = (await claim(leases)).matches[0]!;
  await assert.rejects(claim(leases, String(first.workerId)), code('worker_busy'));
  const second = (await claim(leases)).matches[0]!;
  assert.notEqual((first.registration as any).matchId, (second.registration as any).matchId);
  assert.deepEqual(await claim(leases), { matches: [] });
});
test('request/worker locks are try-locks and busy match rows do not block subsequent candidates', async () => {
  enabled(); const db = new LeaseDatabase(); const id = db.add('p2p-lock-busy-01'); const good = db.add('p2p-next-good-02');
  db.busy.add(`match:${id}`); const leases = db.leases();
  const chosen = (await claim(leases)).matches[0]!; assert.equal((chosen.registration as any).matchId, good);
  assert.ok(db.calls.filter((call) => call.sql.includes('advisory')).every((call) => call.sql.includes('try_advisory')));
  assert.ok(!db.calls.some((call) => call.sql.startsWith('SELECT * FROM p2p_matches') && call.values[0] === id));
  const request = { workerId: randomUUID(), requestId: randomUUID() }; db.busy.add(`p2p-claim-request:${request.requestId}`);
  await assert.rejects(leases.claim(request, build), code('verification_busy'));
});
test('lease timeout fences old tokens and anchors retry backoff at the lease boundary', async () => {
  enabled(); const db = new LeaseDatabase(); const id = db.add(); const leases = db.leases(); const first = (await claim(leases)).matches[0]!;
  db.now += 60000;
  await assert.rejects(leases.renew(owner(first)), code('claim_expired'));
  assert.deepEqual(await claim(leases), { matches: [] }); // One second of attempt-1 backoff.
  db.now += 1000;
  const next = (await claim(leases)).matches[0]!; assert.equal(next.attempt, 2); assert.notEqual(next.claimToken, first.claimToken);
  await assert.rejects(leases.assertFinalization(db as any, id, 'pending_verification', owner(first)), code('claim_expired'));
  await assert.rejects(leases.claim({ workerId: first.workerId, requestId: first.requestId }, build), code('claim_expired'));
});
test('renewal is monotonic, capped by the original deadline, and never resurrects expiry', async () => {
  enabled(); const db = new LeaseDatabase(); db.add(undefined, 90000); const leases = db.leases(); const entry = (await claim(leases)).matches[0]!;
  db.now += 20000; const one: any = await leases.renew(owner(entry));
  db.now += 20000; const two: any = await leases.renew(owner(entry));
  assert.ok(one.leaseUntil < two.leaseUntil); assert.equal(two.leaseUntil, entry.expiresAt);
  db.now += 50000; await assert.rejects(leases.renew(owner(entry)), code('claim_expired'));
});
test('relinquish retries after reassignment cannot revoke a replacement worker', async () => {
  enabled(); const db = new LeaseDatabase(); db.add(); const leases = db.leases(); const old = (await claim(leases)).matches[0]!;
  const request = { ...owner(old), reason: 'transient_failure' };
  const released = await leases.relinquish(request); db.now += 1000;
  const replacement = (await claim(leases)).matches[0]!;
  assert.deepEqual(await leases.relinquish(request), released);
  await leases.assertFinalization(db as any, String((replacement.registration as any).matchId), 'pending_verification', owner(replacement));
  await assert.rejects(leases.relinquish({ ...request, reason: 'shutdown' }), code('idempotency_conflict'));
});
test('attempt eight failure quarantines poison work without refunding or blocking a healthy match', async () => {
  enabled(); const db = new LeaseDatabase(); const id = db.add('p2p-poison-0001'); const leases = db.leases();
  for (let attempt = 1; attempt <= 8; ++attempt) {
    const entry = (await claim(leases)).matches[0]!; assert.equal(entry.attempt, attempt);
    const reply: any = await leases.relinquish({ ...owner(entry), reason: 'unsupported_worker' });
    assert.equal(reply.quarantined, attempt === 8); db.now = reply.nextAttemptAt * 1000;
  }
  assert.equal(db.matches.get(id).state, 'pending_verification'); assert.deepEqual(await leases.stats(), { quarantined: 1 });
  const good = db.add('p2p-healthy-0002'); assert.equal(((await claim(leases)).matches[0]!.registration as any).matchId, good);
  assert.equal(db.jobs.get(id).attempt, 8);
});
test('terminal replay requires winning ownership and feature rollback cannot enable tokenless finalization', async () => {
  enabled(); const db = new LeaseDatabase(); const id = db.add(); const leases = db.leases(); const entry = (await claim(leases)).matches[0]!;
  process.env.P2P_VERIFIER_LEASES_ENABLED = 'false';
  await assert.rejects(leases.assertFinalization(db as any, id, 'pending_verification'), code('claim_required'));
  await leases.assertFinalization(db as any, id, 'pending_verification', owner(entry));
  await leases.finalized(db as any, id, owner(entry)); db.matches.get(id).state = 'settled'; db.now += 3600000;
  await leases.assertFinalization(db as any, id, 'settled', owner(entry));
  await assert.rejects(leases.assertFinalization(db as any, id, 'settled', { workerId: randomUUID(), claimToken: randomBytes(32).toString('base64url') }), code('claim_expired'));
  await assert.rejects(claim(leases), code('leases_disabled'));
});
test('a legacy tokenless terminal replay survives gate rollout read-only, but a pending match still requires a claim', async () => {
  enabled(); const db = new LeaseDatabase();
  const id = db.add('p2p-old-terminal-01');
  const request = { matchId: id, reason: 'invalid_replay' };
  db.matches.get(id).state = 'rejected'; db.matches.get(id).terminal_request = request;
  db.matches.get(id).terminal_response = { matchId: id, state: 'rejected', results: [] };
  const service = new P2pService(db as any, {} as EconomyService);
  assert.deepEqual(await service.reject(request), db.matches.get(id).terminal_response);
  await assert.rejects(service.reject({ ...request, reason: 'other_verdict' }), code('idempotency_conflict'));
  const pending = db.add('p2p-new-pending-01');
  await assert.rejects(service.reject({ matchId: pending, reason: 'invalid_replay' }), code('claim_required'));
  assert.equal(db.matches.get(pending).state, 'pending_verification');
  assert.equal(db.calls.some((call) => /^(UPDATE|INSERT)/.test(call.sql)), false);
});
test('the final fence reads ownership, lease validity and deadline in one fresh DB observation', async () => {
  enabled(); const db = new LeaseDatabase(); const id = db.add(); const leases = db.leases(); const entry = (await claim(leases)).matches[0]!;
  db.calls.length = 0;
  await leases.assertFinalization(db as any, id, 'pending_verification', owner(entry));
  assert.equal(db.calls.length, 1); assert.match(db.calls[0]!.sql, /lease_until>clock_timestamp\(\)/);
  assert.match(db.calls[0]!.sql, /m.expires_at<=clock_timestamp\(\)/);
  db.now += 60000;
  await assert.rejects(leases.assertFinalization(db as any, id, 'pending_verification', owner(entry)), code('claim_expired'));
  assert.equal(db.calls.length, 2); // No follow-up query can reuse an earlier cached usable bit.
});
test('account-lock wait crossing match deadline commits expiry/refund before the API returns409; lease-only expiry rolls back without refund', async () => {
  enabled();
  for (const matchExpired of [true, false]) {
    const db = new LeaseDatabase(); const id = db.add(undefined, 120000); const entry = (await claim(db.leases())).matches[0]!;
    const service: any = new P2pService(db as any, {} as EconomyService);
    let refunded = 0, accountCalls = 0;
    service.players = async () => [];
    service.lockAccounts = async () => { if (++accountCalls === 1) db.now += matchExpired ? 120000 : 60000; };
    service.finalizeReservations = async (_sql: any, _id: any, _a: any, _b: any, reason: string) => { assert.equal(reason, 'p2p.refund_expired'); ++refunded; };
    await assert.rejects(service.reject({ ...owner(entry), reason: 'invalid_replay' }), code('claim_expired'));
    assert.equal(refunded, matchExpired ? 1 : 0);
    assert.equal(db.matches.get(id).state, matchExpired ? 'expired' : 'pending_verification');
  }
});
