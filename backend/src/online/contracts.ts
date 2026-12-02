import { ApiError } from '../errors';
import { fields, object, uuid } from '../validation';
import { itemRules } from '../item-rules';

export interface Allowance { slot: number; sku: string; uses: number }
export interface Participant { playerId: string; team: number; items: Allowance[] }
export interface Reserve { matchId: string; workerId: string; rulesVersion: string; players: Participant[] }
export interface Use { useId: string; playerId: string; slot: number; frame: number; targetId: string }
export interface Commit { matchId: string; results: { playerId: string; won: boolean }[]; uses: Use[] }
export interface Release { matchId: string; reason: 'start_failed' | 'aborted' | 'worker_restart' | 'shutdown' }
function invalid(message: string): never { throw new ApiError('invalid_request', message); }
export const matchId = (value: unknown): string => uuid(value).toLowerCase();
function number(value: unknown, min: number, max: number): number {
  if (typeof value !== 'number' || !Number.isSafeInteger(value) || Object.is(value, -0) || value < min || value > max) return invalid('Invalid integer.');
  return value;
}

export function reserveInput(value: unknown): Reserve {
  const body = object(value); fields(body, ['matchId', 'workerId', 'rulesVersion', 'players']);
  const rules = itemRules();
  if (body.rulesVersion !== rules.rulesVersion) throw new ApiError('item_unavailable', 'Unsupported immutable rules version.', 409);
  if (!Array.isArray(body.players) || body.players.length < 2 || body.players.length > 10 || body.players.length % 2) return invalid('Expected equally sized teams of 1–5 players.');
  const seen = new Set<string>(), counts = [0, 0];
  const players = body.players.map((value): Participant => {
    const row = object(value); fields(row, ['playerId', 'team', 'items']);
    const playerId = matchId(row.playerId), team = number(row.team, 0, 1);
    if (seen.has(playerId)) return invalid('Duplicate player.'); seen.add(playerId); counts[team]!++;
    if (!Array.isArray(row.items) || row.items.length > 8) return invalid('At most eight slots are supported.');
    const slots = new Set<number>(), skus = new Set<string>();
    const items = row.items.map((value): Allowance => {
      const entry = object(value); fields(entry, ['slot', 'sku', 'uses']);
      const slot = number(entry.slot, 0, 7);
      if (typeof entry.sku !== 'string' || !rules.items.some((item) => item.sku === entry.sku)) throw new ApiError('item_unavailable', 'Item has no approved immutable rule.', 409);
      if (slots.has(slot) || skus.has(entry.sku)) return invalid('Duplicate slot or SKU.');
      slots.add(slot); skus.add(entry.sku);
      return { slot, sku: entry.sku, uses: number(entry.uses, 1, 99) };
    }).sort((a, b) => a.slot - b.slot);
    return { playerId, team, items };
  });
  if (counts[0] !== counts[1]) return invalid('Teams must have equal size.');
  return { matchId: matchId(body.matchId), workerId: matchId(body.workerId), rulesVersion: rules.rulesVersion, players };
}

export function commitInput(value: unknown): Commit {
  const body = object(value); fields(body, ['matchId', 'results', 'uses']);
  if (!Array.isArray(body.results) || body.results.length < 2 || body.results.length > 10) return invalid('Invalid result list.');
  const seenPlayers = new Set<string>();
  const results = body.results.map((value) => {
    const row = object(value); fields(row, ['playerId', 'won']);
    const playerId = matchId(row.playerId);
    if (seenPlayers.has(playerId) || typeof row.won !== 'boolean') return invalid('Duplicate player or invalid outcome.');
    seenPlayers.add(playerId); return { playerId, won: row.won };
  });
  if (!Array.isArray(body.uses) || body.uses.length > 7920) return invalid('Too many use events.');
  const seenUses = new Set<string>(); let previous = -1;
  const uses = body.uses.map((value): Use => {
    const row = object(value); fields(row, ['useId', 'playerId', 'slot', 'frame', 'targetId']);
    const useId = matchId(row.useId), frame = number(row.frame, 0, 54000);
    if (seenUses.has(useId) || frame < previous) return invalid('Duplicate or unordered use event.');
    seenUses.add(useId); previous = frame;
    return { useId, playerId: matchId(row.playerId), slot: number(row.slot, 0, 7), frame, targetId: matchId(row.targetId) };
  });
  return { matchId: matchId(body.matchId), results, uses };
}
export function releaseInput(value: unknown): Release {
  const body = object(value); fields(body, ['matchId', 'reason']);
  if (!['start_failed', 'aborted', 'worker_restart', 'shutdown'].some((reason) => reason === body.reason)) return invalid('Invalid release reason.');
  return { matchId: matchId(body.matchId), reason: body.reason as Release['reason'] };
}

export function consumption(request: Commit, reservation: Reserve): Map<string, number> {
  if (request.results.length !== reservation.players.length) return invalid('Results must include every participant.');
  const outcomes = new Map<number, boolean>(), players = new Map(reservation.players.map((row) => [row.playerId, row]));
  reservation.players.forEach((player, index) => {
    const result = request.results[index]!;
    if (result.playerId !== player.playerId || (outcomes.has(player.team) && outcomes.get(player.team) !== result.won)) return invalid('Results must preserve registration order and team outcome.');
    outcomes.set(player.team, result.won);
  });
  if (outcomes.get(0) && outcomes.get(1)) return invalid('Both teams cannot win.');
  const used = new Map<string, number>(), definitions = new Map(itemRules().items.map((row) => [row.sku, row]));
  for (const event of request.uses) {
    const player = players.get(event.playerId), target = players.get(event.targetId);
    const allowance = player?.items.find((item) => item.slot === event.slot);
    if (!player || !target || !allowance) return invalid('Use references an unavailable participant or slot.');
    const rule = definitions.get(allowance.sku);
    if (!rule || (rule.target === 'self' ? target.playerId !== player.playerId : target.team === player.team)) return invalid('Invalid item target.');
    const key = `${player.playerId}:${event.slot}`, count = (used.get(key) ?? 0) + 1;
    if (count > allowance.uses) return invalid('Use exceeds reserved allowance.');
    used.set(key, count);
  }
  return used;
}
