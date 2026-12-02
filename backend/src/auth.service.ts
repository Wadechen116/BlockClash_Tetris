import { Inject, Injectable } from '@nestjs/common';
import { createHash, randomBytes, randomUUID } from 'node:crypto';
import { Database } from './database';
import { EconomyService } from './economy.service';
import { ApiError } from './errors';
import { playerName } from './validation';
import type { Profile } from './contracts';
import { inventoryContext } from './inventory-ledger';
import { CURRENCY_POLICY } from './currency-policy';

export function hashToken(token: string): string { return createHash('sha256').update(token, 'utf8').digest('hex'); }

@Injectable()
export class AuthService {
  constructor(@Inject(Database) private readonly database: Database,
    @Inject(EconomyService) private readonly economy: EconomyService) {}

  async createGuest(name: string): Promise<{ playerId: string; token: string; profile: Profile }> {
    const validName = playerName(name);
    const ttl = Number(process.env.SESSION_TTL_SECONDS ?? 2592000);
    if (!Number.isSafeInteger(ttl) || ttl < 300 || ttl > 31536000) throw new Error('Invalid SESSION_TTL_SECONDS configuration.');
    const token = randomBytes(32).toString('hex');
    const playerId = randomUUID();
    return this.database.transaction(async (sql) => {
      // Development guest grant, journaled once. Not a real-money entitlement.
      await sql.query('INSERT INTO accounts(id,name,coins) VALUES($1,$2,$3)', [playerId, validName, CURRENCY_POLICY.initialGrant]);
      await inventoryContext(sql, 'guest_grant', 'initial', { sku: 'neon' });
      await sql.query('INSERT INTO inventory(player_id,sku,qty) VALUES($1,$2,1)', [playerId, 'neon']);
      await sql.query("INSERT INTO ledger(player_id,currency,delta,balance_after,reason,reference) VALUES($1,'coins',$2,$2,'guest_grant','initial')", [playerId, CURRENCY_POLICY.initialGrant]);
      await sql.query("INSERT INTO sessions(token_hash,player_id,expires_at) VALUES($1,$2,now()+$3*interval '1 second')", [hashToken(token), playerId, ttl]);
      return { playerId, token, profile: await this.economy.profile(playerId, sql) };
    });
  }

  async authenticate(token: string): Promise<Profile> {
    if (!/^[a-f0-9]{64}$/.test(token)) throw new ApiError('invalid_token', 'Authentication is required.', 401);
    const session = (await this.database.query('SELECT player_id FROM sessions WHERE token_hash=$1 AND expires_at>now()', [hashToken(token)])).rows[0];
    if (!session) throw new ApiError('invalid_token', 'Session is invalid or expired.', 401);
    return this.economy.profile(session.player_id);
  }

  async revoke(token: string): Promise<void> {
    if (!/^[a-f0-9]{64}$/.test(token)) throw new ApiError('invalid_token', 'Authentication is required.', 401);
    await this.database.query('DELETE FROM sessions WHERE token_hash=$1', [hashToken(token)]);
  }
}
