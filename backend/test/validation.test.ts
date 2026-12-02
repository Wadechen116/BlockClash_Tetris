import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { hashToken } from '../src/auth.service';
import { bearer, validInternalKey } from '../src/security';
import { equipInput, playerName, purchaseInput, resultsInput } from '../src/validation';

test('purchase validation rejects client price/currency and invalid quantities', () => {
  const valid = { sku: 'item_haste', qty: 1, purchaseId: 'purchase-001' };
  assert.deepEqual(purchaseInput(valid), valid);
  for (const qty of [-1, 0, 0.5, 100, '1', NaN, Infinity]) assert.throws(() => purchaseInput({ ...valid, qty }));
  assert.throws(() => purchaseInput({ ...valid, price: 1 }));
  assert.throws(() => purchaseInput({ ...valid, currency: 'gems' }));
  assert.throws(() => purchaseInput({ ...valid, purchaseId: '' }));
  assert.throws(() => purchaseInput({ ...valid, sku: "';DROP TABLE accounts;--" }));
});

test('names accept Chinese and reject invisible controls, oversize and blank names', () => {
  assert.equal(playerName('  方塊玩家  '), '方塊玩家');
  assert.equal(playerName('e\u0301'), 'é');
  for (const name of ['', '  ', 'A'.repeat(25), 'A\nB', 'a\u200bb']) assert.throws(() => playerName(name));
});

test('equipment validates slot and authoritative result list forbids duplicate players', () => {
  assert.deepEqual(equipInput({ slot: 'theme', sku: 'ocean' }), { slot: 'theme', sku: 'ocean' });
  assert.throws(() => equipInput({ slot: 'coins', sku: 'ocean' }));
  const one = randomUUID(), two = randomUUID();
  assert.equal(resultsInput([{ playerId: one, won: true }, { playerId: two, won: false }]).length, 2);
  assert.throws(() => resultsInput([{ playerId: one, won: true }, { playerId: one, won: false }]));
  assert.throws(() => resultsInput([{ playerId: one, won: true, coins: 999 }, { playerId: two, won: false }]));
});

test('internal secret is disabled when absent/weak and bearer format is strict', () => {
  const secret = 'a'.repeat(64);
  assert.equal(validInternalKey(secret, secret), true);
  assert.equal(validInternalKey('b'.repeat(64), secret), false);
  assert.equal(validInternalKey(secret, ''), false);
  assert.equal(validInternalKey('weak', 'weak'), false);
  assert.equal(validInternalKey(secret + 'a', secret), false);
  assert.equal(bearer(`Bearer ${secret}`), secret);
  assert.throws(() => bearer('Bearer '));
  assert.throws(() => bearer(`Bearer ${secret} extra`));
  assert.equal(hashToken(secret).length, 64);
  assert.notEqual(hashToken(secret), secret);
});
