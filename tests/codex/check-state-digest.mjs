import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';

// Pipe export-state-digest's output to stdin. Node independently frames and hashes
// the actual C++ state bytes; this verifies byte-level interoperability, not replay legality.
const vector = JSON.parse(readFileSync(0, 'utf8'));
assert.equal(vector.stateBytesVersion, 1);
const states = [vector.hostHex, vector.guestHex].map(hex => {
  assert.match(hex, /^(?:[a-f0-9]{2})+$/);
  const bytes = Buffer.from(hex, 'hex');
  assert.equal(bytes.subarray(0, 4).toString('ascii'), 'BCSB');
  assert.equal(bytes.readUInt16LE(4), vector.stateBytesVersion);
  return bytes;
});
function hashPair(pair, domain = Buffer.from('Tetris/P2P/state/v1\0')) {
  const hash = createHash('sha256').update(domain);
  for (const state of pair) {
    const size = Buffer.alloc(4); size.writeUInt32LE(state.length);
    hash.update(size).update(state);
  }
  return hash.digest('hex');
}
assert.equal(hashPair(states), vector.finalStateHash);
assert.notEqual(hashPair([...states].reverse()), vector.finalStateHash);
assert.notEqual(hashPair(states, Buffer.from('Tetris/P2P/state/v1')), vector.finalStateHash);
const altered = Buffer.from(states[0]); altered[20] ^= 1;
assert.notEqual(hashPair([altered, states[1]]), vector.finalStateHash);
console.log(`PASS: stateBytes v1 / C++ SHA256 matches Node, lengths ${states.map(b => b.length).join('/')}, host order/domain/tamper sensitive.`);
