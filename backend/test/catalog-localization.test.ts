import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { Database, SqlConnection } from '../src/database';
import { AdminService } from '../src/admin/admin.service';
import { catalogCreate, catalogPatch } from '../src/admin/validation';
import { EconomyService } from '../src/economy.service';
import { localizedCatalog } from '../src/catalog-localization';

const actor = 'key:0123456789abcdef';
const create = { sku: 'localization_test', name: '基本名稱', description: '基本說明', kind: 'theme', price: 25,
  currency: 'coins', stackable: false, active: true };

/** Sequential transactional SQL-protocol double, not a PostgreSQL lock/isolation simulator. */
class CatalogDatabase {
  rows = new Map<string, Record<string, any>>();
  translations = new Map<string, { name: string; description: string }>();
  audit: any[] = [];
  failAudit = false;
  calls: { text: string; values: unknown[] }[] = [];
  private serial = Promise.resolve();
  database(): Database { return this as unknown as Database; }
  async transaction<T>(work: (sql: SqlConnection) => Promise<T>): Promise<T> {
    const previous = this.serial;
    let release!: () => void;
    this.serial = new Promise<void>((resolve) => { release = resolve; });
    await previous;
    const saved = structuredClone({ rows: this.rows, translations: this.translations, audit: this.audit });
    try { return await work(this as unknown as SqlConnection); }
    catch (error) { Object.assign(this, saved); throw error; }
    finally { release(); }
  }
  async query(text: string, values: unknown[] = []) {
    this.calls.push({ text, values: structuredClone(values) });
    const sku = String(values[0]);
    let result: any[] = [];
    if (text.startsWith('INSERT INTO catalog(')) {
      if (!this.rows.has(sku)) {
        const [sku, name, kind, price, currency, stackable, description, active] = values;
        const row = { sku, name, kind, price, currency, stackable, description, active, version: 1 };
        this.rows.set(String(sku), row); result = [row];
      }
    } else if (text.startsWith('SELECT locale,name,description')) {
      result = [...this.translations].filter(([key]) => key.startsWith(`${sku}:`))
        .map(([key, value]) => ({ locale: key.slice(sku.length + 1), ...value }));
    } else if (text.startsWith('SELECT sku,name,kind,price')) {
      if (text.includes('FOR UPDATE')) {
        const row = this.rows.get(sku); result = row ? [row] : [];
      } else {
        result = [...this.rows.values()].filter((row) => !text.includes('WHERE active=true') || row.active)
          .map((row) => ({ ...row, localized: Object.fromEntries([...this.translations]
            .filter(([key]) => key.startsWith(`${row.sku}:`)).map(([key, value]) => [key.slice(row.sku.length + 1), value])) }));
      }
    } else if (text.startsWith('UPDATE catalog SET ')) {
      const row = this.rows.get(sku);
      if (row?.version === values[1]) {
        for (const match of text.matchAll(/\b(name|price|description|active)=\$(\d+)/g)) row[match[1]!] = values[Number(match[2]) - 1];
        row.version++; result = [row];
      }
    } else if (text.startsWith('INSERT INTO catalog_localizations')) {
      this.translations.set(`${sku}:${values[1]}`, { name: String(values[2]), description: String(values[3]) });
    } else if (text.startsWith('DELETE FROM catalog_localizations')) {
      this.translations.delete(`${sku}:${values[1]}`);
    } else if (text.startsWith('INSERT INTO admin_audit')) {
      if (this.failAudit) throw new Error('Injected audit write failure');
      this.audit.push({ actor: values[0], action: values[1], target: values[2], details: JSON.parse(String(values[3])) });
    } else throw new Error(`SQL fake does not implement ${text}`);
    return { rows: structuredClone(result), rowCount: result.length };
  }
}
function services() {
  const database = new CatalogDatabase(), economy = new EconomyService(database.database());
  return { database, economy, admin: new AdminService(database.database(), economy) };
}

test('localized input is partial, NFC-normalized and requires a complete name/description pair', () => {
  assert.deepEqual(catalogCreate({ ...create, localized: { en: { name: ' e\u0301 ', description: '' } } }).localized,
    { en: { name: 'é', description: '' } });
  for (const localized of [{ fr: { name: 'A', description: '' } }, { 'zh-TW': { name: 'A', description: '' } },
    { en: { description: 'Only description' } }, { en: { name: 'Only name' } }, { en: { name: 'A', description: '', extra: true } },
    { en: { name: '', description: '' } }, { en: { name: 'a'.repeat(97), description: '' } },
    { en: { name: 'A', description: 'a'.repeat(4097) } }, { en: { name: 'A\u200b', description: '' } },
    { en: { name: 'A\ud800', description: '' } }, { en: { name: 'A\udc00', description: '' } },
    { en: { name: 'Name', description: 'A\ud800' } }, { en: { name: 'Name', description: 'A\udc00' } },
    { en: { name: 'A', description: '\0' } }, { en: null }, null]) {
    assert.throws(() => catalogCreate({ ...create, localized }));
  }
  assert.deepEqual(catalogPatch({ expectedVersion: 1, localized: { en: null } }).localized, { en: null });
  assert.throws(() => catalogPatch({ expectedVersion: 1, localized: {} }));
  assert.throws(() => catalogPatch({ expectedVersion: 1, localized: { 'zh-TW': null } }));
  for (const invalidScalar of ['A\ud800', 'A\udc00']) {
    assert.throws(() => catalogCreate({ ...create, name: invalidScalar }));
    assert.throws(() => catalogCreate({ ...create, description: invalidScalar }));
  }
  const supplementary = catalogCreate({ ...create, name: '🧩'.repeat(96), description: '🧩',
    localized: { en: { name: '😀', description: '🧩'.repeat(4096) } } });
  assert.equal([...supplementary.name].length, 96);
  assert.equal(supplementary.localized!.en!.name, '😀');
  assert.equal([...supplementary.localized!.en!.description].length, 4096);
});

test('zh-TW comes from base fields and absent locales are never fabricated', () => {
  const localized = localizedCatalog('基本名稱', '基本說明', { 'zh-TW': { name: 'Override', description: 'No' },
    en: { name: 'Name', description: '' } });
  assert.deepEqual(localized, { 'zh-TW': { name: '基本名稱', description: '基本說明' }, en: { name: 'Name', description: '' } });
  assert.equal('ja' in localized, false);
});

test('partial updates preserve other locales, explicit null deletes, and locale-only changes bump version/audit', async () => {
  const { database, admin, economy } = services();
  const first = await admin.create({ ...create, localized: { en: { name: 'Name', description: 'Description' },
    ja: { name: '名前', description: '説明' } } }, actor);
  assert.equal(first.item.version, 1);
  const changed = await admin.update(create.sku, { expectedVersion: 1, localized: { en: { name: 'New name', description: '' } } }, actor);
  assert.equal(changed.item.version, 2);
  assert.deepEqual(changed.item.localized.ja, first.item.localized.ja);
  assert.equal(changed.item.localized.en!.description, '');
  assert.deepEqual(database.audit[1].details.before.localized, first.item.localized);
  assert.deepEqual(database.audit[1].details.after.localized, changed.item.localized);
  const deleted = await admin.update(create.sku, { expectedVersion: 2, name: '新基本名稱', localized: { en: null } }, actor);
  assert.equal(deleted.item.version, 3);
  assert.equal('en' in deleted.item.localized, false);
  assert.equal(deleted.item.localized['zh-TW'].name, '新基本名稱');
  const publicCatalog = await economy.catalog(), adminCatalog = await admin.catalog();
  assert.deepEqual(publicCatalog.items[0]!.localized, deleted.item.localized);
  assert.deepEqual(adminCatalog.items[0]!.localized, deleted.item.localized);
});

test('stale versions reject without translation mutation, and audit failure rolls back version and translations', async () => {
  const { database, admin } = services();
  await admin.create({ ...create, localized: { en: { name: 'Name', description: 'Description' } } }, actor);
  const outcomes = await Promise.allSettled([
    admin.update(create.sku, { expectedVersion: 1, localized: { en: { name: 'First', description: '' } } }, actor),
    admin.update(create.sku, { expectedVersion: 1, localized: { ja: { name: '名前', description: '' } } }, actor),
  ]);
  assert.equal(outcomes.filter((result) => result.status === 'fulfilled').length, 1);
  const failed = outcomes.find((result) => result.status === 'rejected') as PromiseRejectedResult;
  assert.equal(failed.reason.code, 'version_conflict');
  const before = structuredClone({ rows: database.rows, translations: database.translations, audit: database.audit });
  database.failAudit = true;
  await assert.rejects(admin.update(create.sku, { expectedVersion: 2, localized: { en: null, ru: { name: 'Имя', description: '' } } }, actor));
  assert.deepEqual({ rows: database.rows, translations: database.translations, audit: database.audit }, before);
});
