import { ApiError } from './errors';
import type { MatchResult, PurchaseInput } from './contracts';

export function object(value: unknown): Record<string, unknown> {
  if (!value || typeof value !== 'object' || Array.isArray(value)) throw new ApiError('invalid_request', 'Expected a JSON object.');
  return value as Record<string, unknown>;
}
export function fields(body: Record<string, unknown>, allowed: string[]): void {
  if (Object.keys(body).some((key) => !allowed.includes(key))) throw new ApiError('invalid_request', 'Unknown request field.');
}
export function identifier(value: unknown, label: string, min = 1, max = 128): string {
  if (typeof value !== 'string' || value.length < min || value.length > max || !/^[A-Za-z0-9_.:-]+$/.test(value)) {
    throw new ApiError('invalid_request', `Invalid ${label}.`);
  }
  return value;
}
export function uuid(value: unknown): string {
  if (typeof value !== 'string' || !/^[0-9a-f]{8}-[0-9a-f]{4}-[1-8][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i.test(value)) {
    throw new ApiError('invalid_request', 'Invalid player ID.');
  }
  return value;
}
export function playerName(value: unknown): string {
  if (typeof value !== 'string') throw new ApiError('invalid_name', 'Player name is required.');
  const name = value.normalize('NFC').trim();
  if (!name || [...name].length > 24 || /[\p{Cc}\p{Cf}]/u.test(name)) throw new ApiError('invalid_name', 'Player name must contain 1–24 visible characters.');
  return name;
}
export function purchaseInput(value: unknown): PurchaseInput {
  const body = object(value);
  fields(body, ['sku', 'qty', 'purchaseId']);
  const sku = identifier(body.sku, 'SKU', 1, 64);
  const purchaseId = identifier(body.purchaseId, 'purchase ID', 8, 128);
  if (typeof body.qty !== 'number' || !Number.isSafeInteger(body.qty) || body.qty < 1 || body.qty > 99) {
    throw new ApiError('invalid_quantity', 'Quantity must be an integer from 1 to 99.');
  }
  return { sku, qty: body.qty, purchaseId };
}
export function equipInput(value: unknown): { slot: 'theme' | 'skin'; sku: string } {
  const body = object(value);
  fields(body, ['slot', 'sku']);
  if (body.slot !== 'theme' && body.slot !== 'skin') throw new ApiError('invalid_slot', 'Unsupported equipment slot.');
  return { slot: body.slot, sku: identifier(body.sku, 'SKU', 1, 64) };
}
export function resultsInput(value: unknown): MatchResult[] {
  if (!Array.isArray(value) || value.length < 2 || value.length > 10) throw new ApiError('invalid_results', 'Expected 2–10 match participants.');
  const seen = new Set<string>();
  return value.map((entry) => {
    const row = object(entry);
    fields(row, ['playerId', 'won']);
    const playerId = uuid(row.playerId);
    if (seen.has(playerId) || typeof row.won !== 'boolean') throw new ApiError('invalid_results', 'Duplicate player or invalid result.');
    seen.add(playerId);
    return { playerId, won: row.won };
  });
}
