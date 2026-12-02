export const PRESENCE_CLOCK = Symbol('PRESENCE_CLOCK');
export const PRESENCE_TTL_MS = 30000;
export const PRESENCE_RETENTION_MS = 10 * 60 * 1000;
export const PRESENCE_MAX_ACTIVE_SERVERS = 128;
export const PRESENCE_MAX_HISTORY = 4096;
export const PRESENCE_MAX_PLAYERS = 10000;
export const PRESENCE_MAX_CONNECTIONS = 100000;

export type PlayerPresenceState = 'lobby' | 'queue' | 'match';
export interface PresencePlayer { playerId: string; state: PlayerPresenceState }
export interface PresenceHeartbeat {
  serverId: string;
  sequence: number;
  connections: number;
  players: PresencePlayer[];
}
export interface PresenceClock { wallTimeMs(): number; monotonicMs(): number }
export interface PresenceAck {
  serverId: string;
  sequence: number;
  acceptedAt: string;
  expiresAt: string;
  idempotent: boolean;
}
export interface PresenceOverview {
  observedAt: string;
  fresh: boolean;
  source: 'game-server-heartbeats';
  ttlSeconds: 30;
  onlinePlayers: number | null;
  lobbyPlayers: number | null;
  queuedPlayers: number | null;
  playingPlayers: number | null;
  connections: number | null;
  reportingServers: number | null;
}
