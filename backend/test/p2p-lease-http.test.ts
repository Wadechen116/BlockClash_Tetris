import 'reflect-metadata';
import { after, before, test } from 'node:test';
import assert from 'node:assert/strict';
import { Module } from '@nestjs/common';
import { NestFactory } from '@nestjs/core';
import type { NestExpressApplication } from '@nestjs/platform-express';
import { Database } from '../src/database';
import { EconomyService } from '../src/economy.service';
import { P2pInternalController } from '../src/p2p/p2p.controller';
import { P2pService } from '../src/p2p/p2p.service';
import { InternalGuard, RateGuard } from '../src/security';
import { configureHttp } from '../src/http';

// Real service/controller/validators and guards. The SQL provider deliberately exposes
// no tasks; persistence/concurrency is covered separately and still awaits real PostgreSQL.
@Module({ controllers: [P2pInternalController], providers: [P2pService, InternalGuard, RateGuard,
  { provide: EconomyService, useValue: {} },
  { provide: Database, useValue: {
    query: async () => ({ rows: [], rowCount: 0 }),
    transaction: async () => { throw new Error('Invalid/disabled requests must not start a transaction'); },
  } },
] })
class LeaseHttpModule {}
const key = 'p2p-lease-http-loopback-private-test-key-'.repeat(2);
const previousKey = process.env.INTERNAL_API_KEY, previousFlag = process.env.P2P_VERIFIER_LEASES_ENABLED;
let app: NestExpressApplication, base: string;
before(async () => {
  process.env.INTERNAL_API_KEY = key; process.env.P2P_VERIFIER_LEASES_ENABLED = 'false';
  app = await NestFactory.create<NestExpressApplication>(LeaseHttpModule, { logger: false, bodyParser: false });
  configureHttp(app); await app.listen(0, '127.0.0.1'); base = await app.getUrl();
});
after(async () => {
  await app?.close();
  if (previousKey === undefined) delete process.env.INTERNAL_API_KEY; else process.env.INTERNAL_API_KEY = previousKey;
  if (previousFlag === undefined) delete process.env.P2P_VERIFIER_LEASES_ENABLED; else process.env.P2P_VERIFIER_LEASES_ENABLED = previousFlag;
});
const prefix = '/internal/v1/p2p/verifications/';
function post(suffix: string, body: unknown = {}, token = key) {
  return fetch(base + prefix + suffix, { method: 'POST', body: JSON.stringify(body),
    headers: { 'content-type': 'application/json', authorization: `Bearer ${token}` }, signal: AbortSignal.timeout(10000) });
}
test('all lease routes authenticate and remain unavailable unless explicitly enabled', async () => {
  for (const suffix of ['claim', 'renew', 'relinquish']) {
    assert.equal((await post(suffix, {}, 'wrong-key')).status, 401);
    const off = await post(suffix); assert.equal(off.status, 503);
    assert.equal((await off.json()).error.code, 'leases_disabled');
  }
  for (const flag of [undefined, 'TRUE', '1']) {
    if (flag === undefined) delete process.env.P2P_VERIFIER_LEASES_ENABLED; else process.env.P2P_VERIFIER_LEASES_ENABLED = flag;
    assert.equal((await post('claim')).status, 503);
  }
});
test('enabled lease routes reject malformed ownership before SQL and retain 16 KiB limit', async () => {
  process.env.P2P_VERIFIER_LEASES_ENABLED = 'true';
  for (const suffix of ['claim', 'renew', 'relinquish']) {
    assert.equal((await post(suffix, { extra: true })).status, 400);
    assert.equal((await post(suffix, { padding: 'x'.repeat(18000) })).status, 413);
  }
});
test('authenticated lease stats expose no transcript, worker or token', async () => {
  const response = await fetch(base + prefix + 'stats', { headers: { authorization: `Bearer ${key}` }, signal: AbortSignal.timeout(10000) });
  assert.equal(response.status, 200); assert.deepEqual(await response.json(), { quarantined: 0 });
});
