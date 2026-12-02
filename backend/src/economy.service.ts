import { Inject, Injectable } from '@nestjs/common';
import type { CatalogItem, ItemUseContext, MatchResult, Profile, PurchaseInput } from './contracts';
import { Database, SqlConnection } from './database';
import { ApiError } from './errors';
import { equipInput, identifier, purchaseInput, resultsInput, uuid } from './validation';
import { itemRules } from './item-rules';
import { presentationFor } from './presentation';
import { inventoryContext } from './inventory-ledger';
import { CURRENCY_POLICY, walletPolicy, WalletPolicy } from './currency-policy';
import { CATALOG_LOCALIZED_SQL, localizedCatalog } from './catalog-localization';

@Injectable()
export class EconomyService {
  constructor(@Inject(Database) private readonly database: Database) {}

  async profile(playerId: string, sql: SqlConnection = this.database): Promise<Profile> {
    const { rows } = await sql.query(`SELECT a.id,a.name,a.coins,a.gems,a.mmr,a.theme,a.skin,
      COALESCE((SELECT jsonb_agg(jsonb_build_object('sku',i.sku,'qty',i.qty) ORDER BY i.sku)
        FROM inventory i WHERE i.player_id=a.id AND i.qty>0),'[]'::jsonb) AS inventory
      FROM accounts a WHERE a.id=$1`, [uuid(playerId)]);
    const row = rows[0];
    if (!row) throw new ApiError('player_not_found', 'Player does not exist.', 404);
    return { id: row.id, name: row.name, coins: Number(row.coins), gems: Number(row.gems), mmr: row.mmr,
      equipped: { theme: row.theme, skin: row.skin },
      inventory: row.inventory as Profile['inventory'] };
  }

  async catalog(): Promise<{ items: CatalogItem[]; rules: ReturnType<typeof itemRules>; walletPolicy: WalletPolicy }> {
    const { rows } = await this.database.query(`SELECT sku,name,kind,price,currency,stackable,description,
      ${CATALOG_LOCALIZED_SQL} FROM catalog WHERE active=true ORDER BY kind,price,sku`);
    return { items: rows.map((row) => ({ ...row, price: Number(row.price),
      localized: localizedCatalog(row.name, row.description, row.localized),
      presentation: presentationFor(row.sku, row.kind) }) as CatalogItem), rules: itemRules(), walletPolicy: walletPolicy() };
  }

  private async lockPlayer(sql: SqlConnection, playerId: string): Promise<void> {
    if (!(await sql.query('SELECT id FROM accounts WHERE id=$1 FOR UPDATE', [uuid(playerId)])).rowCount) {
      throw new ApiError('player_not_found', 'Player does not exist.', 404);
    }
  }

  async purchase(playerId: string, input: PurchaseInput): Promise<{ purchaseId: string; profile: Profile }> {
    const request = purchaseInput(input);
    return this.database.transaction(async (sql) => {
      await this.lockPlayer(sql, playerId);
      const prior = (await sql.query('SELECT sku,qty,response FROM purchases WHERE player_id=$1 AND purchase_id=$2', [playerId, request.purchaseId])).rows[0];
      if (prior) {
        if (prior.sku !== request.sku || prior.qty !== request.qty) throw new ApiError('idempotency_conflict', 'Purchase ID is already bound to another request.', 409);
        return prior.response;
      }
      const item = (await sql.query('SELECT * FROM catalog WHERE sku=$1 AND active=true FOR SHARE', [request.sku])).rows[0];
      if (!item) throw new ApiError('item_not_found', 'Item is unavailable.', 404);
      if (!item.stackable && request.qty !== 1) throw new ApiError('invalid_quantity', 'This item can only be purchased once.');
      const owned = (await sql.query('SELECT qty FROM inventory WHERE player_id=$1 AND sku=$2', [playerId, request.sku])).rows[0]?.qty ?? 0;
      // Reservations remove units from available inventory temporarily. Include them in the
      // capacity check so refunding a pending match cannot overflow the inventory constraint.
      const reserved = Number((await sql.query('SELECT COALESCE(sum(uses),0) AS qty FROM p2p_reservations WHERE player_id=$1 AND sku=$2 AND finalized_at IS NULL', [playerId, request.sku])).rows[0]?.qty ?? 0)
        + Number((await sql.query('SELECT COALESCE(sum(uses),0) AS qty FROM online_reservations WHERE player_id=$1 AND sku=$2 AND finalized_at IS NULL', [playerId, request.sku])).rows[0]?.qty ?? 0);
      if (!item.stackable && owned > 0) throw new ApiError('already_owned', 'This item is already owned.', 409);
      if (owned + reserved + request.qty > 1000000) throw new ApiError('inventory_limit', 'Inventory limit reached.', 409);
      if (item.currency !== 'coins' && item.currency !== 'gems') throw new ApiError('invalid_catalog', 'Item is unavailable.', 503);
      const cost = Number(item.price) * request.qty;
      const currency: 'coins' | 'gems' = item.currency;
      const debit = await sql.query(`UPDATE accounts SET ${currency}=${currency}-$2 WHERE id=$1 AND ${currency}>=$2 RETURNING ${currency} AS balance`, [playerId, cost]);
      if (!debit.rowCount) throw new ApiError('insufficient_funds', 'Insufficient balance.', 409);
      await inventoryContext(sql, 'purchase', request.purchaseId, { sku: request.sku, quantity: request.qty });
      await sql.query('INSERT INTO inventory(player_id,sku,qty) VALUES($1,$2,$3) ON CONFLICT(player_id,sku) DO UPDATE SET qty=inventory.qty+EXCLUDED.qty', [playerId, request.sku, request.qty]);
      await sql.query('INSERT INTO ledger(player_id,currency,delta,balance_after,reason,reference) VALUES($1,$2,$3,$4,$5,$6)',
        [playerId, currency, -cost, debit.rows[0]!.balance, 'purchase', request.purchaseId]);
      const response = { purchaseId: request.purchaseId, profile: await this.profile(playerId, sql) };
      await sql.query('INSERT INTO purchases(player_id,purchase_id,sku,qty,unit_price,currency,catalog_version,response) VALUES($1,$2,$3,$4,$5,$6,$7,$8::jsonb)',
        [playerId, request.purchaseId, request.sku, request.qty, item.price, currency, item.version, JSON.stringify(response)]);
      return response;
    });
  }

  async equip(playerId: string, input: { slot: 'theme' | 'skin'; sku: string }): Promise<Profile> {
    const request = equipInput(input);
    return this.database.transaction(async (sql) => {
      await this.lockPlayer(sql, playerId);
      const item = (await sql.query('SELECT c.kind FROM inventory i JOIN catalog c USING(sku) WHERE i.player_id=$1 AND i.sku=$2 AND i.qty>0', [playerId, request.sku])).rows[0];
      if (!item || item.kind !== request.slot) throw new ApiError('not_owned', 'An owned item matching this slot is required.', 409);
      await sql.query(`UPDATE accounts SET ${request.slot}=$2 WHERE id=$1`, [playerId, request.sku]);
      return this.profile(playerId, sql);
    });
  }

  // INTERNAL ONLY. The game worker must validate match, target, cooldown and duration before calling.
  async consumeItem(playerId: string, sku: string, useId: string, context: ItemUseContext): Promise<{ useId: string; sku: string; profile: Profile }> {
    identifier(sku, 'SKU', 1, 64);
    identifier(useId, 'use ID', 8, 128);
    const binding = { matchId: identifier(context?.matchId, 'match ID', 8, 128),
      targetId: uuid(context?.targetId), rulesVersion: identifier(context?.rulesVersion, 'rules version', 1, 64) };
    return this.database.transaction(async (sql) => {
      // Serialize before account locking with online reservation/expiry/finalization.
      // The cast preserves compatibility with legacy non-UUID match identifiers.
      await sql.query('SELECT pg_advisory_xact_lock(hashtextextended($1,0))', [`match:${binding.matchId.toLowerCase()}`]);
      if ((await sql.query('SELECT match_id FROM online_matches WHERE match_id::text=$1', [binding.matchId.toLowerCase()])).rowCount) {
        throw new ApiError('reservation_required', 'Reserved matches require the reservation settlement workflow.', 409);
      }
      if ((await sql.query('SELECT match_id FROM p2p_matches WHERE match_id=$1', [binding.matchId])).rowCount) {
        throw new ApiError('p2p_verification_required', 'P2P matches require the verified settlement workflow.', 409);
      }
      await this.lockPlayer(sql, playerId);
      const prior = (await sql.query('SELECT sku,context,response FROM item_consumptions WHERE player_id=$1 AND use_id=$2', [playerId, useId])).rows[0];
      if (prior) {
        if (prior.sku !== sku || prior.context.matchId !== binding.matchId || prior.context.targetId !== binding.targetId
          || prior.context.rulesVersion !== binding.rulesVersion) throw new ApiError('idempotency_conflict', 'Use ID is already bound to another item or match context.', 409);
        return prior.response;
      }
      await inventoryContext(sql, 'item_consume', useId, { sku, ...binding });
      const debit = await sql.query("UPDATE inventory i SET qty=qty-1 FROM catalog c WHERE i.sku=c.sku AND i.player_id=$1 AND i.sku=$2 AND i.qty>0 AND c.kind='item' AND c.stackable=true AND c.active=true RETURNING i.qty", [playerId, sku]);
      if (!debit.rowCount) throw new ApiError('not_owned', 'A usable item is required.', 409);
      const response = { useId, sku, profile: await this.profile(playerId, sql) };
      await sql.query('INSERT INTO item_consumptions(player_id,use_id,sku,context,response) VALUES($1,$2,$3,$4::jsonb,$5::jsonb)', [playerId, useId, sku, JSON.stringify(binding), JSON.stringify(response)]);
      return response;
    });
  }

  // INTERNAL ONLY. Call only with authoritative, authenticated worker results.
  // No public controller maps to this function; never trust client-reported wins.
  async settleMatch(matchId: string, results: MatchResult[]): Promise<{ matchId: string; results: { playerId: string; coins: number; mmrDelta: number }[] }> {
    identifier(matchId, 'match ID', 8, 128);
    const canonical = resultsInput(results).sort((a, b) => a.playerId.localeCompare(b.playerId));
    return this.database.transaction(async (sql) => {
      await sql.query('SELECT pg_advisory_xact_lock(hashtextextended($1,0))', [`match:${matchId.toLowerCase()}`]);
      if ((await sql.query('SELECT match_id FROM online_matches WHERE match_id::text=$1', [matchId.toLowerCase()])).rowCount) {
        throw new ApiError('reservation_required', 'Reserved matches require the reservation settlement workflow.', 409);
      }
      if ((await sql.query('SELECT match_id FROM p2p_matches WHERE match_id=$1', [matchId])).rowCount) {
        throw new ApiError('p2p_verification_required', 'P2P matches require the verified settlement workflow.', 409);
      }
      const prior = (await sql.query('SELECT request,response FROM match_settlements WHERE match_id=$1', [matchId])).rows[0];
      if (prior) {
        if (JSON.stringify(prior.request) !== JSON.stringify(canonical)) {
          // jsonb key ordering is not JavaScript insertion order; compare typed values.
          const old = prior.request as MatchResult[];
          if (old.length !== canonical.length || old.some((row, index) => row.playerId !== canonical[index]!.playerId || row.won !== canonical[index]!.won)) {
            throw new ApiError('idempotency_conflict', 'Match ID is already settled with different results.', 409);
          }
        }
        return prior.response;
      }
      const credited: { playerId: string; coins: number; mmrDelta: number }[] = [];
      for (const result of canonical) {
        await this.lockPlayer(sql, result.playerId);
        const reward = result.won ? CURRENCY_POLICY.matchRewards.win : CURRENCY_POLICY.matchRewards.other;
        const updated = await sql.query('UPDATE accounts SET coins=coins+$2 WHERE id=$1 AND coins<=1000000000-$2 RETURNING coins', [result.playerId, reward]);
        if (!updated.rowCount) throw new ApiError('balance_limit', 'Balance limit reached.', 409);
        await sql.query('INSERT INTO ledger(player_id,currency,delta,balance_after,reason,reference) VALUES($1,$2,$3,$4,$5,$6)',
          [result.playerId, 'coins', reward, updated.rows[0]!.coins, 'match_reward', matchId]);
        credited.push({ playerId: result.playerId, coins: reward, mmrDelta: 0 });
      }
      const response = { matchId, results: credited };
      await sql.query('INSERT INTO match_settlements(match_id,request,response) VALUES($1,$2::jsonb,$3::jsonb)', [matchId, JSON.stringify(canonical), JSON.stringify(response)]);
      return response;
    });
  }
}
