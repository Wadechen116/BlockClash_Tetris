import { Inject, Injectable } from '@nestjs/common';
import type { QueryResultRow } from 'pg';
import { Database, SqlConnection } from '../database';
import { EconomyService } from '../economy.service';
import { ApiError } from '../errors';
import { identifier, uuid } from '../validation';
import { catalogCreate, catalogPatch, pageInput } from './validation';
import { CATALOG_LOCALIZED_SQL, localizedCatalog } from '../catalog-localization';
import type { CatalogTranslationPatch } from '../catalog-localization';

const columns = 'sku,name,kind,price,currency,stackable,description,active,version';
function item(row: QueryResultRow, translations: unknown = row.localized) {
  return { sku: row.sku, name: row.name, kind: row.kind, price: Number(row.price), currency: row.currency,
    stackable: row.stackable, description: row.description, active: row.active, version: row.version,
    localized: localizedCatalog(row.name, row.description, translations) };
}
function timestamp(value: unknown): string {
  return value instanceof Date ? value.toISOString() : String(value);
}

@Injectable()
export class AdminService {
  constructor(@Inject(Database) private readonly database: Database,
    @Inject(EconomyService) private readonly economy: EconomyService) {}

  private async audit(sql: SqlConnection, actor: string, action: string, target: string, details: unknown): Promise<void> {
    if (!/^key:[0-9a-f]{16}$/.test(actor)) throw new ApiError('admin_unauthorized', 'Administrator authentication is required.', 403);
    await sql.query('INSERT INTO admin_audit(actor,action,target,details) VALUES($1,$2,$3,$4::jsonb)',
      [actor, action, target, JSON.stringify(details)]);
  }

  async catalog() {
    const result = await this.database.query(`SELECT ${columns},${CATALOG_LOCALIZED_SQL} FROM catalog ORDER BY kind,sku`);
    return { items: result.rows.map((row) => item(row)) };
  }

  private async changeTranslations(sql: SqlConnection, sku: string, changes: CatalogTranslationPatch = {}): Promise<void> {
    for (const [locale, value] of Object.entries(changes)) {
      if (value === null) await sql.query('DELETE FROM catalog_localizations WHERE sku=$1 AND locale=$2', [sku, locale]);
      else if (value) await sql.query(`INSERT INTO catalog_localizations(sku,locale,name,description) VALUES($1,$2,$3,$4)
        ON CONFLICT(sku,locale) DO UPDATE SET name=EXCLUDED.name,description=EXCLUDED.description`,
      [sku, locale, value.name, value.description]);
    }
  }

  async create(value: unknown, actor: string) {
    const request = catalogCreate(value);
    return this.database.transaction(async (sql) => {
      const result = await sql.query(`INSERT INTO catalog(sku,name,kind,price,currency,stackable,description,active)
        VALUES($1,$2,$3,$4,$5,$6,$7,$8) ON CONFLICT(sku) DO NOTHING RETURNING ${columns}`,
      [request.sku, request.name, request.kind, request.price, request.currency, request.stackable, request.description, request.active]);
      if (!result.rows[0]) throw new ApiError('catalog_exists', 'This SKU already exists.', 409);
      await this.changeTranslations(sql, request.sku, request.localized);
      const created = item(result.rows[0], request.localized);
      await this.audit(sql, actor, 'catalog.create', request.sku, { after: created });
      return { item: created };
    });
  }

  async update(skuValue: unknown, value: unknown, actor: string) {
    const sku = identifier(skuValue, 'SKU', 1, 64);
    const request = catalogPatch(value);
    return this.database.transaction(async (sql) => {
      const current = (await sql.query(`SELECT ${columns} FROM catalog WHERE sku=$1 FOR UPDATE`, [sku])).rows[0];
      if (!current) throw new ApiError('item_not_found', 'Catalog item does not exist.', 404);
      if (current.version !== request.expectedVersion) throw new ApiError('version_conflict', 'Catalog item changed. Reload it before editing.', 409);
      // Read translations only AFTER acquiring the base-row lock. A separate READ COMMITTED
      // statement sees a previous editor's committed translations after any FOR UPDATE wait.
      const translations = (await sql.query('SELECT locale,name,description FROM catalog_localizations WHERE sku=$1 ORDER BY locale', [sku])).rows;
      const beforeTranslations: Record<string, unknown> = Object.fromEntries(translations.map((row) => [row.locale, { name: row.name, description: row.description }]));
      const afterTranslations = { ...beforeTranslations };
      for (const [locale, value] of Object.entries(request.localized ?? {})) {
        if (value === null) delete afterTranslations[locale];
        else afterTranslations[locale] = value;
      }
      const values: unknown[] = [sku, request.expectedVersion];
      const updates: string[] = ['version=version+1'];
      // The only interpolated column names come from this fixed, internal allowlist.
      for (const field of ['name', 'price', 'description', 'active'] as const) {
        if (request[field] !== undefined) { values.push(request[field]); updates.push(`${field}=$${values.length}`); }
      }
      const changed = (await sql.query(`UPDATE catalog SET ${updates.join(',')} WHERE sku=$1 AND version=$2 RETURNING ${columns}`, values)).rows[0];
      if (!changed) throw new ApiError('version_conflict', 'Catalog item changed. Reload it before editing.', 409);
      await this.changeTranslations(sql, sku, request.localized);
      const after = item(changed, afterTranslations);
      await this.audit(sql, actor, 'catalog.update', sku, { before: item(current, beforeTranslations), after });
      return { item: after };
    });
  }

  async orders(value: unknown) {
    const { limit, offset, playerId } = pageInput(value, true);
    const query = `SELECT player_id,purchase_id,sku,qty,unit_price,currency,created_at FROM purchases
      ${playerId ? 'WHERE player_id=$3' : ''} ORDER BY created_at DESC,player_id,purchase_id LIMIT $1 OFFSET $2`;
    const result = await this.database.query(query, playerId ? [limit, offset, playerId] : [limit, offset]);
    return { orders: result.rows.map((row) => ({ playerId: row.player_id, purchaseId: row.purchase_id, sku: row.sku,
      qty: row.qty, unitPrice: Number(row.unit_price), currency: row.currency, createdAt: timestamp(row.created_at) })), limit, offset };
  }

  async profile(playerId: unknown) { return { profile: await this.economy.profile(uuid(playerId)) }; }

  async auditLog(value: unknown) {
    const { limit, offset } = pageInput(value);
    const result = await this.database.query('SELECT id,actor,action,target,details,created_at FROM admin_audit ORDER BY id DESC LIMIT $1 OFFSET $2', [limit, offset]);
    return { entries: result.rows.map((row) => ({ id: String(row.id), actor: row.actor, action: row.action,
      target: row.target, details: row.details, createdAt: timestamp(row.created_at) })), limit, offset };
  }
}
