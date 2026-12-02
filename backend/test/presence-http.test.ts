import 'reflect-metadata';
import { after, before, test } from 'node:test';
import assert from 'node:assert/strict';
import { NestFactory } from '@nestjs/core';
import type { NestExpressApplication } from '@nestjs/platform-express';
import { PresenceModule } from '../src/presence/presence.module';
import { configureHttp } from '../src/http';

// Real presence module, collector, guards, parser and loopback HTTP; no provider doubles or DB.
const workerKey = 'presence-http-worker-test-key-'.repeat(3);
const adminKey = 'presence-http-admin-test-key-'.repeat(3);
const previousWorker = process.env.INTERNAL_API_KEY, previousAdmin = process.env.ADMIN_API_KEY;
before(() => { process.env.INTERNAL_API_KEY = workerKey; process.env.ADMIN_API_KEY = adminKey; });
after(() => {
  if (previousWorker === undefined) delete process.env.INTERNAL_API_KEY; else process.env.INTERNAL_API_KEY = previousWorker;
  if (previousAdmin === undefined) delete process.env.ADMIN_API_KEY; else process.env.ADMIN_API_KEY = previousAdmin;
});
const uuid = (n: number) => `00000000-0000-4000-8000-${n.toString(16).padStart(12, '0')}`;

async function withServer(work: (base: string) => Promise<void>) {
  const app = await NestFactory.create<NestExpressApplication>(PresenceModule, { logger: false, bodyParser: false });
  try { configureHttp(app); await app.listen(0, '127.0.0.1'); await work(await app.getUrl()); }
  finally { await app.close(); }
}
function request(base: string, path: string, token?: string, body?: unknown) {
  return fetch(base + path, { method: body === undefined ? 'GET' : 'POST', headers: {
    ...(token ? { authorization: `Bearer ${token}` } : {}), ...(body === undefined ? {} : { 'content-type': 'application/json' }),
  }, body: body === undefined ? undefined : JSON.stringify(body) });
}

test('presence has separate worker/admin authorization and starts unknown without database setup', async () => {
  await withServer(async base => {
    const heartbeat = { serverId: uuid(1), sequence: 1, connections: 0, players: [] };
    for (const token of [undefined, adminKey, 'player-session-token']) {
      assert.equal((await request(base, '/internal/v1/presence/heartbeat', token, heartbeat)).status, 401);
    }
    for (const token of [undefined, workerKey, 'player-session-token']) {
      assert.equal((await request(base, '/admin/v1/overview', token)).status, 403);
    }
    const response = await request(base, '/admin/v1/overview', adminKey);
    assert.equal(response.status, 200);
    assert.equal(response.headers.get('cache-control'), 'no-store');
    const unknown = await response.json();
    assert.equal(unknown.fresh, false);
    for (const key of ['onlinePlayers', 'lobbyPlayers', 'queuedPlayers', 'playingPlayers', 'connections', 'reportingServers']) assert.equal(unknown[key], null);
    assert.equal((await request(base, '/internal/v1/presence/heartbeat', workerKey, heartbeat)).status, 200);
    const empty = await (await request(base, '/admin/v1/overview', adminKey)).json();
    assert.equal(empty.fresh, true); assert.equal(empty.onlinePlayers, 0); assert.equal(empty.reportingServers, 1);
  });
});

test('actual collector deduplicates across workers, rejects stale reports and reflects disconnect snapshots', async () => {
  await withServer(async base => {
    const first = { serverId: uuid(1), sequence: 1, connections: 3,
      players: [{ playerId: uuid(10), state: 'lobby' }, { playerId: uuid(11), state: 'queue' }] };
    const response = await request(base, '/internal/v1/presence/heartbeat', workerKey, first);
    assert.equal(response.status, 200); const ack = await response.json();
    const duplicate = await (await request(base, '/internal/v1/presence/heartbeat', workerKey, first)).json();
    assert.equal(duplicate.idempotent, true); assert.equal(duplicate.acceptedAt, ack.acceptedAt); assert.equal(duplicate.expiresAt, ack.expiresAt);
    assert.equal((await request(base, '/internal/v1/presence/heartbeat', workerKey, { ...first, connections: 4 })).status, 409);
    assert.equal((await request(base, '/internal/v1/presence/heartbeat', workerKey, { serverId: uuid(2), sequence: 1, connections: 2,
      players: [{ playerId: uuid(11), state: 'match' }, { playerId: uuid(12), state: 'queue' }] })).status, 200);
    const stats = await (await request(base, '/admin/v1/overview', adminKey)).json();
    assert.deepEqual([stats.onlinePlayers, stats.lobbyPlayers, stats.queuedPlayers, stats.playingPlayers, stats.connections, stats.reportingServers], [3, 1, 1, 1, 5, 2]);
    assert.equal((await request(base, '/internal/v1/presence/heartbeat', workerKey, { ...first, sequence: 2, connections: 0, players: [] })).status, 200);
    assert.equal((await request(base, '/internal/v1/presence/heartbeat', workerKey, first)).status, 409);
    const disconnected = await (await request(base, '/admin/v1/overview', adminKey)).json();
    assert.equal(disconnected.onlinePlayers, 2); assert.equal(disconnected.connections, 2);
  });
});

test('presence accepts bounded snapshots above 16 KiB only on its exact upload path', async () => {
  await withServer(async base => {
    const players = Array.from({ length: 800 }, (_, i) => ({ playerId: uuid(1000 + i), state: 'lobby' }));
    const report = { serverId: uuid(1), sequence: 1, connections: players.length, players };
    assert.ok(Buffer.byteLength(JSON.stringify(report)) > 16384);
    assert.equal((await request(base, '/internal/v1/presence/heartbeat', workerKey, report)).status, 200);
    assert.equal((await (await request(base, '/admin/v1/overview', adminKey)).json()).onlinePlayers, 800);
    assert.equal((await request(base, '/internal/v1/items/consume', workerKey, report)).status, 413);
    assert.equal((await request(base, '/internal/v1/presence/heartbeat', workerKey, { ...report, padding: 'x'.repeat(1024 * 1024) })).status, 413);
    assert.equal((await request(base, '/internal/v1/presence/heartbeat', workerKey, { ...report, players: [players[0], players[0]] })).status, 400);
    assert.equal((await (await request(base, '/admin/v1/overview', adminKey)).json()).onlinePlayers, 800);
  });
});
