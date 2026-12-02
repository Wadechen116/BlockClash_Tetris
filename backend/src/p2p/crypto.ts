import { createPublicKey, KeyObject, sign, verify } from 'node:crypto';

/** Protocol-specific format, deliberately not a general-purpose JSON canonicalization standard. */
export const TICKET_DOMAIN = Buffer.from('Tetris/P2P/ticket/v1\0', 'utf8');
const MAX_CANONICAL_BYTES = 16384;
const SIGNED_KEYS = ['v', 'kid', 'ticketId', 'matchId', 'seed', 'playerId', 'peerPlayerId', 'items',
  'rulesVersion', 'sessionPubKey', 'issuedAt', 'expiresAt'] as const;
const ED25519_SPKI_PREFIX = Buffer.from('302a300506032b6570032100', 'hex');

export class TicketError extends Error {
  constructor(public readonly code: 'invalid_format' | 'unknown_key' | 'invalid_signature' | 'expired' | 'not_yet_valid' | 'context_mismatch', message: string) {
    super(message);
    this.name = 'TicketError';
  }
}

export interface TicketItem { slot: number; sku: string; uses: number }
export interface TicketPayload {
  v: 1;
  kid: string;
  ticketId: string;
  matchId: string;
  /** Canonical unsigned decimal uint64 string; never convert this to a JavaScript number. */
  seed: string;
  playerId: string;
  peerPlayerId: string;
  items: TicketItem[];
  rulesVersion: string;
  sessionPubKey: string;
  issuedAt: number;
  expiresAt: number;
}
export interface SignedTicket extends TicketPayload { sig: string }
export interface TicketContext {
  matchId: string;
  playerId: string;
  peerPlayerId: string;
  seed: string;
  rulesVersion: string;
  /** Supply when the handshake already knows the expected peer's ephemeral key. */
  sessionPubKey?: string;
}

function invalid(message: string): never { throw new TicketError('invalid_format', message); }
function scalarString(value: string): boolean {
  // Reject unpaired UTF-16 surrogates; all implementations must sign Unicode scalar UTF-8.
  for (let index = 0; index < value.length; ++index) {
    const unit = value.charCodeAt(index);
    if (unit >= 0xd800 && unit <= 0xdbff) {
      const low = value.charCodeAt(++index);
      if (!(low >= 0xdc00 && low <= 0xdfff)) return false;
    } else if (unit >= 0xdc00 && unit <= 0xdfff) return false;
  }
  return true;
}

/**
 * UTF-8 JSON with recursively ASCII-sorted object keys, original array order and no whitespace.
 * NFC strings are required, never silently normalized. Integers must be safe; -0 is forbidden.
 */
export function canonicalBytes(value: unknown): Buffer {
  let bytes = 0;
  let nodes = 0;
  const emit = (text: string): string => {
    bytes += Buffer.byteLength(text, 'utf8');
    if (bytes > MAX_CANONICAL_BYTES) invalid('Canonical object exceeds 16 KiB.');
    return text;
  };
  const encode = (entry: unknown, depth: number): string => {
    if (depth > 16 || ++nodes > 2048) invalid('Canonical object is too complex.');
    if (entry === null) return emit('null');
    if (typeof entry === 'boolean') return emit(entry ? 'true' : 'false');
    if (typeof entry === 'number') {
      if (!Number.isSafeInteger(entry) || Object.is(entry, -0)) invalid('Only safe integer numbers are allowed.');
      return emit(String(entry));
    }
    if (typeof entry === 'string') {
      if (!scalarString(entry) || entry.normalize('NFC') !== entry) invalid('Strings must be NFC Unicode scalar text.');
      return emit(JSON.stringify(entry));
    }
    if (!entry || typeof entry !== 'object') invalid('Unsupported canonical value.');
    if (Array.isArray(entry)) {
      if (entry.length > 1024 || Reflect.ownKeys(entry).length !== entry.length + 1) invalid('Sparse or extended arrays are forbidden.');
      emit('['); emit(']');
      const values: string[] = [];
      for (let index = 0; index < entry.length; ++index) {
        const descriptor = Object.getOwnPropertyDescriptor(entry, String(index));
        if (!descriptor || !('value' in descriptor) || !descriptor.enumerable) invalid('Array entries must be ordinary values.');
        if (index) emit(',');
        values.push(encode(descriptor.value, depth + 1));
      }
      return `[${values.join(',')}]`;
    }
    if (Object.getPrototypeOf(entry) !== Object.prototype && Object.getPrototypeOf(entry) !== null) invalid('Only plain objects are allowed.');
    const keys = Reflect.ownKeys(entry);
    if (keys.length > 128 || keys.some((key) => typeof key !== 'string' || !/^[\x20-\x7e]+$/.test(key))) invalid('Object keys must be nonempty printable ASCII.');
    const values: string[] = [];
    emit('{'); emit('}');
    for (const key of (keys as string[]).sort()) {
      const descriptor = Object.getOwnPropertyDescriptor(entry, key)!;
      if (!descriptor.enumerable || !('value' in descriptor)) invalid('Object fields must be ordinary enumerable values.');
      if (values.length) emit(',');
      values.push(`${emit(JSON.stringify(key))}${emit(':')}${encode(descriptor.value, depth + 1)}`);
    }
    return `{${values.join(',')}}`;
  };
  return Buffer.from(encode(value, 0), 'utf8');
}

function object(value: unknown): Record<string, unknown> {
  if (!value || typeof value !== 'object' || Array.isArray(value)) invalid('Expected an object.');
  return value as Record<string, unknown>;
}
function exactKeys(value: Record<string, unknown>, allowed: readonly string[]): void {
  const keys = Object.keys(value);
  if (keys.length !== allowed.length || keys.some((key) => !allowed.includes(key))) invalid('Unexpected or missing ticket fields.');
}
function identifier(value: unknown, label: string, max = 128): asserts value is string {
  if (typeof value !== 'string' || value.length < 1 || value.length > max || !/^[A-Za-z0-9_.:-]+$/.test(value)) invalid(`Invalid ${label}.`);
}
function decimalSeed(value: unknown): asserts value is string {
  if (typeof value !== 'string' || !/^(0|[1-9][0-9]{0,19})$/.test(value) || BigInt(value) > 18446744073709551615n) invalid('Seed must be a canonical decimal uint64 string.');
}
function integer(value: unknown, min: number, max: number, label: string): asserts value is number {
  if (typeof value !== 'number' || !Number.isSafeInteger(value) || Object.is(value, -0) || value < min || value > max) invalid(`Invalid ${label}.`);
}
function rawBytes(value: unknown, count: number, label: string): Buffer {
  if (typeof value !== 'string' || !/^[A-Za-z0-9_-]+$/.test(value)) invalid(`Invalid ${label} encoding.`);
  const decoded = Buffer.from(value, 'base64url');
  if (decoded.length !== count || decoded.toString('base64url') !== value) invalid(`Invalid ${label} length or noncanonical base64url.`);
  return decoded;
}

export function validateTicketPayload(value: unknown): TicketPayload {
  canonicalBytes(value); // Reject accessors, exotic objects, unsupported values and size bombs first.
  const payload = object(value);
  exactKeys(payload, SIGNED_KEYS);
  if (payload.v !== 1) invalid('Unsupported ticket version.');
  identifier(payload.kid, 'key ID', 64);
  identifier(payload.ticketId, 'ticket ID');
  identifier(payload.matchId, 'match ID');
  identifier(payload.playerId, 'player ID');
  identifier(payload.peerPlayerId, 'peer ID');
  if (payload.playerId === payload.peerPlayerId) invalid('Players must be distinct.');
  decimalSeed(payload.seed);
  identifier(payload.rulesVersion, 'rules version', 64);
  rawBytes(payload.sessionPubKey, 32, 'session public key');
  integer(payload.issuedAt, 0, Number.MAX_SAFE_INTEGER, 'issuedAt');
  integer(payload.expiresAt, 0, Number.MAX_SAFE_INTEGER, 'expiresAt');
  if (payload.expiresAt <= payload.issuedAt || payload.expiresAt - payload.issuedAt > 900) invalid('Ticket lifetime must be 1–900 seconds.');
  if (!Array.isArray(payload.items) || payload.items.length > 8) invalid('At most eight item slots are allowed.');
  const slots = new Set<number>();
  for (const value of payload.items) {
    const item = object(value);
    exactKeys(item, ['slot', 'sku', 'uses']);
    integer(item.slot, 0, 7, 'item slot');
    identifier(item.sku, 'SKU', 64);
    integer(item.uses, 1, 99, 'item uses');
    if (slots.has(item.slot)) invalid('Item slots must be unique.');
    slots.add(item.slot);
  }
  // Clone to return an ordinary independent JSON value; callers cannot mutate their input afterward.
  return JSON.parse(canonicalBytes(payload).toString('utf8')) as TicketPayload;
}

export function ticketSigningBytes(payload: TicketPayload): Buffer {
  return Buffer.concat([TICKET_DOMAIN, canonicalBytes(validateTicketPayload(payload))]);
}

/** The private key must be provisioned by the issuer. This helper has no default key. */
export function signTicket(payload: TicketPayload, privateKey: KeyObject): SignedTicket {
  if (!(privateKey instanceof KeyObject) || privateKey.type !== 'private' || privateKey.asymmetricKeyType !== 'ed25519') invalid('An Ed25519 private key is required.');
  const validated = validateTicketPayload(payload);
  return { ...validated, sig: sign(null, ticketSigningBytes(validated), privateKey).toString('base64url') };
}

/**
 * Trusted keyring values are pinned raw32 Ed25519 public keys in canonical base64url.
 * A key contained in an untrusted ticket is never used as the issuer verification key.
 */
export function verifyTicket(value: unknown, keyring: ReadonlyMap<string, string>, expected: TicketContext,
  nowUtcSeconds = Math.floor(Date.now() / 1000)): TicketPayload {
  canonicalBytes(value);
  const ticket = object(value);
  exactKeys(ticket, [...SIGNED_KEYS, 'sig']);
  const { sig, ...unsigned } = ticket;
  const payload = validateTicketPayload(unsigned);
  const signature = rawBytes(sig, 64, 'signature');
  const encodedKey = keyring.get(payload.kid);
  if (encodedKey === undefined) throw new TicketError('unknown_key', 'Ticket issuer key is not trusted.');
  const publicKey = createPublicKey({ key: Buffer.concat([ED25519_SPKI_PREFIX, rawBytes(encodedKey, 32, 'issuer public key')]), format: 'der', type: 'spki' });
  if (!verify(null, ticketSigningBytes(payload), publicKey, signature)) throw new TicketError('invalid_signature', 'Ticket signature is invalid.');
  integer(nowUtcSeconds, 0, Number.MAX_SAFE_INTEGER, 'current time');
  if (nowUtcSeconds < payload.issuedAt) throw new TicketError('not_yet_valid', 'Ticket is not valid yet.');
  if (nowUtcSeconds >= payload.expiresAt) throw new TicketError('expired', 'Ticket has expired.');
  identifier(expected.matchId, 'expected match ID');
  identifier(expected.playerId, 'expected player ID');
  identifier(expected.peerPlayerId, 'expected peer ID');
  decimalSeed(expected.seed);
  identifier(expected.rulesVersion, 'expected rules version', 64);
  if (expected.sessionPubKey !== undefined) rawBytes(expected.sessionPubKey, 32, 'expected session key');
  if (payload.matchId !== expected.matchId || payload.playerId !== expected.playerId || payload.peerPlayerId !== expected.peerPlayerId
    || payload.seed !== expected.seed || payload.rulesVersion !== expected.rulesVersion
    || (expected.sessionPubKey !== undefined && payload.sessionPubKey !== expected.sessionPubKey)) {
    throw new TicketError('context_mismatch', 'Ticket does not belong to this match, peer or rules version.');
  }
  return payload;
}
