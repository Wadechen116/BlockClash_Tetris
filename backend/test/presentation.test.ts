import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { presentationFor } from '../src/presentation';
import { itemRules } from '../src/item-rules';
import { canonicalBytes } from '../src/p2p/crypto';

test('unknown catalog resources use bundled generic fallbacks without reflecting paths or URLs', () => {
  const unknown = presentationFor('https://untrusted.invalid/asset.png', 'theme');
  assert.equal(unknown.iconId, 'theme');
  assert.equal(unknown.materialId, null);
  assert.equal(unknown.previewId, null);
  assert.equal(presentationFor('../../secret', 'unknown').iconId, 'item');
  assert.equal(presentationFor('ocean', 'theme').materialId, 'ocean');
});

test('published rule metadata is independently cloned and its canonical content hash is verifiable', () => {
  const { contentHash, ...rules } = itemRules();
  assert.equal(createHash('sha256').update(canonicalBytes(rules)).digest('hex'), contentHash);
  const copy = itemRules();
  copy.items[0]!.magnitude = 999999;
  copy.items.pop();
  assert.equal(itemRules().items.length, rules.items.length);
  assert.notEqual(itemRules().items[0]!.magnitude, copy.items[0]!.magnitude);
  assert.equal(itemRules().contentHash, contentHash);
});
