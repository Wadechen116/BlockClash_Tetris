import { Inject, Injectable, Optional } from '@nestjs/common';
import { createHash } from 'node:crypto';
import { ApiError } from '../errors';
import { PRESENCE_CLOCK, PRESENCE_MAX_ACTIVE_SERVERS, PRESENCE_MAX_HISTORY, PRESENCE_RETENTION_MS,
  PRESENCE_TTL_MS, PresenceAck, PresenceClock, PresenceHeartbeat, PresenceOverview, PlayerPresenceState } from './contracts';
import { validateHeartbeat } from './validation';

interface WorkerRecord {
  sequence: number;
  hash: string;
  ack: PresenceAck;
  expiresMono: number;
  forgetMono: number;
  snapshot?: PresenceHeartbeat;
}

/**
 * Trusted worker status source for ONE business-service process. No database/distributed-state
 * claim: multiple Nest replicas need a shared store before their counters can be combined.
 * Identity history survives lease expiry for ten more minutes, not process restarts.
 */
@Injectable()
export class PresenceService {
  private readonly workers = new Map<string, WorkerRecord>();
  private readonly clock: PresenceClock;
  constructor(@Optional() @Inject(PRESENCE_CLOCK) clock?: PresenceClock) {
    this.clock = clock ?? { wallTimeMs: () => Date.now(), monotonicMs: () => performance.now() };
  }

  private time(): { wall: number; mono: number } {
    const wall = this.clock.wallTimeMs(), mono = this.clock.monotonicMs();
    if (!Number.isSafeInteger(wall) || wall < 0 || wall > 8640000000000000 - PRESENCE_TTL_MS
      || !Number.isFinite(mono) || mono < 0 || mono > Number.MAX_SAFE_INTEGER - PRESENCE_TTL_MS - PRESENCE_RETENTION_MS) {
      throw new Error('Invalid presence clock configuration.');
    }
    return { wall, mono };
  }
  private prune(now: number): void {
    for (const [id, record] of this.workers) {
      if (now >= record.forgetMono) this.workers.delete(id);
      else if (now >= record.expiresMono) record.snapshot = undefined; // Release potentially large player arrays.
    }
  }

  /** Call only behind authenticated InternalGuard. No heartbeat timestamps are accepted from clients. */
  heartbeat(input: unknown): PresenceAck {
    const snapshot = validateHeartbeat(input);
    const { wall, mono } = this.time();
    this.prune(mono);
    const hash = createHash('sha256').update(JSON.stringify(snapshot), 'utf8').digest('hex');
    const prior = this.workers.get(snapshot.serverId);
    if (prior && snapshot.sequence < prior.sequence) throw new ApiError('presence_sequence_outdated', 'Presence sequence is older than the last accepted snapshot.', 409);
    if (prior && snapshot.sequence === prior.sequence) {
      if (prior.hash !== hash) throw new ApiError('presence_sequence_conflict', 'Presence sequence is already bound to another snapshot.', 409);
      // Duplicate deliveries do not revive a crashed worker or extend history retention.
      return { ...prior.ack, idempotent: true };
    }
    let active = 0;
    for (const record of this.workers.values()) if (record.snapshot) ++active;
    if (!prior?.snapshot && active >= PRESENCE_MAX_ACTIVE_SERVERS) {
      throw new ApiError('presence_capacity', 'Active reporting-server capacity is reached.', 503);
    }
    // Keep retained sequence tombstones; do not silently drop anti-replay history to make room.
    if (!prior && this.workers.size >= PRESENCE_MAX_HISTORY) {
      throw new ApiError('presence_capacity', 'Reporting-server history capacity is reached.', 503);
    }
    const ack: PresenceAck = { serverId: snapshot.serverId, sequence: snapshot.sequence,
      acceptedAt: new Date(wall).toISOString(), expiresAt: new Date(wall + PRESENCE_TTL_MS).toISOString(), idempotent: false };
    this.workers.set(snapshot.serverId, { sequence: snapshot.sequence, hash, ack,
      expiresMono: mono + PRESENCE_TTL_MS, forgetMono: mono + PRESENCE_TTL_MS + PRESENCE_RETENTION_MS, snapshot });
    return { ...ack };
  }

  /** Call only behind admin authorization. Unknown/stale is deliberately different from a measured zero. */
  overview(): PresenceOverview {
    const { wall, mono } = this.time();
    this.prune(mono);
    const base = { observedAt: new Date(wall).toISOString(), source: 'game-server-heartbeats' as const, ttlSeconds: 30 as const };
    const players = new Map<string, PlayerPresenceState>();
    const priority: Record<PlayerPresenceState, number> = { lobby: 0, queue: 1, match: 2 };
    let connections = 0, reportingServers = 0;
    for (const record of this.workers.values()) {
      if (!record.snapshot) continue;
      ++reportingServers;
      connections += record.snapshot.connections;
      for (const player of record.snapshot.players) {
        const prior = players.get(player.playerId);
        if (prior === undefined || priority[player.state] > priority[prior]) players.set(player.playerId, player.state);
      }
    }
    if (!reportingServers) return { ...base, fresh: false, onlinePlayers: null, lobbyPlayers: null,
      queuedPlayers: null, playingPlayers: null, connections: null, reportingServers: null };
    let lobbyPlayers = 0, queuedPlayers = 0, playingPlayers = 0;
    for (const state of players.values()) {
      if (state === 'match') ++playingPlayers;
      else if (state === 'queue') ++queuedPlayers;
      else ++lobbyPlayers;
    }
    return { ...base, fresh: true, onlinePlayers: players.size, lobbyPlayers, queuedPlayers, playingPlayers, connections, reportingServers };
  }
}
