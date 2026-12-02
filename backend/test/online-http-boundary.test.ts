import 'reflect-metadata';
import { after, before, test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { Module } from '@nestjs/common';
import { NestFactory } from '@nestjs/core';
import type { NestExpressApplication } from '@nestjs/platform-express';
import { OnlineController, OnlineEnabledGuard } from '../src/online/online.controller';
import { OnlineService } from '../src/online/online.service';
import { InternalGuard, RateGuard } from '../src/security';
import { configureHttp } from '../src/http';

// Actual controller, guards, parser/filter and network; service double deliberately
// isolates the HTTP envelope boundary. This is not inventory/SQL verification.
@Module({ controllers: [OnlineController], providers: [InternalGuard, RateGuard, OnlineEnabledGuard,
  { provide: OnlineService, useValue: {
    reserve: async () => ({ state: 'reserved' }),
    commit: async (input: any) => ({ state: 'settled', count: input.uses.length }),
    release: async () => ({ state: 'released' }),
    reservation: async () => ({ state: 'reserved' }),
  } },
] })
class BoundaryModule {}

const key = 'online-reservation-http-private-test-key-'.repeat(2);
const oldKey = process.env.INTERNAL_API_KEY, oldFlag = process.env.ONLINE_RESERVATIONS_ENABLED;
let app: NestExpressApplication, base: string;
before(async () => {
  process.env.INTERNAL_API_KEY = key; process.env.ONLINE_RESERVATIONS_ENABLED = 'true';
  app = await NestFactory.create<NestExpressApplication>(BoundaryModule, { logger: false, bodyParser: false });
  configureHttp(app); await app.listen(0, '127.0.0.1'); base = await app.getUrl();
});
after(async () => {
  await app?.close();
  if (oldKey === undefined) delete process.env.INTERNAL_API_KEY; else process.env.INTERNAL_API_KEY = oldKey;
  if (oldFlag === undefined) delete process.env.ONLINE_RESERVATIONS_ENABLED; else process.env.ONLINE_RESERVATIONS_ENABLED = oldFlag;
});
function post(path: string, body: unknown, token = key, method = 'POST') {
  return fetch(base + path, { method, headers: { 'content-type': 'application/json', authorization: `Bearer ${token}` },
    body: JSON.stringify(body), signal: AbortSignal.timeout(10000) });
}
const path = '/internal/v1/matches/commit';

test('all 7920 bounded use records fit the exact online commit HTTP envelope', async () => {
  const players = Array.from({ length: 10 }, () => randomUUID());
  const uses = Array.from({ length: 7920 }, (_, i) => ({ useId: randomUUID(), playerId: players[i % 10],
    slot: Math.floor(i / 10) % 8, frame: i, targetId: players[(i + 5) % 10] }));
  const body = { matchId: randomUUID(), results: players.map((playerId, i) => ({ playerId, won: i < 5 })), uses };
  assert.ok(Buffer.byteLength(JSON.stringify(body)) > 1024 * 1024);
  assert.ok(Buffer.byteLength(JSON.stringify(body)) < 2 * 1024 * 1024);
  const response = await post(path, body);
  assert.equal(response.status, 200); assert.equal((await response.json()).count, 7920);
});

test('commit 2 MiB parser is bounded and does not enlarge sibling routes or other methods', async () => {
  const large = { uses: [], padding: 'x'.repeat(18000) };
  for (const sibling of ['/internal/v1/matches/reserve', '/internal/v1/matches/release', path + '/extra'])
    assert.equal((await post(sibling, large)).status, 413);
  assert.equal((await post(path, large, key, 'PATCH')).status, 413);
  assert.equal((await post(path, { uses: [], padding: 'x'.repeat(2 * 1024 * 1024) })).status, 413);
  const denied = await post(path, { uses: [] }, 'wrong-private-key');
  assert.equal(denied.status, 401); assert.equal((await denied.json()).error.code, 'internal_unauthorized');
});

test('new reservation admission requires explicit true while recovery routes remain available', async () => {
  try {
    for (const flag of [undefined, 'false', '1', 'TRUE']) {
      if (flag === undefined) delete process.env.ONLINE_RESERVATIONS_ENABLED; else process.env.ONLINE_RESERVATIONS_ENABLED = flag;
      const disabled = await post('/internal/v1/matches/reserve', {});
      assert.equal(disabled.status, 503);
      assert.equal((await disabled.json()).error.code, 'reservations_disabled');
      // Real persistence will still require an existing reservation; this provider double
      // checks that disabling admission does not prevent a durable outbox from reconciling.
      assert.equal((await post(path, { uses: [] })).status, 200);
      assert.equal((await post('/internal/v1/matches/release', {})).status, 200);
      const state = await fetch(base + '/internal/v1/matches/11111111-1111-4111-8111-111111111111/reservation', {
        headers: { authorization: `Bearer ${key}` }, signal: AbortSignal.timeout(10000) });
      assert.equal(state.status, 200);
    }
    process.env.ONLINE_RESERVATIONS_ENABLED = 'true';
    assert.equal((await post('/internal/v1/matches/reserve', {})).status, 200);
  } finally { process.env.ONLINE_RESERVATIONS_ENABLED = 'true'; }
});
