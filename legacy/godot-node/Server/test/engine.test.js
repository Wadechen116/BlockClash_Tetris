import test from 'node:test';
import assert from 'node:assert/strict';
import { Game } from '../src/engine.js';

test('seeded games replay identically through mixed inputs', () => {
  const a = new Game(0);
  const b = new Game(0);
  const actions = ['left', 'rotate', 'down', 'hold', 'right', 'drop'];
  for (let i = 0; i < 60; i++) {
    assert.deepEqual(a.input(actions[i % actions.length]), b.input(actions[i % actions.length]));
    assert.deepEqual(a.snapshot(), b.snapshot());
  }
});

test('each complete seven-piece bag contains all seven types', () => {
  const game = new Game(42);
  const spawned = [];
  for (let i = 0; i < 28; i++) {
    spawned.push(game.snapshot().piece.type);
    game.input('drop');
    // Remove the stack to inspect the randomizer independently of top-out.
    game.board.forEach(row => row.fill(0));
    game.over = false;
  }
  for (let i = 0; i < spawned.length; i += 7) assert.equal(new Set(spawned.slice(i, i + 7)).size, 7);
});

test('movement and rotations remain inside walls and above the floor', () => {
  const game = new Game(9);
  for (let i = 0; i < 30; i++) game.input('left');
  for (let i = 0; i < 8; i++) {
    game.input('rotate');
    assert.ok(game.snapshot().piece.cells.every(([x, y]) => x >= 0 && x < 10 && y < 20));
  }
  for (let i = 0; i < 30; i++) game.input('right');
  assert.ok(game.snapshot().piece.cells.every(([x]) => x >= 0 && x < 10));
  const ghost = game.snapshot().ghost;
  game.input('drop');
  for (const [x, y] of ghost) assert.notEqual(game.board[y][x], 0);
});

test('hold is allowed once per lock and swaps held piece without consuming queue', () => {
  const game = new Game(7);
  const original = game.piece.type;
  game.input('hold');
  assert.equal(game.hold, original);
  const afterHold = game.snapshot();
  game.input('hold');
  assert.deepEqual(game.snapshot(), afterHold);
  game.input('drop');
  const queued = [...game.queue];
  const current = game.piece.type;
  game.input('hold');
  assert.equal(game.piece.type, original);
  assert.equal(game.hold, current);
  assert.deepEqual(game.queue, queued);
});

test('four-line clear scores at pre-clear level and sends four garbage lines', () => {
  const game = new Game(1);
  for (let y = 16; y < 20; y++) game.board[y] = Array(10).fill(8);
  for (let y = 16; y < 20; y++) game.board[y][4] = 0;
  game.piece = { type: 'I', x: 2, y: 16, r: 1 };
  game.lines = 9;
  assert.deepEqual(game.input('drop'), { lines: 4, attack: 4 });
  assert.equal(game.score, 800);
  assert.equal(game.lines, 13);
  assert.equal(game.level, 2);
  assert.ok(game.board.every(row => row.every(cell => cell === 0)));
});

test('garbage contains one aligned hole and overflowing the stack tops out', () => {
  const game = new Game(3);
  game.addGarbage(3);
  const rows = game.board.slice(-3);
  for (const row of rows) assert.equal(row.filter(cell => cell === 0).length, 1);
  assert.deepEqual(rows[0], rows[1]);
  assert.deepEqual(rows[1], rows[2]);
  assert.equal(game.over, false);
  game.board[0][0] = 1;
  game.addGarbage(1);
  assert.equal(game.over, true);
});

test('blocked spawn ends the game and over games ignore inputs', () => {
  const game = new Game(5);
  game.board[0].fill(8);
  game.board[1].fill(8);
  game._spawn('O');
  assert.equal(game.over, true);
  const state = game.snapshot();
  for (const action of ['left', 'rotate', 'drop', 'hold', 'down']) assert.deepEqual(game.input(action), { lines: 0, attack: 0 });
  assert.deepEqual(game.tick(), { lines: 0, attack: 0 });
  assert.deepEqual(game.cpuStep(), { lines: 0, attack: 0 });
  assert.deepEqual(game.snapshot(), state);
});

test('snapshots cannot mutate the live board or queue', () => {
  const game = new Game(2);
  const snapshot = game.snapshot();
  snapshot.board[0][0] = 9;
  snapshot.next[0] = 'INVALID';
  snapshot.piece.cells[0][0] = 99;
  assert.equal(game.board[0][0], 0);
  assert.notEqual(game.queue[0], 'INVALID');
  assert.ok(game.snapshot().piece.cells.every(([x]) => x < 10));
});

test('CPU makes legal placements and clears lines over a sustained game', () => {
  const game = new Game(123);
  let cleared = 0;
  for (let i = 0; i < 80 && !game.over; i++) {
    const event = game.cpuStep();
    cleared += event.lines;
    assert.equal(game.board.length, 20);
    assert.ok(game.board.every(row => row.length === 10 && row.every(cell => cell >= 0 && cell <= 8)));
  }
  assert.ok(cleared >= 10, `CPU only cleared ${cleared} lines`);
  assert.equal(game.over, false);
});
