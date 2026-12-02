import { createHash, createPublicKey, verify } from 'node:crypto';
import { ApiError } from '../errors';
import { fields, identifier, object, uuid } from '../validation';
import { canonicalBytes, SignedTicket } from './crypto';
import { hexHash, rawBase64url, rules, safeInt } from './contracts';
import { itemRules } from '../item-rules';

export interface Summary {
  v: 1;
  matchId: string;
  ticketIds: [string, string];
  finalFrame: number;
  inputLogHash: string;
  finalStateHash: string;
  winnerId: string | null;
  rulesVersion: string;
}
export interface ItemUse { player: number; slot: number; target: number }
export type InputRow = [number, number, number] | [number, number, number, ItemUse[]];
export interface ValidatedLog { rows: InputRow[]; canonical: Buffer; hash: string }
export const RESULT_DOMAIN = Buffer.from('Tetris/P2P/result/v1\0', 'utf8');

export function parseSummary(value: unknown): Summary {
  const body = object(value);
  fields(body, ['v', 'matchId', 'ticketIds', 'finalFrame', 'inputLogHash', 'finalStateHash', 'winnerId', 'rulesVersion']);
  if (body.v !== 1 || !Array.isArray(body.ticketIds) || body.ticketIds.length !== 2) throw new ApiError('invalid_summary', 'Unsupported P2P summary.');
  const ticketIds: [string, string] = [identifier(body.ticketIds[0], 'host ticket ID', 1, 128), identifier(body.ticketIds[1], 'guest ticket ID', 1, 128)];
  if (ticketIds[0] === ticketIds[1]) throw new ApiError('invalid_summary', 'Tickets must be distinct.');
  return { v: 1, matchId: identifier(body.matchId, 'match ID', 8, 128), ticketIds,
    finalFrame: safeInt(body.finalFrame, 1, 54000, 'final frame'), inputLogHash: hexHash(body.inputLogHash),
    finalStateHash: hexHash(body.finalStateHash), winnerId: body.winnerId === null ? null : uuid(body.winnerId).toLowerCase(), rulesVersion: rules(body.rulesVersion) };
}
export function summaryHash(value: Summary): string { return createHash('sha256').update(canonicalBytes(parseSummary(value))).digest('hex'); }
export function resultSigningBytes(value: Summary): Buffer { return Buffer.concat([RESULT_DOMAIN, canonicalBytes(parseSummary(value))]); }
export function verifyResultSignature(summary: Summary, sessionSig: unknown, sessionPubKey: string): void {
  const signature = Buffer.from(rawBase64url(sessionSig, 64, 'session signature'), 'base64url');
  const rawKey = Buffer.from(rawBase64url(sessionPubKey, 32, 'session public key'), 'base64url');
  const key = createPublicKey({ key: Buffer.concat([Buffer.from('302a300506032b6570032100', 'hex'), rawKey]), format: 'der', type: 'spki' });
  if (!verify(null, resultSigningBytes(summary), key, signature)) throw new ApiError('invalid_signature', 'P2P result signature is invalid.', 403);
}

/** Strict, bounded log format; does not use the 16 KiB ticket canonicalizer. */
export function parseInputLog(value: unknown, finalFrame: number): ValidatedLog {
  safeInt(finalFrame, 1, 54000, 'final frame');
  if (!Array.isArray(value) || value.length !== finalFrame) throw new ApiError('invalid_log', 'Input log must cover every frame exactly once.');
  const rows: InputRow[] = [];
  let bytes = 2;
  const encoded: string[] = [];
  for (let frame = 0; frame < finalFrame; ++frame) {
    const entry = value[frame];
    if (!Array.isArray(entry) || (entry.length !== 3 && entry.length !== 4) || entry[0] !== frame) throw new ApiError('invalid_log', 'Input frames must be contiguous and ordered from zero.');
    const base: [number, number, number] = [frame, safeInt(entry[1], 0, 255, 'host keys'), safeInt(entry[2], 0, 255, 'guest keys')];
    let row: InputRow = base;
    if (entry.length === 4) {
      if (!Array.isArray(entry[3]) || entry[3].length > 16) throw new ApiError('invalid_log', 'At most 16 item records per frame.');
      const uses: ItemUse[] = entry[3].map((value: unknown) => {
        const item = object(value); fields(item, ['slot', 'player', 'target']);
        // Alphabetical object keys deliberately match recursive ASCII canonical order.
        return { player: safeInt(item.player, 0, 1, 'item player'), slot: safeInt(item.slot, 0, 7, 'item slot'), target: safeInt(item.target, 0, 1, 'item target') };
      });
      row = [...base, uses];
    }
    const text = JSON.stringify(row);
    bytes += Buffer.byteLength(text, 'utf8') + (frame ? 1 : 0);
    if (bytes > 2 * 1024 * 1024) throw new ApiError('invalid_log', 'Input log exceeds 2 MiB.');
    encoded.push(text); rows.push(row);
  }
  const canonical = Buffer.from(`[${encoded.join(',')}]`, 'utf8');
  return { rows, canonical, hash: createHash('sha256').update(canonical).digest('hex') };
}

/** Allowance checks only. The replay worker must independently validate actual game legality. */
export function consumptionFromLog(log: ValidatedLog, tickets: [SignedTicket, SignedTicket]): { playerId: string; sku: string; uses: number }[] {
  const counts = new Map<string, number>();
  const aggregate = new Map<string, { playerId: string; sku: string; uses: number }>();
  for (const row of log.rows) {
    if (row.length !== 4) continue;
    for (const use of row[3]) {
      const ticket = tickets[use.player]!;
      const item = ticket.items.find((item) => item.slot === use.slot);
      if (!item) throw new ApiError('invalid_item_use', 'Input log uses an unreserved item slot.', 409);
      const definition = itemRules().items.find((definition) => definition.sku === item.sku);
      if (!definition || use.target !== (definition.target === 'self' ? use.player : 1 - use.player)) throw new ApiError('invalid_item_use', 'Item target does not match immutable rules.', 409);
      const key = `${use.player}:${use.slot}`;
      const count = (counts.get(key) ?? 0) + 1;
      if (count > item.uses) throw new ApiError('invalid_item_use', 'Input log exceeds reserved item allowance.', 409);
      counts.set(key, count);
      const aggregateKey = `${ticket.playerId}:${item.sku}`;
      const consumed = aggregate.get(aggregateKey) ?? { playerId: ticket.playerId, sku: item.sku, uses: 0 };
      ++consumed.uses; aggregate.set(aggregateKey, consumed);
    }
  }
  return [...aggregate.values()].sort((a, b) => `${a.playerId}:${a.sku}`.localeCompare(`${b.playerId}:${b.sku}`));
}
