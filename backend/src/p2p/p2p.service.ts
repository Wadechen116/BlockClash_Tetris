import { Inject, Injectable, OnModuleDestroy, OnModuleInit } from '@nestjs/common';
import { createPrivateKey, KeyObject, randomUUID } from 'node:crypto';
import { Database, SqlConnection } from '../database';
import { EconomyService } from '../economy.service';
import { ApiError } from '../errors';
import { itemRules } from '../item-rules';
import { inventoryContext } from '../inventory-ledger';
import { CURRENCY_POLICY } from '../currency-policy';
import { fields, identifier, object, uuid } from '../validation';
import { canonicalBytes, signTicket, SignedTicket, TicketPayload } from './crypto';
import { ConsumedItem, Registration, registration, TicketRequest, ticketRequest } from './contracts';
import { consumptionFromLog, parseInputLog, parseSummary, Summary, summaryHash, verifyResultSignature } from './transcript';
import { LeaseOwner, leasedRejection, leasedVerdict, leasesEnabled } from './lease-contracts';
import { LeaseMatch, LeaseMatchExpired, VerifierLeases } from './verifier-leases';

const TERMINAL = new Set(['settled', 'rejected', 'expired']);
const EXPIRY_BATCH_SIZE = 50;
const EXPIRY_SWEEP_BUDGET_MS = 25000;
const EXPIRY_CANDIDATES_SQL = `SELECT match_id,expires_at::text AS expires_at_cursor FROM p2p_matches
  WHERE finalized_at IS NULL AND state IN ('registered','ready','pending_peer','pending_verification')
  AND (expires_at<=now() OR (state='registered' AND start_deadline<=now()))
  AND ($1::timestamptz IS NULL OR (expires_at,match_id)>($1::timestamptz,$2::varchar))
  ORDER BY expires_at,match_id LIMIT 50`;

// Never reflect database messages/details, SQL, connection strings, tokens or full Error objects.
// Read only an ordinary own code value so even a throwing accessor cannot break the sweep.
function expiryFailure(event: string, error: unknown, matchId?: unknown): void {
  try {
    const descriptor = error && typeof error === 'object' ? Object.getOwnPropertyDescriptor(error, 'code') : undefined;
    const code = descriptor && 'value' in descriptor ? descriptor.value : undefined;
    const sqlstate = typeof code === 'string' && /^[0-9A-Z]{5}$/.test(code) ? code : undefined;
    const safeId = typeof matchId === 'string' && /^[A-Za-z0-9_.:-]{8,128}$/.test(matchId) ? matchId : undefined;
    console.error(JSON.stringify({ event, ...(safeId ? { matchId: safeId } : {}), ...(sqlstate ? { sqlstate } : {}) }));
  }
  catch { /* A failed log sink must not prevent other refunds. Pending rows remain durable. */ }
}
interface MatchRow {
  match_id: string; p2p_code: string; state: string; seed: string; rules_version: string;
  expires_at: Date; start_deadline: Date | null; registration: Registration;
  summary: Summary | null; summary_hash: string | null; input_log_hash: string | null;
  input_log: unknown; terminal_request: unknown; terminal_response: unknown;
}
interface PlayerRow { player_id: string; slot: number; session_pub_key: string }
interface TicketRow { player_id: string; slot: number; signed_ticket: SignedTicket }

function same(left: unknown, right: unknown): boolean { return canonicalBytes(left).equals(canonicalBytes(right)); }
function signingConfiguration(): { kid: string; key: KeyObject } {
  const pem = process.env.P2P_TICKET_PRIVATE_KEY_PEM;
  const kid = process.env.P2P_TICKET_KEY_ID;
  if (!pem || !kid) throw new ApiError('p2p_unavailable', 'P2P ticket signing is not configured.', 503);
  try {
    identifier(kid, 'issuer key ID', 1, 64);
    if (!pem.startsWith('-----BEGIN PRIVATE KEY-----')) throw new Error('PKCS8 required');
    const key = createPrivateKey(pem);
    if (key.type !== 'private' || key.asymmetricKeyType !== 'ed25519') throw new Error('Ed25519 required');
    return { kid, key };
  } catch { throw new ApiError('p2p_unavailable', 'P2P ticket signing configuration is invalid.', 503); }
}

@Injectable()
export class P2pService implements OnModuleInit, OnModuleDestroy {
  private readonly verifierLeases: VerifierLeases;
  private sweepTimer?: NodeJS.Timeout;
  private sweeping = false;
  // Keep PostgreSQL's full timestamp precision; a JS Date would truncate microseconds and can
  // repeatedly select the same poison page even though its cursor supposedly moved forward.
  private sweepCursor?: { expiresAt: string; matchId: string };
  constructor(@Inject(Database) private readonly database: Database,
    @Inject(EconomyService) private readonly economy: EconomyService) { this.verifierLeases = new VerifierLeases(database); }

  onModuleInit(): void {
    this.sweepTimer = setInterval(() => {
      this.sweepExpired().catch((error: unknown) => expiryFailure('p2p_expiry_sweep_failed', error));
    }, 5000);
    this.sweepTimer.unref();
  }
  onModuleDestroy(): void { if (this.sweepTimer) clearInterval(this.sweepTimer); }

  private async lockMatch(sql: SqlConnection, matchId: string): Promise<MatchRow> {
    await sql.query('SELECT pg_advisory_xact_lock(hashtextextended($1,0))', [`match:${matchId.toLowerCase()}`]);
    const row = (await sql.query('SELECT * FROM p2p_matches WHERE match_id=$1 FOR UPDATE', [matchId])).rows[0];
    if (!row) throw new ApiError('match_not_found', 'P2P match is unavailable.', 404);
    return row as MatchRow;
  }
  private async fencedMatch(matchId: string, owner: LeaseOwner | undefined,
    work: (sql: SqlConnection, match: MatchRow) => Promise<unknown>): Promise<unknown> {
    const outcome = await this.database.transaction(async (sql) => {
      const match = await this.lockMatch(sql, matchId);
      try {
        await this.verifierLeases.assertFinalization(sql, matchId, match.state, owner);
        return { expired: false as const, response: await work(sql, match) };
      }
      catch (error) {
        if (!(error instanceof LeaseMatchExpired)) throw error;
        // Commit the existing deadline refund policy before returning 409 outside the tx.
        // Throwing inside this callback would roll back the refund together with the verdict.
        await this.expireLocked(sql, match);
        return { expired: true as const };
      }
    });
    if (outcome.expired) throw new ApiError('claim_expired', 'Match deadline has passed.', 409);
    return outcome.response;
  }
  private async players(sql: SqlConnection, matchId: string): Promise<PlayerRow[]> {
    return (await sql.query('SELECT player_id,slot,session_pub_key FROM p2p_match_players WHERE match_id=$1 ORDER BY slot', [matchId])).rows as PlayerRow[];
  }
  private async tickets(sql: SqlConnection, matchId: string): Promise<TicketRow[]> {
    return (await sql.query('SELECT t.player_id,p.slot,t.signed_ticket FROM p2p_tickets t JOIN p2p_match_players p USING(match_id,player_id) WHERE t.match_id=$1 ORDER BY p.slot', [matchId])).rows as TicketRow[];
  }
  private async lockAccounts(sql: SqlConnection, players: PlayerRow[]): Promise<void> {
    for (const player of [...players].sort((a, b) => a.player_id.localeCompare(b.player_id))) {
      if (!(await sql.query('SELECT id FROM accounts WHERE id=$1 FOR UPDATE', [player.player_id])).rowCount) throw new ApiError('player_not_found', 'Registered player is unavailable.', 404);
    }
  }
  private deadlinePassed(match: MatchRow, now = Date.now()): boolean {
    return match.expires_at.getTime() <= now || (match.state === 'registered' && !!match.start_deadline && match.start_deadline.getTime() <= now);
  }
  private active(match: MatchRow): void {
    if (TERMINAL.has(match.state) || this.deadlinePassed(match)) throw new ApiError('match_closed', 'P2P match is no longer active.', 409);
  }
  private member(players: PlayerRow[], playerId: string): PlayerRow {
    const player = players.find((entry) => entry.player_id === playerId);
    if (!player) throw new ApiError('not_match_member', 'Player is not a participant in this P2P match.', 403);
    return player;
  }

  async register(input: unknown): Promise<unknown> {
    const request = registration(input);
    return this.database.transaction(async (sql) => {
      await sql.query('SELECT pg_advisory_xact_lock(hashtextextended($1,0))', [`match:${request.matchId.toLowerCase()}`]);
      if ((await sql.query('SELECT 1 FROM online_matches WHERE match_id::text=$1', [request.matchId.toLowerCase()])).rowCount
        || (await sql.query("SELECT 1 FROM item_consumptions WHERE lower(context->>'matchId')=$1 LIMIT 1", [request.matchId.toLowerCase()])).rowCount) {
        throw new ApiError('idempotency_conflict', 'Match ID is already used by an online match or item consumption.', 409);
      }
      const prior = (await sql.query('SELECT registration,expires_at,state FROM p2p_matches WHERE match_id=$1 FOR UPDATE', [request.matchId])).rows[0];
      if (prior) {
        if (!same(prior.registration, request)) throw new ApiError('idempotency_conflict', 'Match registration is immutable.', 409);
        return { matchId: request.matchId, state: prior.state, expiresAt: Math.floor(prior.expires_at.getTime() / 1000) };
      }
      if ((await sql.query('SELECT 1 FROM match_settlements WHERE match_id=$1', [request.matchId])).rowCount) throw new ApiError('idempotency_conflict', 'Match ID is already used.', 409);
      await sql.query('SELECT pg_advisory_xact_lock(hashtextextended($1,0))', [`p2p-code:${request.p2pCode}`]);
      if ((await sql.query('SELECT 1 FROM p2p_matches WHERE p2p_code=$1', [request.p2pCode])).rowCount) throw new ApiError('code_conflict', 'P2P room code is already used.', 409);
      // Account locking also coordinates with purchases/reservations in other matches.
      await this.lockAccounts(sql, request.players.map((player, slot) => ({ player_id: player.playerId, session_pub_key: player.sessionPubKey, slot })));
      const inserted = (await sql.query('INSERT INTO p2p_matches(match_id,p2p_code,registration,seed,rules_version) VALUES($1,$2,$3::jsonb,$4,$5) RETURNING expires_at',
        [request.matchId, request.p2pCode, JSON.stringify(request), request.seed, request.rulesVersion])).rows[0]!;
      for (const [slot, player] of request.players.entries()) await sql.query('INSERT INTO p2p_match_players(match_id,player_id,slot,session_pub_key) VALUES($1,$2,$3,$4)', [request.matchId, player.playerId, slot, player.sessionPubKey]);
      return { matchId: request.matchId, state: 'registered', expiresAt: Math.floor(inserted.expires_at.getTime() / 1000) };
    });
  }

  async issueTicket(playerId: string, input: unknown): Promise<unknown> {
    uuid(playerId);
    const request: TicketRequest = ticketRequest(input);
    const configuration = signingConfiguration(); // Fail before reserving anything.
    const found = (await this.database.query('SELECT match_id FROM p2p_matches WHERE p2p_code=$1', [request.p2pCode])).rows[0];
    if (!found) throw new ApiError('match_not_found', 'P2P match is unavailable.', 404);
    const matchId = found.match_id as string;
    await this.expireOne(matchId);
    return this.database.transaction(async (sql) => {
      const match = await this.lockMatch(sql, matchId);
      const players = await this.players(sql, matchId);
      const player = this.member(players, playerId);
      if (player.session_pub_key !== request.sessionPubKey) throw new ApiError('session_key_mismatch', 'Session key does not match registration.', 409);
      await this.lockAccounts(sql, players);
      const prior = (await sql.query('SELECT match_id,request,response FROM p2p_tickets WHERE player_id=$1 AND request_id=$2', [playerId, request.requestId])).rows[0];
      if (prior) {
        if (prior.match_id !== matchId || !same(prior.request, request)) throw new ApiError('idempotency_conflict', 'Ticket request ID is already used.', 409);
        return prior.response;
      }
      this.active(match);
      if ((await sql.query('SELECT 1 FROM p2p_tickets WHERE match_id=$1 AND player_id=$2', [matchId, playerId])).rowCount) throw new ApiError('ticket_exists', 'Only one immutable ticket is allowed per player and match.', 409);
      const now = Math.floor(Date.now() / 1000);
      const expiresAt = Math.min(now + 900, Math.floor(match.expires_at.getTime() / 1000));
      if (expiresAt <= now) throw new ApiError('match_closed', 'P2P match is no longer active.', 409);
      const payload: TicketPayload = { v: 1, kid: configuration.kid, ticketId: randomUUID(), matchId, seed: match.seed,
        playerId, peerPlayerId: players.find((other) => other.player_id !== playerId)!.player_id,
        items: request.items, rulesVersion: match.rules_version, sessionPubKey: request.sessionPubKey, issuedAt: now, expiresAt };
      const ticket = signTicket(payload, configuration.key);
      // Debit aggregate per-SKU quantities even when a SKU occupies multiple loadout slots.
      const amounts = new Map<string, number>();
      for (const item of request.items) amounts.set(item.sku, (amounts.get(item.sku) ?? 0) + item.uses);
      for (const [sku, uses] of [...amounts].sort()) {
        await inventoryContext(sql, 'p2p.reserve', matchId, { playerId, ticketId: ticket.ticketId, sku, uses });
        const debited = await sql.query("UPDATE inventory i SET qty=qty-$3 FROM catalog c WHERE i.player_id=$1 AND i.sku=$2 AND c.sku=i.sku AND c.kind='item' AND c.stackable=true AND c.active=true AND i.qty>=$3 RETURNING i.qty", [playerId, sku, uses]);
        if (!debited.rowCount) throw new ApiError('not_owned', 'Insufficient available P2P item quantity.', 409);
      }
      const ticketCount = Number((await sql.query('SELECT count(*)::int AS n FROM p2p_tickets WHERE match_id=$1', [matchId])).rows[0]!.n);
      const state = ticketCount === 1 ? 'ready' : 'registered';
      const response = { ticket, profile: await this.economy.profile(playerId, sql), state, rules: itemRules() };
      await sql.query('INSERT INTO p2p_tickets(match_id,player_id,request_id,request,ticket_id,signed_ticket,response) VALUES($1,$2,$3,$4::jsonb,$5,$6::jsonb,$7::jsonb)',
        [matchId, playerId, request.requestId, JSON.stringify(request), ticket.ticketId, JSON.stringify(ticket), JSON.stringify(response)]);
      for (const item of request.items) await sql.query('INSERT INTO p2p_reservations(match_id,player_id,slot,sku,uses) VALUES($1,$2,$3,$4,$5)', [matchId, playerId, item.slot, item.sku, item.uses]);
      await sql.query("UPDATE p2p_matches SET state=$2::varchar,start_deadline=LEAST(COALESCE(start_deadline,to_timestamp($3)),to_timestamp($3)),ready_at=CASE WHEN $2::varchar='ready' THEN now() ELSE ready_at END WHERE match_id=$1", [matchId, state, expiresAt]);
      return response;
    });
  }

  async state(playerId: string, matchId: string): Promise<unknown> {
    uuid(playerId); identifier(matchId, 'match ID', 8, 128);
    // Check membership before stateful expiry handling to avoid acting on arbitrary match IDs.
    if (!(await this.database.query('SELECT 1 FROM p2p_match_players WHERE match_id=$1 AND player_id=$2', [matchId, playerId])).rowCount) throw new ApiError('match_not_found', 'P2P match is unavailable.', 404);
    await this.expireOne(matchId);
    return this.database.transaction(async (sql) => {
      const match = await this.lockMatch(sql, matchId);
      const players = await this.players(sql, matchId);
      this.member(players, playerId);
      const tickets = await this.tickets(sql, matchId);
      const submissions = (await sql.query('SELECT player_id FROM p2p_submissions WHERE match_id=$1', [matchId])).rows;
      return { matchId, state: match.state, expiresAt: Math.floor(match.expires_at.getTime() / 1000),
        startDeadline: match.start_deadline ? Math.floor(match.start_deadline.getTime() / 1000) : null,
        players: players.map((player) => ({ playerId: player.player_id, slot: player.slot,
          ticketIssued: tickets.some((ticket) => ticket.player_id === player.player_id), summarySubmitted: submissions.some((row) => row.player_id === player.player_id) })),
        result: TERMINAL.has(match.state) ? match.terminal_response : null };
    });
  }

  async submit(playerId: string, input: unknown): Promise<unknown> {
    uuid(playerId);
    const body = object(input); fields(body, ['summary', 'sessionSig', 'inputLog']);
    const summary = parseSummary(body.summary);
    const log = parseInputLog(body.inputLog, summary.finalFrame);
    if (log.hash !== summary.inputLogHash) throw new ApiError('input_hash_mismatch', 'Input log hash does not match summary.', 409);
    const hash = summaryHash(summary);
    if (!(await this.database.query('SELECT 1 FROM p2p_match_players WHERE match_id=$1 AND player_id=$2', [summary.matchId, playerId])).rowCount) throw new ApiError('match_not_found', 'P2P match is unavailable.', 404);
    await this.expireOne(summary.matchId);
    return this.database.transaction(async (sql) => {
      const match = await this.lockMatch(sql, summary.matchId);
      const players = await this.players(sql, summary.matchId);
      const player = this.member(players, playerId);
      verifyResultSignature(summary, body.sessionSig, player.session_pub_key);
      const tickets = await this.tickets(sql, summary.matchId);
      if (tickets.length !== 2 || summary.ticketIds.some((id, slot) => tickets[slot]!.signed_ticket.ticketId !== id)
        || summary.rulesVersion !== match.rules_version || (summary.winnerId !== null && !players.some((player) => player.player_id === summary.winnerId))) throw new ApiError('summary_context_mismatch', 'Summary does not match registered players, tickets or rules.', 409);
      consumptionFromLog(log, [tickets[0]!.signed_ticket, tickets[1]!.signed_ticket]);
      if (match.summary_hash && match.summary_hash !== hash) throw new ApiError('summary_conflict', 'Peer summaries do not agree.', 409);
      const prior = (await sql.query('SELECT summary_hash,session_sig FROM p2p_submissions WHERE match_id=$1 AND player_id=$2', [summary.matchId, playerId])).rows[0];
      if (prior && (prior.summary_hash !== hash || prior.session_sig !== body.sessionSig)) throw new ApiError('idempotency_conflict', 'Participant result submission is immutable.', 409);
      if (TERMINAL.has(match.state)) {
        if (match.state === 'settled' && prior) return match.terminal_response;
        throw new ApiError('match_closed', 'P2P match is no longer active.', 409);
      }
      this.active(match);
      if (!['ready', 'pending_peer', 'pending_verification'].includes(match.state)) throw new ApiError('not_ready', 'Both tickets are required before settlement.', 409);
      // First transcript is immutable and saved only once; second must have the identical hash.
      if (!match.summary_hash) await sql.query('UPDATE p2p_matches SET summary=$2::jsonb,summary_hash=$3,input_log_hash=$4,input_log=$5::jsonb WHERE match_id=$1',
        [summary.matchId, JSON.stringify(summary), hash, log.hash, log.canonical.toString('utf8')]);
      if (!prior) await sql.query('INSERT INTO p2p_submissions(match_id,player_id,summary_hash,session_sig) VALUES($1,$2,$3,$4)', [summary.matchId, playerId, hash, body.sessionSig]);
      const count = Number((await sql.query('SELECT count(*)::int AS n FROM p2p_submissions WHERE match_id=$1', [summary.matchId])).rows[0]!.n);
      const state = count === 2 ? 'pending_verification' : 'pending_peer';
      await sql.query('UPDATE p2p_matches SET state=$2 WHERE match_id=$1', [summary.matchId, state]);
      return { matchId: summary.matchId, state, summaryHash: hash, inputLogHash: log.hash };
    });
  }

  async pendingVerifications(): Promise<unknown> {
    await this.sweepExpired();
    // One bounded transcript per request avoids unbounded worker queue response bodies.
    return this.database.transaction(async (sql) => {
      const found = (await sql.query("SELECT match_id FROM p2p_matches WHERE state='pending_verification' AND expires_at>now() ORDER BY created_at LIMIT 1")).rows[0];
      if (!found) return { matches: [] };
      const match = await this.lockMatch(sql, found.match_id);
      if (match.state !== 'pending_verification' || this.deadlinePassed(match)) return { matches: [] };
      const tickets = await this.tickets(sql, match.match_id);
      const signatures = (await sql.query('SELECT player_id,session_sig FROM p2p_submissions WHERE match_id=$1 ORDER BY player_id', [match.match_id])).rows;
      return { matches: [{ registration: match.registration, rules: itemRules(), summary: match.summary, summaryHash: match.summary_hash,
        inputLogHash: match.input_log_hash, inputLog: match.input_log, tickets: tickets.map((row) => row.signed_ticket), signatures,
        expiresAt: Math.floor(match.expires_at.getTime() / 1000) }] };
    });
  }

  private async verificationEntry(sql: SqlConnection, match: LeaseMatch): Promise<Record<string, unknown>> {
    const tickets = await this.tickets(sql, match.match_id);
    const signatures = (await sql.query('SELECT player_id,session_sig FROM p2p_submissions WHERE match_id=$1 ORDER BY player_id', [match.match_id])).rows;
    return { registration: match.registration, rules: itemRules(), summary: match.summary, summaryHash: match.summary_hash,
      inputLogHash: match.input_log_hash, inputLog: match.input_log, tickets: tickets.map((row) => row.signed_ticket), signatures,
      expiresAt: Math.floor(match.expires_at.getTime() / 1000) };
  }
  async claimVerification(input: unknown): Promise<unknown> {
    return this.verifierLeases.claim(input, (sql, match) => this.verificationEntry(sql, match));
  }
  async renewVerification(input: unknown): Promise<unknown> { return this.verifierLeases.renew(input); }
  async relinquishVerification(input: unknown): Promise<unknown> { return this.verifierLeases.relinquish(input); }
  async verificationLeaseStats(): Promise<unknown> { return this.verifierLeases.stats(); }

  /** Called exclusively by the independently trusted replay worker after complete simulation. */
  async verified(input: unknown): Promise<unknown> {
    const { request, owner } = leasedVerdict(input);
    if (!leasesEnabled() && !owner) await this.expireOne(request.matchId);
    return this.fencedMatch(request.matchId, owner, async (sql, match) => {
      if (match.state === 'settled') {
        if (!same(match.terminal_request, request)) throw new ApiError('idempotency_conflict', 'Verified verdict is immutable.', 409);
        return match.terminal_response;
      }
      if ((owner || leasesEnabled()) && TERMINAL.has(match.state)) throw new ApiError('idempotency_conflict', 'Match has a different terminal verdict.', 409);
      if (!owner && !leasesEnabled()) this.active(match);
      if (match.state !== 'pending_verification' || !match.summary || match.summary_hash !== request.summaryHash || match.input_log_hash !== request.inputLogHash || match.summary.winnerId !== request.winnerId) throw new ApiError('verdict_mismatch', 'Verdict does not match two agreed participant summaries.', 409);
      const players = await this.players(sql, request.matchId);
      const tickets = await this.tickets(sql, request.matchId);
      if (tickets.length !== 2) throw new ApiError('not_ready', 'Both tickets are required.', 409);
      const log = parseInputLog(match.input_log, match.summary.finalFrame);
      const expected = consumptionFromLog(log, [tickets[0]!.signed_ticket, tickets[1]!.signed_ticket]);
      if (!same(expected, request.consumed)) throw new ApiError('consumption_mismatch', 'Worker consumption must exactly match the signed transcript.', 409);
      // Shared match settlement key prevents duplicate credit through another internal route.
      if ((await sql.query('SELECT 1 FROM match_settlements WHERE match_id=$1', [request.matchId])).rowCount) throw new ApiError('idempotency_conflict', 'Match rewards were already settled elsewhere.', 409);
      await this.lockAccounts(sql, players);
      await this.verifierLeases.assertFinalization(sql, request.matchId, match.state, owner);
      const slotCounts = new Map<string, number>();
      for (const row of log.rows) if (row.length === 4) for (const use of row[3]) {
        const key = `${tickets[use.player]!.player_id}:${use.slot}`;
        slotCounts.set(key, (slotCounts.get(key) ?? 0) + 1);
      }
      await this.finalizeReservations(sql, match.match_id, request.consumed, slotCounts);
      const results: { playerId: string; coins: number; mmrDelta: number }[] = [];
      for (const player of [...players].sort((a, b) => a.player_id.localeCompare(b.player_id))) {
        const coins = request.winnerId === player.player_id ? CURRENCY_POLICY.matchRewards.win : CURRENCY_POLICY.matchRewards.other;
        const credited = await sql.query('UPDATE accounts SET coins=coins+$2 WHERE id=$1 AND coins<=1000000000-$2 RETURNING coins', [player.player_id, coins]);
        if (!credited.rowCount) throw new ApiError('balance_limit', 'Balance limit reached.', 409);
        await sql.query("INSERT INTO ledger(player_id,currency,delta,balance_after,reason,reference) VALUES($1,'coins',$2,$3,'match_reward',$4)", [player.player_id, coins, credited.rows[0]!.coins, request.matchId]);
        results.push({ playerId: player.player_id, coins, mmrDelta: 0 });
      }
      const response = { matchId: request.matchId, state: 'settled', summaryHash: request.summaryHash, results };
      await sql.query('INSERT INTO match_settlements(match_id,request,response) VALUES($1,$2::jsonb,$3::jsonb)', [request.matchId, JSON.stringify({ p2pVerdict: request }), JSON.stringify(response)]);
      await sql.query("UPDATE p2p_matches SET state='settled',terminal_request=$2::jsonb,terminal_response=$3::jsonb,finalized_at=now() WHERE match_id=$1", [request.matchId, JSON.stringify(request), JSON.stringify(response)]);
      await this.verifierLeases.finalized(sql, request.matchId, owner);
      return response;
    });
  }

  async reject(input: unknown): Promise<unknown> {
    const { request, owner } = leasedRejection(input);
    const { matchId, reason } = request;
    return this.fencedMatch(matchId, owner, async (sql, match) => {
      if (match.state === 'rejected') {
        if (!same(match.terminal_request, request)) throw new ApiError('idempotency_conflict', 'Rejection verdict is immutable.', 409);
        return match.terminal_response;
      }
      if ((owner || leasesEnabled()) && TERMINAL.has(match.state)) throw new ApiError('idempotency_conflict', 'Match has a different terminal verdict.', 409);
      if (TERMINAL.has(match.state)) throw new ApiError('match_closed', 'P2P match is already finalized.', 409);
      const players = await this.players(sql, matchId);
      await this.lockAccounts(sql, players);
      await this.verifierLeases.assertFinalization(sql, matchId, match.state, owner);
      await this.finalizeReservations(sql, matchId, [], new Map(), 'p2p.refund_rejected');
      const response = { matchId, state: 'rejected', reason, results: [] };
      await sql.query("UPDATE p2p_matches SET state='rejected',terminal_request=$2::jsonb,terminal_response=$3::jsonb,finalized_at=now() WHERE match_id=$1", [matchId, JSON.stringify(request), JSON.stringify(response)]);
      await this.verifierLeases.finalized(sql, matchId, owner);
      return response;
    });
  }

  private async finalizeReservations(sql: SqlConnection, matchId: string, consumed: ConsumedItem[], slotCounts = new Map<string, number>(),
    refundReason = 'p2p.refund_unused'): Promise<void> {
    const remaining = new Map(consumed.map((item) => [`${item.playerId}:${item.sku}`, item.uses]));
    const reservations = (await sql.query('SELECT * FROM p2p_reservations WHERE match_id=$1 AND finalized_at IS NULL ORDER BY player_id,sku,slot', [matchId])).rows;
    for (const reservation of reservations) {
      const key = `${reservation.player_id}:${reservation.sku}`;
      const used = slotCounts.get(`${reservation.player_id}:${reservation.slot}`) ?? 0;
      if (used > reservation.uses || used > (remaining.get(key) ?? 0)) throw new ApiError('consumption_mismatch', 'Verdict exceeds the signed slot allowance.', 409);
      remaining.set(key, (remaining.get(key) ?? 0) - used);
      const refund = reservation.uses - used;
      if (refund) {
        await inventoryContext(sql, refundReason, matchId, { playerId: reservation.player_id, sku: reservation.sku,
          slot: reservation.slot, reservedUses: reservation.uses, consumedUses: used });
        await sql.query('INSERT INTO inventory(player_id,sku,qty) VALUES($1,$2,$3) ON CONFLICT(player_id,sku) DO UPDATE SET qty=inventory.qty+EXCLUDED.qty', [reservation.player_id, reservation.sku, refund]);
      }
      await sql.query('UPDATE p2p_reservations SET consumed=$4,finalized_at=now() WHERE match_id=$1 AND player_id=$2 AND slot=$3', [matchId, reservation.player_id, reservation.slot, used]);
    }
    if ([...remaining.values()].some((uses) => uses > 0)) throw new ApiError('consumption_mismatch', 'Verdict exceeds held item reservations.', 409);
  }

  private async tryLockSweepMatch(sql: SqlConnection, matchId: string): Promise<MatchRow | null> {
    // Match advisory lock MUST precede the row lock, just like registration/settlement.
    // Taking candidate rows FOR UPDATE SKIP LOCKED first would invert that order and deadlock.
    const acquired = (await sql.query('SELECT pg_try_advisory_xact_lock(hashtextextended($1,0)) AS acquired', [`match:${matchId.toLowerCase()}`])).rows[0]?.acquired;
    if (acquired !== true) return null;
    // The advisory lock excludes cooperating workers; SKIP LOCKED also avoids waiting on a
    // row held by an administrative transaction which did not take the advisory lock.
    return (await sql.query('SELECT * FROM p2p_matches WHERE match_id=$1 FOR UPDATE SKIP LOCKED', [matchId])).rows[0] as MatchRow | undefined ?? null;
  }

  private async expireOne(matchId: string, skipBusy = false): Promise<boolean> {
    return this.database.transaction(async (sql) => {
      const match = skipBusy ? await this.tryLockSweepMatch(sql, matchId) : await this.lockMatch(sql, matchId);
      if (!match) return false;
      if (TERMINAL.has(match.state) || !this.deadlinePassed(match)) return false;
      await this.expireLocked(sql, match);
      return true;
    });
  }
  private async expireLocked(sql: SqlConnection, match: MatchRow): Promise<void> {
    const matchId = match.match_id;
    const players = await this.players(sql, matchId);
    await this.lockAccounts(sql, players);
    await this.finalizeReservations(sql, matchId, [], new Map(), 'p2p.refund_expired');
    const response = { matchId, state: 'expired', results: [] };
    await sql.query("UPDATE p2p_matches SET state='expired',terminal_response=$2::jsonb,finalized_at=now() WHERE match_id=$1", [matchId, JSON.stringify(response)]);
  }

  async sweepExpired(): Promise<{ expired: number }> {
    if (this.sweeping) return { expired: 0 };
    this.sweeping = true;
    let expired = 0;
    const stopAfter = performance.now() + EXPIRY_SWEEP_BUDGET_MS;
    try {
      const candidates = () => this.database.query(EXPIRY_CANDIDATES_SQL,
        [this.sweepCursor?.expiresAt ?? null, this.sweepCursor?.matchId ?? null]);
      let matches = (await candidates()).rows;
      if (!matches.length && this.sweepCursor) {
        this.sweepCursor = undefined;
        matches = (await candidates()).rows;
      }
      let attempted = 0;
      for (const match of matches.slice(0, EXPIRY_BATCH_SIZE)) {
        if (performance.now() >= stopAfter) break; // Soft budget; never interrupt an in-flight transaction.
        ++attempted;
        // Move past even a poison/busy candidate, so a failing first page cannot starve later
        // matches indefinitely. Cursor wraps; failed reservations are never marked finalized.
        if (typeof match.expires_at_cursor === 'string' && match.expires_at_cursor.length > 0 && match.expires_at_cursor.length <= 64 && typeof match.match_id === 'string') {
          this.sweepCursor = { expiresAt: match.expires_at_cursor, matchId: match.match_id };
        }
        try {
          identifier(match.match_id, 'match ID', 8, 128);
          if (await this.expireOne(match.match_id, true)) ++expired;
        } catch (error) {
          // Database.transaction rolls back this whole refund+finalization before we continue.
          // The durable unfinalized rows will be retried after the bounded cursor wraps.
          expiryFailure('p2p_expiry_candidate_failed', error, match.match_id);
        }
      }
      if (attempted === matches.length && matches.length < EXPIRY_BATCH_SIZE) this.sweepCursor = undefined;
      return { expired };
    } finally { this.sweeping = false; }
  }
}
