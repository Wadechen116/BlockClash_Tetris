import { Inject, Injectable, OnModuleDestroy, OnModuleInit } from '@nestjs/common';
import { isDeepStrictEqual } from 'node:util';
import { Database, SqlConnection } from '../database';
import { ApiError } from '../errors';
import { inventoryContext } from '../inventory-ledger';
import { CURRENCY_POLICY } from '../currency-policy';
import { itemRules } from '../item-rules';
import { commitInput, consumption, matchId, releaseInput, reserveInput, Reserve } from './contracts';

interface MatchRow { match_id: string; worker_id: string; rules_version: string; request: Reserve;
  reserve_response: any; state: string; expires_at: Date; terminal_request: unknown; terminal_response: any }
type Outcome = { value: any; error?: never } | { error: ApiError; value?: never };
const finish = (outcome: Outcome) => { if (outcome.error) throw outcome.error; return outcome.value; };
function error(code: string, message: string, status = 409): ApiError { return new ApiError(code, message, status); }

@Injectable()
export class OnlineService implements OnModuleInit, OnModuleDestroy {
  private timer?: NodeJS.Timeout;
  private sweeping = false;
  private cursor?: { expires: string; id: string };
  constructor(@Inject(Database) private readonly database: Database) {}
  onModuleInit(): void {
    // Cleanup remains enabled when route admission is disabled: existing holdings must expire.
    this.timer = setInterval(() => { this.sweepExpired().catch(() => this.logFailure()); }, 5000);
    this.timer.unref();
  }
  onModuleDestroy(): void { if (this.timer) clearInterval(this.timer); }
  private logFailure(): void {
    try { console.warn(JSON.stringify({ event: 'online_reservation_expiry_failed' })); }
    catch { /* A failed log sink must not prevent later durable refunds. */ }
  }
  private async lock(sql: SqlConnection, id: string, skip = false): Promise<MatchRow | undefined> {
    if (skip) {
      if ((await sql.query('SELECT pg_try_advisory_xact_lock(hashtextextended($1,0)) AS acquired', [`match:${id}`])).rows[0]?.acquired !== true) return undefined;
    } else await sql.query('SELECT pg_advisory_xact_lock(hashtextextended($1,0))', [`match:${id}`]);
    return (await sql.query(`SELECT * FROM online_matches WHERE match_id=$1 FOR UPDATE${skip ? ' SKIP LOCKED' : ''}`, [id])).rows[0] as MatchRow | undefined;
  }
  private async accounts(sql: SqlConnection, request: Reserve): Promise<void> {
    for (const id of request.players.map((row) => row.playerId).sort()) {
      if (!(await sql.query('SELECT id FROM accounts WHERE id=$1 FOR UPDATE', [id])).rowCount) throw error('player_not_found', 'Participant account is unavailable.', 404);
    }
  }
  private async expired(sql: SqlConnection, id: string): Promise<boolean> {
    // A fresh wall-clock query after locks avoids transaction-start-time and lock-wait races.
    return (await sql.query('SELECT expires_at<=clock_timestamp() AS expired FROM online_matches WHERE match_id=$1', [id])).rows[0]?.expired === true;
  }
  private async finalize(sql: SqlConnection, row: MatchRow, used: Map<string, number>, reason: string): Promise<void> {
    const holdings = (await sql.query('SELECT player_id,slot,sku,uses FROM online_reservations WHERE match_id=$1 AND finalized_at IS NULL ORDER BY player_id,slot', [row.match_id])).rows;
    for (const holding of holdings) {
      const count = used.get(`${holding.player_id}:${holding.slot}`) ?? 0;
      if (count > holding.uses) throw error('invalid_request', 'Use exceeds held allowance.', 400);
      const refund = holding.uses - count;
      if (refund) {
        await inventoryContext(sql, reason, row.match_id, { slot: holding.slot, sku: holding.sku, reservedUses: holding.uses, consumedUses: count });
        await sql.query('INSERT INTO inventory(player_id,sku,qty) VALUES($1,$2,$3) ON CONFLICT(player_id,sku) DO UPDATE SET qty=inventory.qty+EXCLUDED.qty', [holding.player_id, holding.sku, refund]);
      }
      await sql.query('UPDATE online_reservations SET consumed=$4,finalized_at=clock_timestamp() WHERE match_id=$1 AND player_id=$2 AND slot=$3', [row.match_id, holding.player_id, holding.slot, count]);
    }
  }
  private async terminal(sql: SqlConnection, row: MatchRow, state: string, request: unknown, response: unknown): Promise<void> {
    await sql.query('UPDATE online_matches SET state=$2,terminal_request=$3::jsonb,terminal_response=$4::jsonb,finalized_at=clock_timestamp() WHERE match_id=$1', [row.match_id, state, JSON.stringify(request), JSON.stringify(response)]);
    row.state = state; row.terminal_request = request; row.terminal_response = response;
  }
  private async expire(sql: SqlConnection, row: MatchRow): Promise<any> {
    await this.finalize(sql, row, new Map(), 'online.refund_expired');
    const response = { matchId: row.match_id, state: 'expired', reason: 'deadline' };
    await this.terminal(sql, row, 'expired', null, response); return response;
  }

  async reserve(input: unknown): Promise<any> {
    const request = reserveInput(input);
    return this.database.transaction(async (sql) => {
      const prior = await this.lock(sql, request.matchId);
      if (prior) {
        if (!isDeepStrictEqual(prior.request, request)) throw error('idempotency_conflict', 'Match reservation request is immutable.');
        return prior.reserve_response;
      }
      const collision = await sql.query(`SELECT 1 FROM match_settlements WHERE lower(match_id)=$1
        UNION ALL SELECT 1 FROM p2p_matches WHERE lower(match_id)=$1
        UNION ALL SELECT 1 FROM item_consumptions WHERE lower(context->>'matchId')=$1 LIMIT 1`, [request.matchId]);
      if (collision.rowCount) throw error('idempotency_conflict', 'Match ID already belongs to another workflow.');
      await this.accounts(sql, request);
      for (const sku of [...new Set(request.players.flatMap((player) => player.items.map((item) => item.sku)))].sort()) {
        const item = (await sql.query('SELECT kind,stackable,active FROM catalog WHERE sku=$1 FOR SHARE', [sku])).rows[0];
        if (!item || item.kind !== 'item' || item.stackable !== true || item.active !== true) throw error('item_unavailable', 'Item is not available for reservation.');
      }
      const row = (await sql.query('INSERT INTO online_matches(match_id,worker_id,rules_version,request) VALUES($1,$2,$3,$4::jsonb) RETURNING *', [request.matchId, request.workerId, request.rulesVersion, JSON.stringify(request)])).rows[0] as MatchRow;
      for (let index = 0; index < request.players.length; index++) {
        const player = request.players[index]!;
        await sql.query('INSERT INTO online_match_players(match_id,player_id,team,player_order) VALUES($1,$2,$3,$4)', [request.matchId, player.playerId, player.team, index]);
        for (const allowance of player.items) {
          await inventoryContext(sql, 'online.reserve', request.matchId, { playerId: player.playerId, ...allowance });
          const debit = await sql.query('UPDATE inventory SET qty=qty-$3 WHERE player_id=$1 AND sku=$2 AND qty>=$3 RETURNING qty', [player.playerId, allowance.sku, allowance.uses]);
          if (!debit.rowCount) throw error('inventory_insufficient', 'Participant allowance is unavailable.');
          await sql.query('INSERT INTO online_reservations(match_id,player_id,slot,sku,uses) VALUES($1,$2,$3,$4,$5)', [request.matchId, player.playerId, allowance.slot, allowance.sku, allowance.uses]);
        }
      }
      const response = { matchId: request.matchId, state: 'reserved', expiresAt: Math.floor(row.expires_at.getTime() / 1000), players: request.players, rules: itemRules() };
      await sql.query('UPDATE online_matches SET reserve_response=$2::jsonb WHERE match_id=$1', [request.matchId, JSON.stringify(response)]);
      return response;
    });
  }

  async commit(input: unknown): Promise<any> {
    const request = commitInput(input);
    const outcome = await this.database.transaction<Outcome>(async (sql) => {
      const row = await this.lock(sql, request.matchId);
      if (!row) throw error('reservation_not_found', 'Reservation is unavailable.', 404);
      if (row.state === 'settled') {
        if (!isDeepStrictEqual(row.terminal_request, request)) throw error('idempotency_conflict', 'Commit outcome is immutable.');
        return { value: row.terminal_response };
      }
      if (row.state === 'expired') return { error: error('reservation_expired', 'Reservation has expired.') };
      if (row.state !== 'reserved') throw error('reservation_closed', 'Reservation is closed.');
      await this.accounts(sql, row.request);
      if (await this.expired(sql, row.match_id)) {
        await this.expire(sql, row);
        return { error: error('reservation_expired', 'Reservation expired and allowances were refunded.') };
      }
      const used = consumption(request, row.request);
      await this.finalize(sql, row, used, 'online.refund_unused');
      const results: { playerId: string; coins: number; mmrDelta: number }[] = [];
      for (const result of request.results) {
        const reward = result.won ? CURRENCY_POLICY.matchRewards.win : CURRENCY_POLICY.matchRewards.other;
        const credited = await sql.query('UPDATE accounts SET coins=coins+$2 WHERE id=$1 AND coins<=1000000000-$2 RETURNING coins', [result.playerId, reward]);
        if (!credited.rowCount) throw error('balance_limit', 'Balance limit reached.');
        await sql.query('INSERT INTO ledger(player_id,currency,delta,balance_after,reason,reference) VALUES($1,$2,$3,$4,$5,$6)', [result.playerId, 'coins', reward, credited.rows[0]!.coins, 'match_reward', row.match_id]);
        results.push({ playerId: result.playerId, coins: reward, mmrDelta: 0 });
      }
      const response = { matchId: row.match_id, state: 'settled', results };
      await this.terminal(sql, row, 'settled', request, response);
      return { value: response };
    });
    return finish(outcome);
  }

  async release(input: unknown): Promise<any> {
    const request = releaseInput(input);
    return this.database.transaction(async (sql) => {
      const row = await this.lock(sql, request.matchId);
      if (!row) throw error('reservation_not_found', 'Reservation is unavailable.', 404);
      if (row.state === 'released') {
        if (!isDeepStrictEqual(row.terminal_request, request)) throw error('idempotency_conflict', 'Release reason is immutable.');
        return row.terminal_response;
      }
      if (row.state === 'expired') return row.terminal_response;
      if (row.state !== 'reserved') throw error('reservation_closed', 'Settled reservation cannot be released.');
      await this.accounts(sql, row.request);
      if (await this.expired(sql, row.match_id)) return this.expire(sql, row);
      await this.finalize(sql, row, new Map(), 'online.refund_released');
      const response = { matchId: row.match_id, state: 'released', reason: request.reason };
      await this.terminal(sql, row, 'released', request, response); return response;
    });
  }

  async reservation(value: unknown): Promise<any> {
    const id = matchId(value);
    return this.database.transaction(async (sql) => {
      const row = await this.lock(sql, id);
      if (!row) throw error('reservation_not_found', 'Reservation is unavailable.', 404);
      if (row.state === 'reserved') {
        await this.accounts(sql, row.request);
        if (await this.expired(sql, id)) await this.expire(sql, row);
      }
      return { matchId: id, workerId: row.worker_id, rulesVersion: row.rules_version, state: row.state,
        expiresAt: Math.floor(row.expires_at.getTime() / 1000), players: row.request.players, terminal: row.terminal_response };
    });
  }

  async sweepExpired(): Promise<{ expired: number }> {
    if (this.sweeping) return { expired: 0 };
    this.sweeping = true; let expired = 0;
    try {
      const candidates = () => this.database.query(`SELECT match_id,expires_at::text AS expiry_cursor FROM online_matches
        WHERE state='reserved' AND expires_at<=clock_timestamp()
        AND ($1::timestamptz IS NULL OR (expires_at,match_id)>($1::timestamptz,$2::uuid)) ORDER BY expires_at,match_id LIMIT 50`, [this.cursor?.expires ?? null, this.cursor?.id ?? null]);
      let rows = (await candidates()).rows;
      if (!rows.length && this.cursor) { this.cursor = undefined; rows = (await candidates()).rows; }
      const stop = performance.now() + 25000; let attempted = 0;
      for (const candidate of rows) {
        if (performance.now() >= stop) break;
        attempted++; this.cursor = { expires: candidate.expiry_cursor, id: candidate.match_id };
        try {
          const done = await this.database.transaction(async (sql) => {
            const row = await this.lock(sql, matchId(candidate.match_id), true);
            if (!row || row.state !== 'reserved') return false;
            await this.accounts(sql, row.request);
            if (!await this.expired(sql, row.match_id)) return false;
            await this.expire(sql, row); return true;
          });
          if (done) expired++;
        } catch { this.logFailure(); }
      }
      if (attempted === rows.length && rows.length < 50) this.cursor = undefined;
      return { expired };
    } finally { this.sweeping = false; }
  }
}
