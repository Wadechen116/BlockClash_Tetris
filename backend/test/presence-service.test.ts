import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { ApiError } from '../src/errors';
import { PRESENCE_MAX_ACTIVE_SERVERS, PRESENCE_RETENTION_MS, PRESENCE_TTL_MS, PresenceClock } from '../src/presence/contracts';
import { PresenceService } from '../src/presence/presence.service';
import { validateHeartbeat } from '../src/presence/validation';

class Clock implements PresenceClock {
  wall = Date.UTC(2026, 11, 2);
  mono = 0;
  wallTimeMs(): number { return this.wall; }
  monotonicMs(): number { return this.mono; }
  advance(milliseconds: number): void { this.wall += milliseconds; this.mono += milliseconds; }
}
const id = (number: number) => `00000000-0000-4000-8000-${number.toString(16).padStart(12, '0')}`;
const snapshot = (server = 1, sequence = 1) => ({ serverId: id(server), sequence, connections: 0, players: [] });
function fails(fn: () => unknown, code?: string): void {
  assert.throws(fn, (error) => error instanceof ApiError && (!code || error.code === code));
}

test('no report is unknown; an authoritative empty active report measures zero', () => {
  const clock = new Clock(), service = new PresenceService(clock);
  assert.deepEqual(service.overview(), { observedAt: new Date(clock.wall).toISOString(), fresh: false,
    source: 'game-server-heartbeats', ttlSeconds: 30, onlinePlayers: null, lobbyPlayers: null,
    queuedPlayers: null, playingPlayers: null, connections: null, reportingServers: null });
  const ack = service.heartbeat(snapshot());
  assert.equal(ack.acceptedAt, new Date(clock.wall).toISOString());
  assert.equal(ack.expiresAt, new Date(clock.wall + 30000).toISOString());
  assert.equal(ack.idempotent, false);
  assert.deepEqual(service.overview(), { observedAt: new Date(clock.wall).toISOString(), fresh: true,
    source: 'game-server-heartbeats', ttlSeconds: 30, onlinePlayers: 0, lobbyPlayers: 0,
    queuedPlayers: 0, playingPlayers: 0, connections: 0, reportingServers: 1 });
});

test('global unique players are separate from summed connections, with match > queue > lobby precedence', () => {
  const service = new PresenceService(new Clock());
  service.heartbeat({ ...snapshot(1), connections: 5, players: [
    { playerId: id(101), state: 'lobby' }, { playerId: id(102), state: 'queue' }, { playerId: id(103), state: 'lobby' },
  ] });
  service.heartbeat({ ...snapshot(2), connections: 4, players: [
    { playerId: id(101), state: 'match' }, { playerId: id(102), state: 'lobby' }, { playerId: id(104), state: 'lobby' },
  ] });
  const result = service.overview();
  assert.equal(result.onlinePlayers, 4);
  assert.equal(result.lobbyPlayers, 2);
  assert.equal(result.queuedPlayers, 1);
  assert.equal(result.playingPlayers, 1);
  assert.equal(result.connections, 9);
  assert.equal(result.reportingServers, 2);
});

test('newer snapshots replace disconnected players and raw connections rather than accumulating events', () => {
  const service = new PresenceService(new Clock());
  service.heartbeat({ ...snapshot(), connections: 2, players: [{ playerId: id(100), state: 'match' }] });
  service.heartbeat({ ...snapshot(1, 2), connections: 1, players: [] });
  assert.equal(service.overview().onlinePlayers, 0);
  assert.equal(service.overview().connections, 1);
  service.heartbeat(snapshot(1, 3));
  assert.equal(service.overview().connections, 0);
});

test('lease expiry excludes crashed workers at exactly 30 seconds; other workers stay independently fresh', () => {
  const clock = new Clock(), service = new PresenceService(clock);
  service.heartbeat({ ...snapshot(1), connections: 1, players: [{ playerId: id(101), state: 'match' }] });
  clock.advance(10000);
  service.heartbeat({ ...snapshot(2), connections: 1, players: [{ playerId: id(102), state: 'lobby' }] });
  clock.advance(19999);
  assert.equal(service.overview().onlinePlayers, 2);
  clock.advance(1);
  assert.equal(service.overview().onlinePlayers, 1);
  assert.equal(service.overview().playingPlayers, 0);
  assert.equal(service.overview().reportingServers, 1);
  clock.advance(10000);
  assert.equal(service.overview().fresh, false);
  assert.equal(service.overview().onlinePlayers, null);
});

test('wall-clock jumps do not expire or extend the monotonic worker lease', () => {
  const clock = new Clock(), service = new PresenceService(clock);
  service.heartbeat(snapshot());
  clock.wall += 365 * 24 * 60 * 60 * 1000;
  clock.mono = 29999;
  assert.equal(service.overview().fresh, true);
  clock.wall -= 2 * 365 * 24 * 60 * 60 * 1000;
  clock.mono = 30000;
  assert.equal(service.overview().fresh, false);
});

test('sequence replay/conflict is rejected; same normalized snapshot is idempotent without extending the lease', () => {
  const clock = new Clock(), service = new PresenceService(clock);
  const body = { ...snapshot(1, 2), connections: 2, players: [{ playerId: id(102), state: 'queue' }, { playerId: id(101), state: 'lobby' }] };
  const first = service.heartbeat(body);
  clock.advance(29999);
  const duplicate = service.heartbeat({ ...body, players: [...body.players].reverse() });
  assert.deepEqual(duplicate, { ...first, idempotent: true });
  fails(() => service.heartbeat({ ...body, sequence: 1 }), 'presence_sequence_outdated');
  fails(() => service.heartbeat({ ...body, connections: 3 }), 'presence_sequence_conflict');
  clock.advance(1);
  assert.equal(service.overview().fresh, false);
  assert.equal(service.heartbeat(body).idempotent, true);
  assert.equal(service.overview().fresh, false);
  fails(() => service.heartbeat({ ...body, sequence: 1 }), 'presence_sequence_outdated');
});

test('a higher sequence renews an expired retained server identity; duplicates never extend tombstone retention', () => {
  const clock = new Clock(), service = new PresenceService(clock);
  const body = snapshot(1, 5);
  service.heartbeat(body);
  clock.advance(PRESENCE_TTL_MS + PRESENCE_RETENTION_MS - 1);
  assert.equal(service.heartbeat(body).idempotent, true);
  fails(() => service.heartbeat(snapshot(1, 1)), 'presence_sequence_outdated');
  clock.advance(1);
  // The anti-replay window deliberately ends here; presence is not a persistent financial log.
  assert.equal(service.heartbeat(snapshot(1, 1)).idempotent, false);
  clock.advance(30000);
  assert.equal(service.overview().fresh, false);
  assert.equal(service.heartbeat(snapshot(1, 2)).idempotent, false);
  assert.equal(service.overview().fresh, true);
});

test('active-server capacity fails closed but expired server leases release capacity for normal worker restarts', () => {
  const clock = new Clock(), service = new PresenceService(clock);
  for (let server = 1; server <= PRESENCE_MAX_ACTIVE_SERVERS; ++server) service.heartbeat(snapshot(server));
  assert.equal(service.overview().reportingServers, 128);
  fails(() => service.heartbeat(snapshot(129)), 'presence_capacity');
  // A current active worker can refresh without consuming another capacity slot.
  service.heartbeat(snapshot(1, 2));
  clock.advance(30000);
  service.heartbeat(snapshot(129));
  assert.equal(service.overview().reportingServers, 1);
  fails(() => service.heartbeat(snapshot(1, 1)), 'presence_sequence_outdated');
  service.heartbeat(snapshot(1, 3));
  assert.equal(service.overview().reportingServers, 2);
});

test('snapshots and returned acknowledgements cannot be mutated by their caller after acceptance', () => {
  const service = new PresenceService(new Clock());
  const body = { ...snapshot(), connections: 1, players: [{ playerId: id(101), state: 'lobby' }] };
  const ack = service.heartbeat(body);
  body.players[0]!.state = 'match'; body.connections = 100; ack.expiresAt = 'never';
  assert.equal(service.overview().lobbyPlayers, 1);
  assert.equal(service.overview().playingPlayers, 0);
  assert.equal(service.overview().connections, 1);
  const duplicate = service.heartbeat({ ...snapshot(), connections: 1, players: [{ playerId: id(101), state: 'lobby' }] });
  assert.notEqual(duplicate.expiresAt, 'never');
});

test('strict schema rejects spoofed time, duplicate UUIDs, unsafe counts, unsupported states and unknown fields', () => {
  const base = snapshot();
  for (const input of [
    { ...base, timestamp: Date.now() }, { ...base, ttlSeconds: 999 }, { ...base, serverId: 'client-name' },
    { ...base, sequence: 0 }, { ...base, sequence: -1 }, { ...base, sequence: 1.5 }, { ...base, sequence: Number.MAX_SAFE_INTEGER + 1 },
    { ...base, connections: -1 }, { ...base, connections: -0 }, { ...base, connections: 100001 }, { ...base, connections: '1' },
    { ...base, connections: 1, players: [{ playerId: id(1), state: 'admin' }] },
    { ...base, connections: 2, players: [{ playerId: id(1), state: 'lobby' }, { playerId: id(1).toUpperCase(), state: 'match' }] },
    { ...base, connections: 0, players: [{ playerId: id(1), state: 'lobby' }] },
    { ...base, connections: 1, players: [{ playerId: id(1), state: 'lobby', score: 999 }] },
    { ...base, connections: 100000, players: Array(10001).fill({ playerId: id(1), state: 'lobby' }) },
  ]) fails(() => validateHeartbeat(input));
  assert.equal(validateHeartbeat({ ...base, sequence: Number.MAX_SAFE_INTEGER, connections: 100000 }).sequence, Number.MAX_SAFE_INTEGER);
  const allPlayers = Array.from({ length: 10000 }, (_, index) => ({ playerId: id(1000 + index), state: 'lobby' }));
  assert.equal(validateHeartbeat({ ...base, connections: 10000, players: allPlayers }).players.length, 10000);
});
