import 'reflect-metadata';
import { after, before, test } from 'node:test';
import assert from 'node:assert/strict';
import { Module } from '@nestjs/common';
import { NestFactory } from '@nestjs/core';
import type { NestExpressApplication } from '@nestjs/platform-express';
import { AdminController } from '../src/admin/admin.controller';
import { AdminService } from '../src/admin/admin.service';
import { AdminGuard } from '../src/admin/security';
import { catalogCreate, catalogPatch } from '../src/admin/validation';
import { RateGuard } from '../src/security';
import { configureHttp } from '../src/http';

// HTTP boundary tests. The real validators run, while persistence is a provider double;
// this does not establish SQL transaction/version/audit correctness.
@Module({ controllers: [AdminController], providers: [AdminGuard, RateGuard,
  { provide: AdminService, useValue: {
    create: async (input: unknown) => ({ item: catalogCreate(input) }),
    update: async (_sku: string, input: unknown) => ({ item: catalogPatch(input) }),
  } },
] })
class CatalogBoundaryModule {}

const key = 'catalog-localization-admin-test-key-'.repeat(3);
const worker = 'catalog-localization-worker-test-key-'.repeat(3);
const previousAdmin = process.env.ADMIN_API_KEY, previousWorker = process.env.INTERNAL_API_KEY;
let app: NestExpressApplication, base: string;
before(async () => {
  process.env.ADMIN_API_KEY = key; process.env.INTERNAL_API_KEY = worker;
  app = await NestFactory.create<NestExpressApplication>(CatalogBoundaryModule, { logger: false, bodyParser: false });
  configureHttp(app); await app.listen(0, '127.0.0.1'); base = await app.getUrl();
});
after(async () => {
  await app?.close();
  if (previousAdmin === undefined) delete process.env.ADMIN_API_KEY; else process.env.ADMIN_API_KEY = previousAdmin;
  if (previousWorker === undefined) delete process.env.INTERNAL_API_KEY; else process.env.INTERNAL_API_KEY = previousWorker;
});
function request(path: string, method: string, body: unknown, token = key) {
  return fetch(base + path, { method, headers: { authorization: `Bearer ${token}`, 'content-type': 'application/json' },
    body: JSON.stringify(body), signal: AbortSignal.timeout(10000) });
}
const baseProduct = { sku: 'translation-test', name: '商品', description: '', kind: 'item', price: 35,
  currency: 'coins', stackable: true, active: true };
const locales = ['zh-CN', 'en', 'th', 'vi', 'ja', 'ko', 'ru'];
const fullTranslations = Object.fromEntries(locales.map(locale => [locale, { name: '商品', description: '🟦'.repeat(4096) }]));

test('all seven translations can be submitted atomically above 16 KiB on catalog mutations', async () => {
  const create = { ...baseProduct, description: '🟦'.repeat(4096), localized: fullTranslations };
  assert.ok(Buffer.byteLength(JSON.stringify(create)) > 128 * 1024);
  const response = await request('/admin/v1/catalog', 'POST', create);
  assert.equal(response.status, 201);
  const created = await response.json();
  assert.equal(Object.keys(created.item.localized).length, 7);
  assert.equal(created.item.localized.th.description, create.localized.th.description);
  const patch = await request('/admin/v1/catalog/translation-test', 'PATCH', { expectedVersion: 1, localized: fullTranslations });
  assert.equal(patch.status, 200);
  assert.equal((await patch.json()).item.localized.ru.description, fullTranslations.ru.description);
});

test('larger parser remains bounded and scoped to exact administrator catalog writes', async () => {
  const body = { ...baseProduct, localized: fullTranslations };
  assert.equal((await request('/v1/purchases', 'POST', body)).status, 413);
  assert.equal((await request('/admin/v1/catalog/translation-test/extra', 'PATCH', body)).status, 413);
  assert.equal((await request('/admin/v1/catalog', 'POST', { ...body, padding: 'x'.repeat(256 * 1024) })).status, 413);
  assert.equal((await request('/admin/v1/catalog', 'POST', body, worker)).status, 403);
});

test('translation patches reject unsupported/default locales, incomplete entries and create deletions', async () => {
  for (const localized of [
    { 'zh-TW': { name: '另個預設', description: '' } },
    { fr: { name: 'Nom', description: '' } },
    { en: { description: 'Missing name' } },
    { en: { name: 'Name', description: '', extra: true } },
  ]) assert.equal((await request('/admin/v1/catalog/translation-test', 'PATCH', { expectedVersion: 1, localized })).status, 400);
  assert.equal((await request('/admin/v1/catalog', 'POST', { ...baseProduct, localized: { en: null } })).status, 400);
  const deleted = await request('/admin/v1/catalog/translation-test', 'PATCH', { expectedVersion: 1, localized: { en: null } });
  assert.equal(deleted.status, 200); assert.equal((await deleted.json()).item.localized.en, null);
  const normalized = await request('/admin/v1/catalog/translation-test', 'PATCH', {
    expectedVersion: 1, localized: { en: { name: 'Cafe\u0301', description: '' } },
  });
  assert.equal(normalized.status, 200); assert.equal((await normalized.json()).item.localized.en.name, 'Café');
});
