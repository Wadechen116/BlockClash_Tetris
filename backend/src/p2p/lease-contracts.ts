import { ApiError } from '../errors';
import { fields, identifier, object, uuid } from '../validation';
import { rawBase64url, verdict, Verdict } from './contracts';

export interface ClaimRequest { workerId: string; requestId: string }
export interface LeaseOwner { workerId: string; claimToken: string }
export interface LeaseRequest extends LeaseOwner { matchId: string }
export type RelinquishReason = 'transient_failure' | 'shutdown' | 'unsupported_worker';
export interface RelinquishRequest extends LeaseRequest { reason: RelinquishReason }
export const leasesEnabled = (): boolean => process.env.P2P_VERIFIER_LEASES_ENABLED === 'true';

export function claimRequest(input: unknown): ClaimRequest {
  const body = object(input); fields(body, ['workerId', 'requestId']);
  return { workerId: uuid(body.workerId).toLowerCase(), requestId: uuid(body.requestId).toLowerCase() };
}
export function leaseOwner(body: Record<string, unknown>, required: boolean): LeaseOwner | undefined {
  if (!('workerId' in body) && !('claimToken' in body)) {
    if (required) throw new ApiError('claim_required', 'Verifier claim ownership is required.', 409);
    return undefined;
  }
  if (!('workerId' in body) || !('claimToken' in body)) throw new ApiError('claim_required', 'Both ownership fields are required.', 409);
  return { workerId: uuid(body.workerId).toLowerCase(), claimToken: rawBase64url(body.claimToken, 32, 'claim token') };
}
export function leaseRequest(input: unknown): LeaseRequest {
  const body = object(input); fields(body, ['matchId', 'workerId', 'claimToken']);
  return { matchId: identifier(body.matchId, 'match ID', 8, 128), ...leaseOwner(body, true)! };
}
export function relinquishRequest(input: unknown): RelinquishRequest {
  const body = object(input); fields(body, ['matchId', 'workerId', 'claimToken', 'reason']);
  if (typeof body.reason !== 'string' || !['transient_failure', 'shutdown', 'unsupported_worker'].includes(body.reason)) {
    throw new ApiError('invalid_request', 'Invalid relinquish reason.');
  }
  return { matchId: identifier(body.matchId, 'match ID', 8, 128), ...leaseOwner(body, true)!, reason: body.reason as RelinquishReason };
}
export function leasedVerdict(input: unknown): { request: Verdict; owner?: LeaseOwner } {
  const body = object(input); fields(body, ['matchId', 'summaryHash', 'inputLogHash', 'winnerId', 'consumed', 'workerId', 'claimToken']);
  // A tokenless pre-upgrade terminal replay needs the stored state before it can be allowed.
  // Active-work ownership is enforced under the match lock, never inferred by this parser.
  const owner = leaseOwner(body, false);
  const { workerId: _workerId, claimToken: _claimToken, ...semantic } = body;
  return { request: verdict(semantic), owner };
}
export function leasedRejection(input: unknown): { request: { matchId: string; reason: string }; owner?: LeaseOwner } {
  const body = object(input); fields(body, ['matchId', 'reason', 'workerId', 'claimToken']);
  const owner = leaseOwner(body, false);
  return { request: { matchId: identifier(body.matchId, 'match ID', 8, 128), reason: identifier(body.reason, 'rejection reason', 1, 64) }, owner };
}

export function leaseBackoff(attempt: number): number {
  if (!Number.isInteger(attempt) || attempt < 1 || attempt > 8) throw new Error('Invalid verifier attempt.');
  return Math.min(60, 2 ** (attempt - 1));
}
