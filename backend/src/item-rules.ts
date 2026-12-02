import { createHash } from 'node:crypto';
import { canonicalBytes } from './p2p/crypto';

// Immutable protocol draft corresponding to core ItemRules::defaults() IDs 1–3.
// Balance is provisional. Changing any definition requires a NEW rulesVersion and matching
// native/worker implementation; never silently change the meaning of an existing ticket.
const definitions = [
  { sku: 'item_haste', itemId: 1, kind: 'gravity_up', cooldownFrames: 600, durationFrames: 300,
    magnitude: 100, target: 'opponent', stack: 'refresh_max' },
  { sku: 'item_slow', itemId: 2, kind: 'gravity_down', cooldownFrames: 900, durationFrames: 300,
    magnitude: 50, target: 'self', stack: 'refresh_max' },
  { sku: 'item_obscure', itemId: 3, kind: 'preview_hide', cooldownFrames: 600, durationFrames: 240,
    magnitude: 1, target: 'opponent', stack: 'refresh_max' },
];
// v1 native loadouts map the immutable rules array to slots 0..7. Reject an
// incompatible future publication instead of exposing rules no worker can reserve.
if (definitions.length > 8 || new Set(definitions.map(item => item.sku)).size !== definitions.length) {
  throw new Error('Item rules exceed the v1 slot contract or contain duplicate SKUs.');
}
const payload = { rulesVersion: 'bc-rules-1', coreRulesVersion: 1, ticksPerSecond: 60,
  contentVersion: 1, draft: true, items: definitions };
const serialized = canonicalBytes(payload).toString('utf8');
const contentHash = createHash('sha256').update(serialized, 'utf8').digest('hex');

export function itemRules() {
  // Never expose a mutable reference that could change the active rule version in-process.
  return { ...JSON.parse(serialized) as typeof payload, contentHash };
}
