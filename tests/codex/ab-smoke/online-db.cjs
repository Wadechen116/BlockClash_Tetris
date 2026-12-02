'use strict';

// Local smoke-test SQL fixture for the REAL compiled OnlineService. This is deliberately not
// PostgreSQL: it proves service/wire control flow, not SQL, locks, migrations or durability.
// No fixture state is persisted, and no HTTP seed/reset endpoint belongs to this module.
const assert = require('node:assert/strict');
const PLAYER_IDS = ['11111111-1111-4111-8111-111111111111', '22222222-2222-4222-8222-222222222222'];
const SKUS = ['item_haste', 'item_slow', 'item_obscure'];
const MAX_CALLS = 256;

function diagnostic(value) {
  if (typeof value === 'string') return value.length <= 256 ? value : { type: 'string', characters: value.length };
  if (value === null || typeof value === 'number' || typeof value === 'boolean') return value;
  if (value === undefined) return { type: 'undefined' };
  return { type: Array.isArray(value) ? 'array' : typeof value };
}

class OnlineDatabase {
  constructor() {
    this.matches = new Map();
    this.inventory = new Map();
    this.holdings = [];
    this.coins = new Map();
    this.ledger = [];
    this.mutations = [];
    this.calls = [];
    this.totalCalls = 0;
    this.collisions = new Set();
    this.busy = new Set();
    this.failLedger = false;
    this.annotation = '';
    this.tail = Promise.resolve();
    for (const id of PLAYER_IDS) {
      this.coins.set(id, 500);
      for (const sku of SKUS) this.inventory.set(`${id}:${sku}`, 100);
    }
  }

  async transaction(work) {
    const previous = this.tail;
    let unlock;
    this.tail = new Promise((resolve) => { unlock = resolve; });
    await previous;
    const saved = structuredClone({ matches: this.matches, inventory: this.inventory, holdings: this.holdings,
      coins: this.coins, ledger: this.ledger, mutations: this.mutations });
    this.annotation = '';
    try { return await work(this); }
    catch (error) { Object.assign(this, saved); throw error; }
    finally { this.annotation = ''; unlock(); }
  }

  mutate(player, sku, delta) {
    const key = `${player}:${sku}`;
    const next = (this.inventory.get(key) ?? 0) + delta;
    assert.ok(Number.isInteger(next) && next >= 0 && next <= 1000000, 'fixture inventory bounds');
    this.inventory.set(key, next);
    this.mutations.push({ reason: this.annotation, player, sku, delta });
  }

  async query(sql, values = []) {
    assert.equal(typeof sql, 'string');
    assert.ok(Array.isArray(values));
    this.totalCalls++;
    this.calls.push({ sql: sql.length > 2048 ? `${sql.slice(0, 2048)} [truncated]` : sql,
      values: values.slice(0, 16).map(diagnostic) });
    if (this.calls.length > MAX_CALLS) this.calls.splice(0, this.calls.length - MAX_CALLS);
    const id = String(values[0]);
    let rows = [];
    let rowCount;
    if (sql.startsWith('SELECT pg_advisory_xact_lock(')) {
      // transaction() serializes fixture work; this does not model PostgreSQL advisory locks.
    } else if (sql.startsWith('SELECT pg_try_advisory_xact_lock(')) {
      rows = [{ acquired: !this.busy.has(id.slice(6)) }];
    } else if (sql.startsWith('SELECT * FROM online_matches')) {
      const row = this.matches.get(id); if (row) rows = [row];
    } else if (sql.startsWith('SELECT 1 FROM match_settlements')) {
      assert.match(sql, /lower\(match_id\)/);
      assert.match(sql, /lower\(context->>'matchId'\)/);
      if (this.collisions.has(id)) rows = [{ collision: true }];
    } else if (sql.startsWith('SELECT id FROM accounts')) {
      if (this.coins.has(id)) rows = [{ id }];
    } else if (sql.startsWith('SELECT kind,stackable,active FROM catalog')) {
      if (SKUS.includes(id)) rows = [{ kind: 'item', stackable: true, active: true }];
    } else if (sql.startsWith('INSERT INTO online_matches(')) {
      assert.ok(!this.matches.has(id), 'fixture duplicate match identity');
      const row = { match_id: id, worker_id: values[1], rules_version: values[2], request: JSON.parse(String(values[3])),
        state: 'reserved', expires_at: new Date(Date.now() + 1800000), reserve_response: {},
        terminal_request: null, terminal_response: null, finalized_at: null };
      this.matches.set(id, row); rows = [row];
    } else if (sql.startsWith('INSERT INTO online_match_players(')) {
      const match = this.matches.get(id);
      assert.ok(match);
      const player = match.request.players[Number(values[3])];
      assert.ok(player && player.playerId === values[1] && player.team === values[2], 'fixture participant identity');
      rowCount = 1;
    } else if (sql.startsWith('SELECT set_config(')) {
      this.annotation = JSON.parse(String(values[0])).reason;
    } else if (sql.startsWith('UPDATE inventory SET qty=qty-$3')) {
      const amount = Number(values[2]);
      assert.ok(Number.isInteger(amount) && amount > 0);
      if ((this.inventory.get(`${id}:${values[1]}`) ?? 0) >= amount) {
        this.mutate(id, String(values[1]), -amount);
        rows = [{ qty: this.inventory.get(`${id}:${values[1]}`) }];
      }
    } else if (sql.startsWith('INSERT INTO online_reservations(')) {
      assert.ok(!this.holdings.some((row) => row.match_id === id && row.player_id === values[1] && row.slot === values[2]), 'fixture duplicate holding');
      this.holdings.push({ match_id: id, player_id: values[1], slot: values[2], sku: values[3], uses: values[4], consumed: null, finalized_at: null });
      rowCount = 1;
    } else if (sql.startsWith('UPDATE online_matches SET reserve_response=')) {
      assert.ok(this.matches.has(id));
      this.matches.get(id).reserve_response = JSON.parse(String(values[1])); rowCount = 1;
    } else if (sql.startsWith('SELECT expires_at<=clock_timestamp()')) {
      const match = this.matches.get(id);
      if (match) rows = [{ expired: match.expires_at.getTime() <= Date.now() }];
    } else if (sql.startsWith('SELECT player_id,slot,sku,uses FROM online_reservations')) {
      rows = this.holdings.filter((row) => row.match_id === id && !row.finalized_at)
        .sort((a, b) => a.player_id.localeCompare(b.player_id) || a.slot - b.slot);
    } else if (sql.startsWith('INSERT INTO inventory(')) {
      assert.ok(this.coins.has(id) && SKUS.includes(String(values[1])));
      this.mutate(id, String(values[1]), Number(values[2])); rowCount = 1;
    } else if (sql.startsWith('UPDATE online_reservations SET consumed=')) {
      const row = this.holdings.find((row) => row.match_id === id && row.player_id === values[1] && row.slot === values[2]);
      assert.ok(row && !row.finalized_at, 'fixture holding must be unfinished');
      const consumed = Number(values[3]); assert.ok(Number.isInteger(consumed) && consumed >= 0 && consumed <= row.uses);
      Object.assign(row, { consumed, finalized_at: new Date() }); rowCount = 1;
    } else if (sql.startsWith('UPDATE accounts SET coins=coins+$2')) {
      const reward = Number(values[1]), current = this.coins.get(id);
      assert.ok(Number.isInteger(reward) && reward >= 0);
      if (current !== undefined && current <= 1000000000 - reward) {
        this.coins.set(id, current + reward); rows = [{ coins: current + reward }];
      }
    } else if (sql.startsWith('INSERT INTO ledger(')) {
      if (this.failLedger) throw new Error('Injected fixture journal failure');
      assert.ok(!this.ledger.some((row) => row[0] === values[0] && row[1] === values[1] && row[4] === values[4] && row[5] === values[5]), 'fixture duplicate reward journal');
      this.ledger.push(structuredClone(values)); rowCount = 1;
    } else if (sql.startsWith('UPDATE online_matches SET state=')) {
      const match = this.matches.get(id); assert.ok(match && match.state === 'reserved');
      Object.assign(match, { state: values[1], terminal_request: JSON.parse(String(values[2])),
        terminal_response: JSON.parse(String(values[3])), finalized_at: new Date() }); rowCount = 1;
    } else if (sql.startsWith('SELECT match_id,expires_at::text AS expiry_cursor')) {
      assert.match(sql, /clock_timestamp\(\)/);
      rows = [...this.matches.values()].filter((row) => row.state === 'reserved' && row.expires_at.getTime() <= Date.now()
        && (!values[0] || row.expires_at.toISOString() > String(values[0])
          || (row.expires_at.toISOString() === values[0] && row.match_id > String(values[1]))))
        .sort((a, b) => a.expires_at - b.expires_at || a.match_id.localeCompare(b.match_id)).slice(0, 50)
        .map((row) => ({ match_id: row.match_id, expiry_cursor: row.expires_at.toISOString() }));
    } else {
      // Never turn an unmodeled production query into a false integration success.
      throw new Error('Online SQL fixture received an unsupported query.');
    }
    return { rows: structuredClone(rows), rowCount: rowCount ?? rows.length };
  }

  snapshot() {
    return structuredClone({ fixture: 'in-memory-online-sql; not PostgreSQL evidence',
      players: PLAYER_IDS.map((playerId) => ({ playerId, coins: this.coins.get(playerId),
        inventory: SKUS.map((sku) => ({ sku, qty: this.inventory.get(`${playerId}:${sku}`) ?? 0 })) })),
      matches: [...this.matches.values()].map((row) => ({ matchId: row.match_id, workerId: row.worker_id,
        state: row.state, expiresAt: Math.floor(row.expires_at.getTime() / 1000),
        players: row.request.players, terminal: row.terminal_response })) });
  }
}

module.exports = { OnlineDatabase };
