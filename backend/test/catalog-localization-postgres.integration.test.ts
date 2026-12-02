import 'reflect-metadata';
import { after, before, describe, test } from 'node:test';
import assert from 'node:assert/strict';
import { readFile, readdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { randomUUID } from 'node:crypto';
import { Pool } from 'pg';
import { Database } from '../src/database';
import { EconomyService } from '../src/economy.service';
import { AdminService } from '../src/admin/admin.service';

const connectionString = process.env.TEST_DATABASE_URL;
describe('PostgreSQL catalog localization (requires TEST_DATABASE_URL)', { skip: !connectionString }, () => {
  const schema = `localization_${randomUUID().replaceAll('-', '')}`;
  const actor = 'key:0123456789abcdef';
  let pool: Pool, database: Database, economy: EconomyService, admin: AdminService;
  const request = () => ({ sku: `locale_${randomUUID().replaceAll('-', '')}`, name: '基本名稱', description: '基本說明',
    kind: 'theme', price: 25, currency: 'coins', stackable: false, active: true,
    localized: { en: { name: 'Name', description: 'Description' }, ja: { name: '名前', description: '説明' } } });

  before(async () => {
    pool = new Pool({ connectionString });
    await pool.query(`CREATE SCHEMA ${schema}`);
    const sql = await pool.connect();
    try {
      await sql.query(`SET search_path TO ${schema}`);
      const directory = resolve(__dirname, '../migrations');
      for (const file of (await readdir(directory)).filter((file) => /^\d+_.*\.sql$/.test(file)).sort()) {
        await sql.query('BEGIN');
        try {
          await sql.query(await readFile(resolve(directory, file), 'utf8'));
          await sql.query('INSERT INTO schema_migrations(version) VALUES($1)', [Number(file.split('_')[0])]);
          await sql.query('COMMIT');
        } catch (error) { await sql.query('ROLLBACK'); throw error; }
      }
    } finally { sql.release(); }
    const url = new URL(connectionString!);
    url.searchParams.set('options', `-c search_path=${schema}`);
    const previous = process.env.DATABASE_URL;
    process.env.DATABASE_URL = url.toString();
    try { database = new Database(); }
    finally { if (previous === undefined) delete process.env.DATABASE_URL; else process.env.DATABASE_URL = previous; }
    await database.onModuleInit();
    economy = new EconomyService(database); admin = new AdminService(database, economy);
  });
  after(async () => {
    if (database) await database.onModuleDestroy();
    if (pool) { await pool.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`); await pool.end(); }
  });

  test('migration seeds seven optional locales for each existing builtin SKU, never zh-TW rows', async () => {
    const result = await database.query('SELECT locale,count(*)::int AS n FROM catalog_localizations GROUP BY locale ORDER BY locale');
    assert.equal(result.rows.length, 7);
    assert.ok(result.rows.every((row) => row.locale !== 'zh-TW' && row.n === 6));
  });

  test('public/admin responses agree after partial updates, base edits and explicit locale deletion', async () => {
    const input = request();
    await admin.create(input, actor);
    const partial = await admin.update(input.sku, { expectedVersion: 1, localized: { en: { name: 'Updated', description: '' } } }, actor);
    assert.equal(partial.item.version, 2);
    assert.deepEqual(partial.item.localized.ja, input.localized.ja);
    const changed = await admin.update(input.sku, { expectedVersion: 2, name: '新的基本名稱', localized: { en: null } }, actor);
    assert.equal(changed.item.version, 3);
    assert.equal(changed.item.localized['zh-TW'].name, '新的基本名稱');
    assert.equal('en' in changed.item.localized, false);
    const publicItem = (await economy.catalog()).items.find((row) => row.sku === input.sku)!;
    const adminItem = (await admin.catalog()).items.find((row) => row.sku === input.sku)!;
    assert.deepEqual(publicItem.localized, changed.item.localized);
    assert.deepEqual(adminItem.localized, changed.item.localized);
    const audit = (await database.query("SELECT details FROM admin_audit WHERE target=$1 AND action='catalog.update' ORDER BY id DESC LIMIT 1", [input.sku])).rows[0]!.details;
    assert.equal(audit.before.localized.en.name, 'Updated');
    assert.equal('en' in audit.after.localized, false);
  });

  test('competing writers with the same expectedVersion commit exactly one localization update', async () => {
    const input = request(); await admin.create(input, actor);
    const results = await Promise.allSettled([
      admin.update(input.sku, { expectedVersion: 1, localized: { en: { name: 'One', description: '' } } }, actor),
      admin.update(input.sku, { expectedVersion: 1, localized: { ru: { name: 'Два', description: '' } } }, actor),
    ]);
    assert.equal(results.filter((row) => row.status === 'fulfilled').length, 1);
    assert.equal((results.find((row) => row.status === 'rejected') as PromiseRejectedResult).reason.code, 'version_conflict');
    const row = (await admin.catalog()).items.find((item) => item.sku === input.sku)!;
    assert.equal(row.version, 2);
    assert.equal((await database.query("SELECT count(*)::int AS n FROM admin_audit WHERE target=$1 AND action='catalog.update'", [input.sku])).rows[0]!.n, 1);
  });

  test('audit failure rolls back base version, localization upserts/deletes, and failed creation', async () => {
    const input = request(); await admin.create(input, actor);
    const before = (await admin.catalog()).items.find((item) => item.sku === input.sku)!;
    await assert.rejects(admin.update(input.sku, { expectedVersion: 1, localized: { en: null, ru: { name: 'Имя', description: '' } } }, 'invalid-actor'));
    assert.deepEqual((await admin.catalog()).items.find((item) => item.sku === input.sku), before);
    const failed = request(); await assert.rejects(admin.create(failed, 'invalid-actor'));
    assert.equal((await database.query('SELECT 1 FROM catalog WHERE sku=$1', [failed.sku])).rowCount, 0);
    assert.equal((await database.query('SELECT 1 FROM catalog_localizations WHERE sku=$1', [failed.sku])).rowCount, 0);
  });
});
