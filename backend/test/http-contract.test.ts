import 'reflect-metadata';
import { after, before, test } from 'node:test';
import assert from 'node:assert/strict';
import { Module } from '@nestjs/common';
import { NestFactory } from '@nestjs/core';
import type { NestExpressApplication } from '@nestjs/platform-express';
import { AuthService } from '../src/auth.service';
import { EconomyService } from '../src/economy.service';
import { Database, SCHEMA_VERSION } from '../src/database';
import { AdminController } from '../src/admin/admin.controller';
import { AdminService } from '../src/admin/admin.service';
import { AdminGuard } from '../src/admin/security';
import { P2pController, P2pInternalController } from '../src/p2p/p2p.controller';
import { P2pService } from '../src/p2p/p2p.service';
import { registration } from '../src/p2p/contracts';
import { EconomyController, InternalController, HealthController } from '../src/controllers';
import { InternalGuard, PlayerGuard, RateGuard } from '../src/security';
import { ApiError } from '../src/errors';
import { configureHttp } from '../src/http';

// Real Nest routes/guards/parser/filter with provider doubles. This is an HTTP contract test,
// deliberately not evidence for PostgreSQL transactions, migrations or end-to-end gameplay.
const id = 'aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa';
const playerToken = 'a'.repeat(64);
const workerKey = 'test-only-worker-secret-'.repeat(3);
const adminKey = 'test-only-independent-admin-key-'.repeat(3);
const profile = { id, name: '玩家', coins: 500, gems: 0, mmr: 1000,
  inventory: [{ sku: 'neon', qty: 1 }], equipped: { theme: 'neon', skin: 'default' } };
const calls: { playerId: string; purchaseId: string }[] = [];

@Module({
  controllers: [EconomyController, InternalController, HealthController, AdminController, P2pController, P2pInternalController],
  providers: [PlayerGuard, InternalGuard, RateGuard, AdminGuard, AdminService,
    { provide: P2pService, useValue: { register: async (input: unknown) => registration(input) } },
    { provide: Database, useValue: { query: async () => ({ rows: [{ version: SCHEMA_VERSION }] }) } },
    { provide: AuthService, useValue: {
      createGuest: async (name: string) => ({ playerId: id, token: playerToken, profile: { ...profile, name } }),
      authenticate: async (token: string) => {
        if (token !== playerToken) throw new ApiError('invalid_token', 'Session is invalid or expired.', 401);
        return profile;
      }, revoke: async () => undefined,
    } },
    { provide: EconomyService, useValue: {
      catalog: async () => ({ items: [] }),
      purchase: async (playerId: string, request: { purchaseId: string }) => {
        calls.push({ playerId, purchaseId: request.purchaseId });
        return { purchaseId: request.purchaseId, profile };
      },
      equip: async () => profile,
      consumeItem: async (_id: string, sku: string, useId: string) => ({ sku, useId, profile }),
      settleMatch: async (matchId: string) => ({ matchId, results: [] }),
    } },
  ],
})
class ContractModule {}

let app: NestExpressApplication;
let base: string;
const previousKey = process.env.INTERNAL_API_KEY;
const previousAdminKey = process.env.ADMIN_API_KEY;
before(async () => {
  process.env.INTERNAL_API_KEY = workerKey;
  process.env.ADMIN_API_KEY = adminKey;
  app = await NestFactory.create<NestExpressApplication>(ContractModule, { bodyParser: false, logger: false });
  configureHttp(app);
  await app.listen(0, '127.0.0.1');
  base = await app.getUrl();
});
after(async () => {
  await app?.close();
  if (previousKey === undefined) delete process.env.INTERNAL_API_KEY;
  else process.env.INTERNAL_API_KEY = previousKey;
  if (previousAdminKey === undefined) delete process.env.ADMIN_API_KEY;
  else process.env.ADMIN_API_KEY = previousAdminKey;
});

async function request(path: string, body?: unknown, token?: string, extra: Record<string, string> = {}) {
  return fetch(base + path, {
    method: body === undefined ? 'GET' : 'POST',
    headers: { ...(body === undefined ? {} : { 'content-type': 'application/json' }),
      ...(token ? { authorization: `Bearer ${token}` } : {}), ...extra },
    body: body === undefined ? undefined : JSON.stringify(body),
  });
}

test('guest creation and authenticated resume use the real native bridge contract', async () => {
  const guest = await request('/v1/auth/guest', { name: '玩家' });
  assert.equal(guest.status, 201);
  assert.deepEqual(await guest.json(), { playerId: id, token: playerToken, profile });
  assert.match(guest.headers.get('x-request-id')!, /^[0-9a-f-]{36}$/);
  assert.equal(guest.headers.get('cache-control'), 'no-store');
  const resumed = await request('/v1/profile', undefined, playerToken);
  assert.equal(resumed.status, 200);
  assert.deepEqual(await resumed.json(), { profile });
  const wrong = await request('/v1/auth/guest', { name: '玩家', token: playerToken });
  assert.equal(wrong.status, 400);
  assert.equal((await wrong.json()).error.code, 'invalid_request');
});

test('player and internal bearers cannot substitute for each other', async () => {
  const missing = await request('/v1/profile');
  assert.equal(missing.status, 401);
  assert.equal((await missing.json()).error.code, 'invalid_token');
  const wrongPlayer = await request('/v1/profile', undefined, workerKey);
  assert.equal(wrongPlayer.status, 401);
  const forbidden = await request('/internal/v1/items/consume', { playerId: id, sku: 'item_haste', useId: 'use-test-0001' }, playerToken);
  assert.equal(forbidden.status, 401);
  assert.equal((await forbidden.json()).error.code, 'internal_unauthorized');
  const contextMissing = await request('/internal/v1/items/consume', { playerId: id, sku: 'item_haste', useId: 'use-test-0001' }, workerKey);
  assert.equal(contextMissing.status, 400);
  const authorized = await request('/internal/v1/items/consume', { playerId: id, sku: 'item_haste', useId: 'use-test-0001',
    matchId: 'online-match-0001', targetId: id, rulesVersion: 'bc-rules-1' }, workerKey);
  assert.equal(authorized.status, 200);
});

test('purchase authority comes from the authenticated account and accepted fields only', async () => {
  const extra = await request('/v1/purchases', { sku: 'item_haste', qty: 1, purchaseId: 'purchase-0001', playerId: 'someone-else', price: 0 }, playerToken);
  assert.equal(extra.status, 400);
  assert.equal(calls.length, 0);
  const accepted = await request('/v1/purchases', { sku: 'item_haste', qty: 1, purchaseId: 'purchase-0001' }, playerToken);
  assert.equal(accepted.status, 200);
  assert.deepEqual(calls, [{ playerId: id, purchaseId: 'purchase-0001' }]);
});

test('native admin operations reject player/worker credentials and client-controlled prices', async () => {
  for (const token of [playerToken, workerKey]) {
    const denied = await request('/admin/v1/catalog', undefined, token);
    assert.equal(denied.status, 403);
  }
  const invalid = await request('/admin/v1/catalog', { sku: 'new_item', name: '測試', kind: 'item',
    price: 0, currency: 'coins', stackable: true, description: '', active: true }, adminKey);
  assert.equal(invalid.status, 400);
  const unknown = await request('/admin/v1/catalog', { sku: 'new_item', name: '測試', kind: 'item',
    price: 5, currency: 'coins', stackable: true, description: '', active: true, grantCoins: 5000 }, adminKey);
  assert.equal(unknown.status, 400);
});

test('P2P upload has an isolated body limit and still requires player authorization', async () => {
  const untrusted = await request('/v1/p2p/settle', { inputLog: 'x'.repeat(20000) }, workerKey);
  assert.equal(untrusted.status, 401);
  const oversized = await request('/v1/p2p/settle', { inputLog: 'x'.repeat(2 * 1024 * 1024) }, playerToken);
  assert.equal(oversized.status, 413);
  const elsewhere = await request('/v1/p2p/settle/other', { inputLog: 'x'.repeat(20000) }, playerToken);
  assert.equal(elsewhere.status, 413);
  const register = await request('/internal/v1/p2p/matches/register', { matchId: 'p2p-0001' }, playerToken);
  assert.equal(register.status, 401);
  const invalidRegistration = await request('/internal/v1/p2p/matches/register', { matchId: 'p2p-0001' }, workerKey);
  assert.equal(invalidRegistration.status, 400);
  const health = await request('/healthz');
  assert.equal(health.status, 200);
  assert.equal((await health.json()).schemaVersion, SCHEMA_VERSION);
});

test('malformed, oversized and unknown requests return sanitized structured errors', async () => {
  const malformed = await fetch(base + '/v1/auth/guest', { method: 'POST', headers: { 'content-type': 'application/json' }, body: '{' });
  assert.equal(malformed.status, 400);
  assert.equal((await malformed.json()).error.code, 'invalid_request');
  const large = await request('/v1/auth/guest', { name: 'x'.repeat(17000) });
  assert.equal(large.status, 413);
  assert.equal((await large.json()).error.code, 'request_too_large');
  const absent = await request('/accounts/' + id + '/profile', undefined, workerKey);
  assert.equal(absent.status, 404);
  assert.deepEqual(await absent.json(), { error: { code: 'not_found', message: 'Request could not be processed.' } });
});

test('trusted gateway addresses partition guest rate limits; unsigned headers do not', async () => {
  for (let n = 1; n <= 12; n++) {
    const response = await request('/v1/auth/guest', { name: '玩家' }, undefined,
      { 'x-tetris-gateway-key': workerKey, 'x-tetris-client-address': `192.0.2.${n}` });
    assert.equal(response.status, 201);
  }
  let limited = false;
  for (let n = 1; n <= 12; n++) {
    const response = await request('/v1/auth/guest', { name: '玩家' }, undefined,
      { 'x-tetris-gateway-key': 'forged', 'x-tetris-client-address': `198.51.100.${n}` });
    if (response.status === 429) limited = true;
    else assert.equal(response.status, 201);
  }
  assert.equal(limited, true);
});
