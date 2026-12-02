import { ApiError } from '../errors';
import { fields, identifier, object, uuid } from '../validation';
import { TicketItem } from './crypto';
import { itemRules } from '../item-rules';

export const P2P_RULES_VERSION = 'bc-rules-1';
export interface Registration {
  matchId: string;
  p2pCode: string;
  seed: string;
  rulesVersion: string;
  players: { playerId: string; sessionPubKey: string }[];
}
export interface TicketRequest { p2pCode: string; sessionPubKey: string; items: TicketItem[]; requestId: string }
export interface ConsumedItem { playerId: string; sku: string; uses: number }
export interface Verdict { matchId: string; summaryHash: string; inputLogHash: string; winnerId: string | null; consumed: ConsumedItem[] }

export function rawBase64url(value: unknown, count: number, label: string): string {
  if (typeof value !== 'string' || !/^[A-Za-z0-9_-]+$/.test(value)) throw new ApiError('invalid_request', `Invalid ${label}.`);
  const decoded = Buffer.from(value, 'base64url');
  if (decoded.length !== count || decoded.toString('base64url') !== value) throw new ApiError('invalid_request', `Invalid ${label}.`);
  return value;
}
export function uint64(value: unknown): string {
  if (typeof value !== 'string' || !/^(0|[1-9][0-9]{0,19})$/.test(value) || BigInt(value) > 18446744073709551615n) {
    throw new ApiError('invalid_seed', 'Seed must be a canonical decimal uint64 string.');
  }
  return value;
}
export function rules(value: unknown): string {
  if (value !== P2P_RULES_VERSION) throw new ApiError('unsupported_rules', 'Unsupported P2P rules version.', 409);
  return value;
}
export function code(value: unknown): string {
  if (typeof value !== 'string' || !/^[A-Z0-9]{6,16}$/.test(value)) throw new ApiError('invalid_code', 'Invalid P2P room code.');
  return value;
}
export function safeInt(value: unknown, min: number, max: number, label: string): number {
  if (typeof value !== 'number' || !Number.isSafeInteger(value) || Object.is(value, -0) || value < min || value > max) throw new ApiError('invalid_request', `Invalid ${label}.`);
  return value;
}
export function hexHash(value: unknown): string {
  if (typeof value !== 'string' || !/^[a-f0-9]{64}$/.test(value)) throw new ApiError('invalid_hash', 'Expected a lowercase SHA-256 digest.');
  return value;
}
export function registration(value: unknown): Registration {
  const body = object(value); fields(body, ['matchId', 'p2pCode', 'seed', 'rulesVersion', 'players']);
  if (!Array.isArray(body.players) || body.players.length !== 2) throw new ApiError('invalid_players', 'P2P registration requires exactly two players.');
  const players = body.players.map((value) => {
    const player = object(value); fields(player, ['playerId', 'sessionPubKey']);
    return { playerId: uuid(player.playerId).toLowerCase(), sessionPubKey: rawBase64url(player.sessionPubKey, 32, 'session public key') };
  });
  if (players[0]!.playerId === players[1]!.playerId || players[0]!.sessionPubKey === players[1]!.sessionPubKey) throw new ApiError('invalid_players', 'Players and session keys must be distinct.');
  return { matchId: identifier(body.matchId, 'match ID', 8, 128), p2pCode: code(body.p2pCode), seed: uint64(body.seed), rulesVersion: rules(body.rulesVersion), players };
}
export function ticketRequest(value: unknown): TicketRequest {
  const body = object(value); fields(body, ['p2pCode', 'sessionPubKey', 'items', 'requestId']);
  if (!Array.isArray(body.items) || body.items.length > 8) throw new ApiError('invalid_items', 'At most eight item slots are supported.');
  const slots = new Set<number>();
  const items = body.items.map((value) => {
    const item = object(value); fields(item, ['slot', 'sku', 'uses']);
    const slot = safeInt(item.slot, 0, 7, 'slot');
    if (slots.has(slot)) throw new ApiError('invalid_items', 'Duplicate item slot.');
    slots.add(slot);
    const sku = identifier(item.sku, 'SKU', 1, 64);
    if (!itemRules().items.some((definition) => definition.sku === sku)) throw new ApiError('unsupported_item', 'This item has no supported P2P rule.', 409);
    return { slot, sku, uses: safeInt(item.uses, 1, 99, 'uses') };
  });
  return { p2pCode: code(body.p2pCode), sessionPubKey: rawBase64url(body.sessionPubKey, 32, 'session public key'),
    items, requestId: identifier(body.requestId, 'request ID', 8, 128) };
}
export function verdict(value: unknown): Verdict {
  const body = object(value); fields(body, ['matchId', 'summaryHash', 'inputLogHash', 'winnerId', 'consumed']);
  if (!Array.isArray(body.consumed) || body.consumed.length > 16) throw new ApiError('invalid_consumed', 'Invalid consumption list.');
  const seen = new Set<string>();
  const consumed = body.consumed.map((value) => {
    const item = object(value); fields(item, ['playerId', 'sku', 'uses']);
    const playerId = uuid(item.playerId).toLowerCase(), sku = identifier(item.sku, 'SKU', 1, 64);
    const key = `${playerId}:${sku}`;
    if (seen.has(key)) throw new ApiError('invalid_consumed', 'Duplicate consumption row.');
    seen.add(key);
    return { playerId, sku, uses: safeInt(item.uses, 1, 792, 'consumed uses') };
  }).sort((a, b) => `${a.playerId}:${a.sku}`.localeCompare(`${b.playerId}:${b.sku}`));
  return { matchId: identifier(body.matchId, 'match ID', 8, 128), summaryHash: hexHash(body.summaryHash),
    inputLogHash: hexHash(body.inputLogHash), winnerId: body.winnerId === null ? null : uuid(body.winnerId).toLowerCase(), consumed };
}
