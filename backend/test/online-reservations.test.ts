import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import type { Database, SqlConnection } from '../src/database';
import { OnlineService } from '../src/online/online.service';
import { commitInput, consumption, releaseInput, reserveInput } from '../src/online/contracts';
import { CURRENCY_POLICY } from '../src/currency-policy';

function request() {
  return { matchId: randomUUID(), workerId: randomUUID(), rulesVersion: 'bc-rules-1', players: [
    { playerId: randomUUID(), team: 0, items: [{ slot: 0, sku: 'item_slow', uses: 2 }] },
    { playerId: randomUUID(), team: 1, items: [{ slot: 0, sku: 'item_haste', uses: 1 }] },
  ] };
}
function verdict(reserve: ReturnType<typeof request>) {
  return { matchId: reserve.matchId, results: reserve.players.map((row) => ({ playerId: row.playerId, won: row.team === 0 })),
    uses: [{ useId: randomUUID(), playerId: reserve.players[0]!.playerId, slot: 0, frame: 0, targetId: reserve.players[0]!.playerId }] };
}

/** A sequential transactional SQL double for real service control flow, not PostgreSQL lock,
 * FK, trigger or isolation evidence. It rejects unmodeled SQL and discards writes on failure. */
class FakeDatabase {
  matches = new Map<string, any>();
  inventory = new Map<string, number>();
  holdings: any[] = [];
  coins = new Map<string, number>();
  ledger: unknown[][] = [];
  mutations: { reason: string; player: string; sku: string; delta: number }[] = [];
  collisions = new Set<string>();
  busy = new Set<string>();
  failLedger = false;
  calls: { sql: string; values: unknown[] }[] = [];
  private annotation = '';
  private tail = Promise.resolve();
  seed(input: ReturnType<typeof request>) {
    for (const player of input.players) {
      this.coins.set(player.playerId, 500);
      for (const item of player.items) this.inventory.set(`${player.playerId}:${item.sku}`, 5);
    }
  }
  service() { return new OnlineService(this as unknown as Database); }
  async transaction<T>(work: (sql: SqlConnection) => Promise<T>): Promise<T> {
    const before = this.tail; let release!: () => void;
    this.tail = new Promise<void>((resolve) => { release = resolve; }); await before;
    const saved = structuredClone({ matches: this.matches, inventory: this.inventory, holdings: this.holdings,
      coins: this.coins, ledger: this.ledger, mutations: this.mutations });
    this.annotation = '';
    try { return await work(this as unknown as SqlConnection); }
    catch (error) { Object.assign(this, saved); throw error; }
    finally { this.annotation = ''; release(); }
  }
  private mutate(player: string, sku: string, delta: number) {
    const key = `${player}:${sku}`; this.inventory.set(key, (this.inventory.get(key) ?? 0) + delta);
    this.mutations.push({ reason: this.annotation, player, sku, delta });
  }
  async query(sql: string, values: unknown[] = []) {
    this.calls.push({ sql, values: structuredClone(values) });
    let rows: any[] = []; const id = String(values[0]);
    if (sql.startsWith('SELECT pg_advisory_xact_lock(')) { /* fake serialized transaction */ }
    else if (sql.startsWith('SELECT pg_try_advisory_xact_lock(')) rows = [{ acquired: !this.busy.has(id.slice(6)) }];
    else if (sql.startsWith('SELECT * FROM online_matches')) { const row = this.matches.get(id); if (row) rows = [row]; }
    else if (sql.startsWith('SELECT 1 FROM match_settlements')) {
      assert.match(sql, /lower\(match_id\)/); assert.match(sql, /lower\(context->>'matchId'\)/);
      if (this.collisions.has(id)) rows = [{ collision: true }];
    } else if (sql.startsWith('SELECT id FROM accounts')) { if (this.coins.has(id)) rows = [{ id }]; }
    else if (sql.startsWith('SELECT kind,stackable,active FROM catalog')) rows = [{ kind: 'item', stackable: true, active: true }];
    else if (sql.startsWith('INSERT INTO online_matches(')) {
      const row = { match_id: id, worker_id: values[1], rules_version: values[2], request: JSON.parse(String(values[3])),
        state: 'reserved', expires_at: new Date(Date.now() + 1800000), terminal_request: null, terminal_response: null };
      this.matches.set(id, row); rows = [row];
    } else if (sql.startsWith('INSERT INTO online_match_players(')) { /* participant JSON is immutable in matches */ }
    else if (sql.startsWith('SELECT set_config(')) this.annotation = JSON.parse(String(values[0])).reason;
    else if (sql.startsWith('UPDATE inventory SET qty=qty-$3')) {
      if ((this.inventory.get(`${id}:${values[1]}`) ?? 0) >= Number(values[2])) {
        this.mutate(id, String(values[1]), -Number(values[2])); rows = [{ qty: this.inventory.get(`${id}:${values[1]}`) }];
      }
    } else if (sql.startsWith('INSERT INTO online_reservations(')) {
      this.holdings.push({ match_id: id, player_id: values[1], slot: values[2], sku: values[3], uses: values[4], consumed: null, finalized_at: null });
    } else if (sql.startsWith('UPDATE online_matches SET reserve_response=')) this.matches.get(id).reserve_response = JSON.parse(String(values[1]));
    else if (sql.startsWith('SELECT expires_at<=clock_timestamp()')) rows = [{ expired: this.matches.get(id).expires_at.getTime() <= Date.now() }];
    else if (sql.startsWith('SELECT player_id,slot,sku,uses FROM online_reservations')) rows = this.holdings.filter((row) => row.match_id === id && !row.finalized_at);
    else if (sql.startsWith('INSERT INTO inventory(')) this.mutate(id, String(values[1]), Number(values[2]));
    else if (sql.startsWith('UPDATE online_reservations SET consumed=')) {
      const row = this.holdings.find((row) => row.match_id === id && row.player_id === values[1] && row.slot === values[2]);
      Object.assign(row, { consumed: values[3], finalized_at: new Date() });
    } else if (sql.startsWith('UPDATE accounts SET coins=coins+$2')) {
      this.coins.set(id, this.coins.get(id)! + Number(values[1])); rows = [{ coins: this.coins.get(id) }];
    } else if (sql.startsWith('INSERT INTO ledger(')) {
      if (this.failLedger) throw new Error('Injected journal failure'); this.ledger.push(structuredClone(values));
    } else if (sql.startsWith('UPDATE online_matches SET state=')) {
      Object.assign(this.matches.get(id), { state: values[1], terminal_request: JSON.parse(String(values[2])), terminal_response: JSON.parse(String(values[3])) });
    } else if (sql.startsWith('SELECT match_id,expires_at::text AS expiry_cursor')) {
      assert.match(sql, /clock_timestamp\(\)/);
      rows = [...this.matches.values()].filter((row) => row.state === 'reserved' && row.expires_at.getTime() <= Date.now()
        && (!values[0] || row.expires_at.toISOString() > String(values[0]) || (row.expires_at.toISOString() === values[0] && row.match_id > String(values[1]))))
        .sort((a, b) => a.expires_at - b.expires_at || a.match_id.localeCompare(b.match_id)).slice(0, 50)
        .map((row) => ({ match_id: row.match_id, expiry_cursor: row.expires_at.toISOString() }));
    } else throw new Error(`Unmodeled SQL: ${sql}`);
    return { rows: structuredClone(rows), rowCount: rows.length };
  }
}

test('reserve and commit normalize UUIDs/slots and reject team, event, target and allowance violations', () => {
  const input = request();
  assert.equal(reserveInput({ ...input, matchId: input.matchId.toUpperCase() }).matchId, input.matchId);
  assert.throws(() => reserveInput({ ...input, players: [input.players[0], input.players[0]] }));
  assert.throws(() => reserveInput({ ...input, players: input.players.map((row) => ({ ...row, team: 0 })) }));
  assert.throws(() => reserveInput({ ...input, players: [{ ...input.players[0], items: [{ slot: 8, sku: 'item_slow', uses: 1 }] }, input.players[1]] }));
  const result = verdict(input);
  assert.equal(consumption(commitInput(result), reserveInput(input)).get(`${input.players[0]!.playerId}:0`), 1);
  assert.throws(() => consumption(commitInput({ ...result, uses: [{ ...result.uses[0], targetId: input.players[1]!.playerId }] }), reserveInput(input)));
  assert.throws(() => commitInput({ ...result, uses: [result.uses[0], result.uses[0]] }));
  assert.throws(() => commitInput({ ...result, uses: [{ ...result.uses[0], frame: 54001 }] }));
  assert.throws(() => consumption(commitInput({ ...result, results: result.results.map((row) => ({ ...row, won: true })) }), reserveInput(input)));
  assert.throws(() => consumption(commitInput({ ...result, results: [...result.results].reverse() }), reserveInput(input)));
  assert.throws(() => releaseInput({ matchId: input.matchId, reason: 'anything' }));
  const many = Array.from({ length: 7920 }, () => ({ ...result.uses[0], useId: randomUUID() }));
  assert.equal(commitInput({ ...result, uses: many }).uses.length, 7920);
  assert.throws(() => commitInput({ ...result, uses: [...many, { ...many[0], useId: randomUUID() }] }));
});

test('atomic reserve holds all participants, exact replay never re-debits, conflicts/collisions reject', async () => {
  const db = new FakeDatabase(), service = db.service(), input = request(); db.seed(input);
  const result = await service.reserve(input);
  assert.equal(db.holdings.length, 2); assert.equal(db.mutations.length, 2);
  assert.deepEqual(await service.reserve(input), result); assert.equal(db.mutations.length, 2);
  await assert.rejects(service.reserve({ ...input, workerId: randomUUID() }), (error: any) => error.code === 'idempotency_conflict');
  const collision = request(); db.seed(collision); db.collisions.add(collision.matchId);
  await assert.rejects(service.reserve(collision), (error: any) => error.code === 'idempotency_conflict');
  const insufficient = request(); db.seed(insufficient); db.inventory.set(`${insufficient.players[1]!.playerId}:item_haste`, 0);
  const before = structuredClone({ inventory: db.inventory, holdings: db.holdings, mutations: db.mutations });
  await assert.rejects(service.reserve(insufficient), (error: any) => error.code === 'inventory_insufficient');
  assert.equal(db.matches.has(insufficient.matchId), false);
  assert.deepEqual({ inventory: db.inventory, holdings: db.holdings, mutations: db.mutations }, before);
});

test('commit counts uses, refunds unused allowances, grants policy rewards and replays after expiry', async () => {
  const db = new FakeDatabase(), service = db.service(), input = request(); db.seed(input);
  const originalReserve = await service.reserve(input), result = verdict(input), response = await service.commit(result);
  assert.equal(response.state, 'settled');
  assert.equal(db.inventory.get(`${input.players[0]!.playerId}:item_slow`), 4);
  assert.equal(db.inventory.get(`${input.players[1]!.playerId}:item_haste`), 5);
  assert.equal(db.coins.get(input.players[0]!.playerId), 500 + CURRENCY_POLICY.matchRewards.win);
  assert.equal(db.coins.get(input.players[1]!.playerId), 500 + CURRENCY_POLICY.matchRewards.other);
  const before = structuredClone({ mutations: db.mutations, coins: db.coins, ledger: db.ledger });
  db.matches.get(input.matchId).expires_at = new Date(0);
  assert.deepEqual(await service.commit(result), response);
  assert.deepEqual(await service.reserve(input), originalReserve);
  assert.deepEqual({ mutations: db.mutations, coins: db.coins, ledger: db.ledger }, before);
  await assert.rejects(service.commit({ ...result, uses: [] }), (error: any) => error.code === 'idempotency_conflict');
  await assert.rejects(service.release({ matchId: input.matchId, reason: 'shutdown' }), (error: any) => error.code === 'reservation_closed');
});

test('expired commit commits refunds before returning 409, never rewards, and GET/release agree', async () => {
  const db = new FakeDatabase(), service = db.service(), input = request(); db.seed(input); await service.reserve(input);
  db.matches.get(input.matchId).expires_at = new Date(0);
  await assert.rejects(service.commit(verdict(input)), (error: any) => error.code === 'reservation_expired');
  assert.equal(db.matches.get(input.matchId).state, 'expired');
  assert.equal(db.ledger.length, 0); assert.equal(db.holdings.every((row) => row.finalized_at && row.consumed === 0), true);
  assert.equal(db.inventory.get(`${input.players[0]!.playerId}:item_slow`), 5);
  const response = await service.release({ matchId: input.matchId, reason: 'aborted' });
  assert.deepEqual(response, { matchId: input.matchId, state: 'expired', reason: 'deadline' });
  assert.deepEqual((await service.reservation(input.matchId)).terminal, response);
});

test('release is immutable/idempotent and journal failure rolls back refund, holdings, reward and terminal', async () => {
  const db = new FakeDatabase(), service = db.service(), input = request(); db.seed(input); await service.reserve(input);
  const before = structuredClone({ inventory: db.inventory, holdings: db.holdings, coins: db.coins, mutations: db.mutations });
  db.failLedger = true; await assert.rejects(service.commit(verdict(input)));
  assert.deepEqual({ inventory: db.inventory, holdings: db.holdings, coins: db.coins, mutations: db.mutations }, before);
  assert.equal(db.matches.get(input.matchId).state, 'reserved');
  db.failLedger = false;
  const release = { matchId: input.matchId, reason: 'worker_restart' }, response = await service.release(release);
  const mutations = db.mutations.length;
  assert.deepEqual(await service.release(release), response); assert.equal(db.mutations.length, mutations);
  await assert.rejects(service.release({ ...release, reason: 'shutdown' }), (error: any) => error.code === 'idempotency_conflict');
  assert.equal(db.ledger.length, 0);
});

test('expiry sweep skips a busy match, refunds another and retries the unfinished row later', async () => {
  const db = new FakeDatabase(), service = db.service(), one = request(), two = request(); db.seed(one); db.seed(two);
  await service.reserve(one); await service.reserve(two);
  for (const row of db.matches.values()) row.expires_at = new Date(0);
  db.busy.add(one.matchId);
  assert.deepEqual(await service.sweepExpired(), { expired: 1 });
  assert.equal(db.matches.get(one.matchId).state, 'reserved');
  db.busy.clear(); assert.deepEqual(await service.sweepExpired(), { expired: 1 });
  assert.equal(db.ledger.length, 0);
});
