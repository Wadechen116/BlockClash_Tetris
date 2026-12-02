import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { actorFingerprint, validAdminKey } from '../src/admin/security';
import { catalogCreate, catalogPatch, pageInput } from '../src/admin/validation';

const catalogItem = { sku: 'item_haste', name: '疾速核心', kind: 'item', price: 35, currency: 'coins',
  stackable: true, description: '由對戰規則定義效果。', active: true };

test('admin keys fail closed for missing/weak/reused worker credentials and match in constant-time helper', () => {
  const secret = 'admin-'.repeat(8);
  const worker = 'worker-'.repeat(8);
  assert.equal(validAdminKey(secret, secret, worker), true);
  assert.equal(validAdminKey('wrong', secret, worker), false);
  assert.equal(validAdminKey(`${secret}x`, secret, worker), false);
  assert.equal(validAdminKey(secret, '', worker), false);
  assert.equal(validAdminKey('x'.repeat(31), 'x'.repeat(31), worker), false);
  assert.equal(validAdminKey(worker, worker, worker), false);
  assert.equal(validAdminKey('a'.repeat(32), 'a'.repeat(32), worker), true);
  assert.equal(validAdminKey('a'.repeat(4097), 'a'.repeat(4097), worker), false);
  assert.equal(validAdminKey('a'.repeat(32) + '\n', 'a'.repeat(32) + '\n', worker), false);
  const actor = actorFingerprint(secret);
  assert.match(actor, /^key:[0-9a-f]{16}$/);
  assert.equal(actor, actorFingerprint(secret));
  assert.notEqual(actor, actorFingerprint(worker));
  assert.equal(actor.includes(secret), false);
});

test('catalog creation enforces integer money, explicit booleans and item ownership semantics', () => {
  assert.deepEqual(catalogCreate(catalogItem), catalogItem);
  for (const price of [-1, 0, 0.5, 10000001, '35', NaN, Infinity]) {
    assert.throws(() => catalogCreate({ ...catalogItem, price }));
  }
  for (const field of ['active', 'stackable']) {
    for (const value of ['true', 1, null]) assert.throws(() => catalogCreate({ ...catalogItem, [field]: value }));
  }
  assert.throws(() => catalogCreate({ ...catalogItem, currency: 'USD' }));
  assert.throws(() => catalogCreate({ ...catalogItem, kind: 'theme' }));
  assert.throws(() => catalogCreate({ ...catalogItem, kind: 'item', stackable: false }));
  assert.doesNotThrow(() => catalogCreate({ ...catalogItem, kind: 'theme', stackable: false }));
  assert.throws(() => catalogCreate({ ...catalogItem, kind: { toString: 'invalid' } }));
});

test('catalog rejects mass assignment, SQL-like identifiers, hidden text and missing required fields', () => {
  for (const extra of [{ version: 100 }, { cooldownFrames: 0 }, { balance: 99999 }, { owner: 'admin' }]) {
    assert.throws(() => catalogCreate({ ...catalogItem, ...extra }));
  }
  assert.throws(() => catalogCreate({ ...catalogItem, sku: "'; DROP TABLE catalog;--" }));
  assert.throws(() => catalogCreate({ ...catalogItem, name: 'A'.repeat(97) }));
  assert.throws(() => catalogCreate({ ...catalogItem, name: 'a\u200bb' }));
  assert.throws(() => catalogCreate({ ...catalogItem, description: 'a\0b' }));
  assert.throws(() => catalogCreate({ ...catalogItem, description: 'a'.repeat(4097) }));
  assert.equal(catalogCreate({ ...catalogItem, name: ' e\u0301 ' }).name, 'é');
  assert.equal(catalogCreate({ ...catalogItem, description: '第一行\n第二行' }).description, '第一行\n第二行');
  const { active: _active, ...missing } = catalogItem;
  assert.throws(() => catalogCreate(missing));
});

test('catalog patch requires optimistic version and prohibits changing effect/type/currency contracts', () => {
  assert.deepEqual(catalogPatch({ expectedVersion: 1, price: 40, active: false }), { expectedVersion: 1, price: 40, active: false });
  for (const expectedVersion of [undefined, 0, -1, '1', 1.5, 2147483647, Infinity]) {
    assert.throws(() => catalogPatch({ expectedVersion, name: '新名稱' }));
  }
  assert.throws(() => catalogPatch({ expectedVersion: 1 }));
  for (const extra of [{ sku: 'other' }, { currency: 'gems' }, { kind: 'skin' }, { stackable: false }, { magnitude: 999 }]) {
    assert.throws(() => catalogPatch({ expectedVersion: 1, price: 40, ...extra }));
  }
  assert.throws(() => catalogPatch({ expectedVersion: 1, active: 'false' }));
  assert.throws(() => catalogPatch({ expectedVersion: 1, price: null }));
});

test('pagination is bounded, rejects arrays/unknown filters and validates player identity', () => {
  assert.deepEqual(pageInput({}), { limit: 25, offset: 0 });
  assert.deepEqual(pageInput({ limit: '100', offset: '10000' }), { limit: 100, offset: 10000 });
  for (const limit of ['0', '101', '-1', '1.5', '1e2', '01', ['25'], 25, null]) assert.throws(() => pageInput({ limit }));
  for (const offset of ['-1', '10001', '0.5', '00', ['0']]) assert.throws(() => pageInput({ offset }));
  const playerId = randomUUID();
  assert.deepEqual(pageInput({ playerId }, true), { limit: 25, offset: 0, playerId });
  assert.throws(() => pageInput({ playerId }));
  assert.throws(() => pageInput({ playerId: 'not-an-id' }, true));
  assert.throws(() => pageInput({ sort: 'token_hash' }, true));
});
