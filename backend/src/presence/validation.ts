import { ApiError } from '../errors';
import { fields, object } from '../validation';
import { PRESENCE_MAX_CONNECTIONS, PRESENCE_MAX_PLAYERS, PresenceHeartbeat, PresencePlayer } from './contracts';

function presenceUuid(value: unknown): string {
  if (typeof value !== 'string' || !/^[0-9a-f]{8}-[0-9a-f]{4}-[1-8][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i.test(value)) {
    throw new ApiError('invalid_presence', 'Presence identifiers must be UUIDs.');
  }
  return value.toLowerCase();
}
export function validateHeartbeat(input: unknown): PresenceHeartbeat {
  const body = object(input);
  fields(body, ['serverId', 'sequence', 'connections', 'players']);
  const serverId = presenceUuid(body.serverId);
  if (typeof body.sequence !== 'number' || !Number.isSafeInteger(body.sequence) || body.sequence < 1) {
    throw new ApiError('invalid_presence', 'Presence sequence must be a positive safe integer.');
  }
  if (typeof body.connections !== 'number' || !Number.isSafeInteger(body.connections) || Object.is(body.connections, -0)
    || body.connections < 0 || body.connections > PRESENCE_MAX_CONNECTIONS) {
    throw new ApiError('invalid_presence', 'Invalid connection count.');
  }
  if (!Array.isArray(body.players) || body.players.length > PRESENCE_MAX_PLAYERS) {
    throw new ApiError('invalid_presence', 'Too many players in presence snapshot.');
  }
  const ids = new Set<string>();
  const players: PresencePlayer[] = body.players.map((input) => {
    const player = object(input);
    fields(player, ['playerId', 'state']);
    const playerId = presenceUuid(player.playerId);
    if (ids.has(playerId)) throw new ApiError('invalid_presence', 'Duplicate player in presence snapshot.');
    if (player.state !== 'lobby' && player.state !== 'queue' && player.state !== 'match') {
      throw new ApiError('invalid_presence', 'Invalid player presence state.');
    }
    ids.add(playerId);
    return { playerId, state: player.state };
  });
  if (players.length > body.connections) throw new ApiError('invalid_presence', 'Player count cannot exceed raw connection count.');
  // A heartbeat reports a set. Reordering the same members is an idempotent duplicate,
  // while changing a member/state/connections at the same sequence is a conflict.
  players.sort((one, two) => one.playerId < two.playerId ? -1 : one.playerId > two.playerId ? 1 : 0);
  return { serverId, sequence: body.sequence, connections: body.connections, players };
}
