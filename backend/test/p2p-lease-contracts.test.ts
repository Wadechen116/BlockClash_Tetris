import { afterEach, test } from 'node:test';
import assert from 'node:assert/strict';
import { randomBytes, randomUUID } from 'node:crypto';
import { claimRequest, leaseBackoff, leaseRequest, leasedRejection, leasedVerdict, leasesEnabled, relinquishRequest } from '../src/p2p/lease-contracts';

const priorFlag = process.env.P2P_VERIFIER_LEASES_ENABLED;
afterEach(() => {
  if (priorFlag === undefined) delete process.env.P2P_VERIFIER_LEASES_ENABLED;
  else process.env.P2P_VERIFIER_LEASES_ENABLED = priorFlag;
});
const ownership = () => ({ workerId: randomUUID(), claimToken: randomBytes(32).toString('base64url') });
test('lease mode is opt-in only for the exact true string', () => {
  for (const value of ['false', 'TRUE', '1', ' true', '']) { process.env.P2P_VERIFIER_LEASES_ENABLED = value; assert.equal(leasesEnabled(), false); }
  process.env.P2P_VERIFIER_LEASES_ENABLED = 'true'; assert.equal(leasesEnabled(), true);
});
test('claim identifiers are UUIDs but match IDs preserve existing signed identifiers', () => {
  const worker = randomUUID();
  assert.equal(claimRequest({ workerId: worker.toUpperCase(), requestId: randomUUID() }).workerId, worker);
  assert.equal(leaseRequest({ matchId: 'p2p-vector-001', ...ownership() }).matchId, 'p2p-vector-001');
  assert.throws(() => claimRequest({ workerId: 'worker-process-name', requestId: randomUUID() }));
  assert.throws(() => claimRequest({ workerId: worker, requestId: randomUUID(), extra: true }));
});
test('tokens require exact 32-byte canonical base64url and complete ownership', () => {
  const body = { matchId: 'p2p-vector-001', ...ownership() };
  for (const token of ['', 'a'.repeat(43), body.claimToken + '=', randomBytes(31).toString('base64url')]) {
    assert.throws(() => leaseRequest({ ...body, claimToken: token }));
  }
  assert.throws(() => leaseRequest({ matchId: body.matchId, workerId: body.workerId }), (e: any) => e.code === 'claim_required');
});
test('verdict parsers retain semantic payloads; terminal ownership decisions are deferred to the locked service', () => {
  const verdict = { matchId: 'p2p-vector-001', summaryHash: 'a'.repeat(64), inputLogHash: 'b'.repeat(64), winnerId: null, consumed: [] };
  process.env.P2P_VERIFIER_LEASES_ENABLED = 'true';
  assert.equal(leasedVerdict(verdict).owner, undefined);
  assert.equal(leasedRejection({ matchId: verdict.matchId, reason: 'invalid_replay' }).owner, undefined);
  const owner = ownership();
  assert.deepEqual(leasedVerdict({ ...verdict, ...owner }), { request: verdict, owner });
  process.env.P2P_VERIFIER_LEASES_ENABLED = 'false';
  assert.deepEqual(leasedVerdict(verdict), { request: verdict, owner: undefined });
  assert.deepEqual(leasedVerdict({ ...verdict, ...owner }).request, verdict); // Rolling back the flag cannot erase supplied fencing.
});
test('relinquish uses operational reasons only and bounded attempt backoff', () => {
  for (const reason of ['transient_failure', 'shutdown', 'unsupported_worker']) {
    assert.equal(relinquishRequest({ matchId: 'p2p-vector-001', ...ownership(), reason }).reason, reason);
  }
  for (const reason of ['cheating', '', null, { toString: () => 'shutdown' }]) {
    assert.throws(() => relinquishRequest({ matchId: 'p2p-vector-001', ...ownership(), reason }));
  }
  assert.deepEqual(Array.from({ length: 8 }, (_, index) => leaseBackoff(index + 1)), [1, 2, 4, 8, 16, 32, 60, 60]);
  assert.throws(() => leaseBackoff(0)); assert.throws(() => leaseBackoff(9));
});
