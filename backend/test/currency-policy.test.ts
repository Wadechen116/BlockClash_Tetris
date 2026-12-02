import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { AuthService } from '../src/auth.service';
import { EconomyService } from '../src/economy.service';
import { P2pService } from '../src/p2p/p2p.service';
import type { Database, SqlConnection } from '../src/database';
import { CURRENCY_POLICY, walletPolicy } from '../src/currency-policy';

type Account = { id: string; name: string; coins: number; gems: number; mmr: number; theme: string; skin: string };
type Order = { sku: string; qty: number; response: unknown };

/** A sequential SQL-protocol fake for the REAL services. It captures parameterized debits and
 * committed writes and supports rollback. It is not PostgreSQL, a lock simulator or SQL proof;
 * real SQL/concurrency coverage remains in the TEST_DATABASE_URL integration suite. */
class WalletDatabase {
  accounts = new Map<string, Account>();
  inventory = new Map<string, number>();
  orders = new Map<string, Order>();
  ledger: unknown[][] = [];
  settlements = new Map<string, { request: unknown; response: unknown }>();
  calls: { sql: string; values: unknown[] }[] = [];
  readonly catalogItem = { sku: 'item_haste', name: '疾速核心', kind: 'item', price: 35,
    currency: 'coins', stackable: true, description: '測試規則道具', active: true, version: 1 };
  p2pMatch?: Record<string, any>;
  p2pPlayers: { player_id: string; slot: number }[] = [];

  database(): Database { return this as unknown as Database; }
  async transaction<T>(work: (sql: SqlConnection) => Promise<T>): Promise<T> {
    const saved = structuredClone({ accounts: this.accounts, inventory: this.inventory, orders: this.orders,
      ledger: this.ledger, settlements: this.settlements, p2pMatch: this.p2pMatch });
    try { return await work(this as unknown as SqlConnection); }
    catch (error) { Object.assign(this, saved); throw error; }
  }
  async query(sql: string, values: unknown[] = []) {
    this.calls.push({ sql, values: structuredClone(values) });
    const id = String(values[0]);
    let rows: any[] = [];
    if (sql.startsWith('INSERT INTO accounts')) {
      assert.match(sql, /VALUES\(\$1,\$2,\$3\)$/);
      assert.equal(values.length, 3, 'initial grant must come from the parameterized policy');
      this.accounts.set(id, { id, name: String(values[1]), coins: Number(values[2]), gems: 0, mmr: 1000, theme: 'neon', skin: 'default' });
    } else if (sql.startsWith('INSERT INTO inventory')) {
      const key = `${id}:${values[1]}`;
      const qty = values.length > 2 ? Number(values[2]) : 1;
      this.inventory.set(key, (this.inventory.get(key) ?? 0) + qty);
    } else if (sql.startsWith('INSERT INTO ledger')) {
      this.ledger.push(structuredClone(values));
    } else if (sql.startsWith('INSERT INTO sessions') || sql.startsWith('SELECT set_config(')
      || sql.startsWith('SELECT pg_advisory_xact_lock(')) {
      // Authentication persistence and transaction-local annotation are outside this fake's scope.
    } else if (sql.startsWith('SELECT a.id,a.name,a.coins')) {
      const account = this.accounts.get(id);
      if (account) rows = [{ ...account, inventory: [...this.inventory].filter(([key, qty]) => key.startsWith(`${id}:`) && qty > 0)
        .map(([key, qty]) => ({ sku: key.slice(id.length + 1), qty })) }];
    } else if (sql.startsWith('SELECT id FROM accounts')) {
      if (this.accounts.has(id)) rows = [{ id }];
    } else if (sql.startsWith('SELECT sku,qty,response FROM purchases')) {
      const order = this.orders.get(`${id}:${values[1]}`); if (order) rows = [structuredClone(order)];
    } else if (sql.startsWith('SELECT * FROM catalog')) {
      if (id === this.catalogItem.sku) rows = [{ ...this.catalogItem }];
    } else if (sql.startsWith('SELECT sku,name,kind,price')) {
      rows = [{ ...this.catalogItem }];
    } else if (sql.startsWith('SELECT qty FROM inventory')) {
      const qty = this.inventory.get(`${id}:${values[1]}`); if (qty !== undefined) rows = [{ qty }];
    } else if (sql.startsWith('SELECT COALESCE(sum(uses),0)')) {
      rows = [{ qty: 0 }];
    } else if (sql.startsWith('UPDATE accounts SET coins=coins-$2')) {
      const account = this.accounts.get(id), cost = Number(values[1]);
      if (account && account.coins >= cost) { account.coins -= cost; rows = [{ balance: account.coins }]; }
    } else if (sql.startsWith('UPDATE accounts SET coins=coins+$2')) {
      const account = this.accounts.get(id); assert.ok(account);
      account.coins += Number(values[1]); rows = [{ coins: account.coins }];
    } else if (sql.startsWith('INSERT INTO purchases')) {
      this.orders.set(`${id}:${values[1]}`, { sku: String(values[2]), qty: Number(values[3]), response: JSON.parse(String(values[7])) });
    } else if (sql.startsWith('SELECT j.*')) {
      // Existing currency-policy fixtures do not participate in leased verification.
      rows = [];
    } else if (sql.startsWith('SELECT match_id FROM online_matches WHERE')) {
      // This currency-policy fixture has no reserved online matches.
      rows = [];
    } else if (sql.startsWith('SELECT match_id FROM p2p_matches WHERE')) {
      if (this.p2pMatch?.match_id === id) rows = [{ match_id: id }];
    } else if (sql.startsWith('SELECT request,response FROM match_settlements')) {
      const result = this.settlements.get(id); if (result) rows = [structuredClone(result)];
    } else if (sql.startsWith('SELECT 1 FROM match_settlements')) {
      if (this.settlements.has(id)) rows = [{ exists: true }];
    } else if (sql.startsWith('INSERT INTO match_settlements')) {
      this.settlements.set(id, { request: JSON.parse(String(values[1])), response: JSON.parse(String(values[2])) });
    } else if (sql.startsWith('SELECT * FROM p2p_matches')) {
      if (this.p2pMatch?.match_id === id) rows = [this.p2pMatch];
    } else if (sql.startsWith('SELECT player_id,slot,session_pub_key FROM p2p_match_players')) {
      rows = this.p2pPlayers;
    } else if (sql.startsWith('SELECT t.player_id,p.slot,t.signed_ticket')) {
      rows = this.p2pPlayers.map((player) => ({ ...player, signed_ticket: { playerId: player.player_id, items: [] } }));
    } else if (sql.startsWith('SELECT * FROM p2p_reservations')) {
      rows = [];
    } else if (sql.startsWith("UPDATE p2p_matches SET state='settled'")) {
      Object.assign(this.p2pMatch!, { state: 'settled', terminal_request: JSON.parse(String(values[1])), terminal_response: JSON.parse(String(values[2])) });
    } else {
      throw new Error(`SQL fake does not model this operation: ${sql}`);
    }
    return { rows, rowCount: rows.length };
  }
}
function services() {
  const database = new WalletDatabase();
  const economy = new EconomyService(database.database());
  return { database, economy, auth: new AuthService(database.database(), economy) };
}

test('virtual wallet policy is immutable and each API response has a detached nested clone', () => {
  const expected = { currency: 'coins', displayName: '遊戲幣', initialGrant: 500,
    matchRewards: { win: 25, other: 10 }, realMoneyEnabled: false, offlineRewards: false };
  assert.deepEqual(walletPolicy(), expected);
  assert.equal(Object.isFrozen(CURRENCY_POLICY), true);
  assert.equal(Object.isFrozen(CURRENCY_POLICY.matchRewards), true);
  const changed = walletPolicy(); changed.initialGrant = 999; changed.matchRewards.win = 999; changed.realMoneyEnabled = true;
  assert.deepEqual(walletPolicy(), expected);
  assert.notStrictEqual(walletPolicy().matchRewards, walletPolicy().matchRewards);
});

test('actual guest creation journals the same server policy grant exposed by the catalog', async () => {
  const { database, economy, auth } = services();
  const guest = await auth.createGuest('遊戲幣玩家');
  assert.equal(guest.profile.coins, CURRENCY_POLICY.initialGrant);
  const grant = database.calls.find((call) => call.sql.startsWith('INSERT INTO ledger'))!;
  assert.match(grant.sql, /\$2,\$2,'guest_grant'/);
  assert.deepEqual(grant.values, [guest.playerId, CURRENCY_POLICY.initialGrant]);
  const catalog = await economy.catalog();
  assert.deepEqual(catalog.walletPolicy, walletPolicy());
  assert.ok(catalog.items.length > 0);
  assert.equal(catalog.rules.rulesVersion, 'bc-rules-1');
  catalog.walletPolicy.matchRewards.other = 999;
  assert.equal((await economy.catalog()).walletPolicy.matchRewards.other, CURRENCY_POLICY.matchRewards.other);
});

test('actual purchase flow debits authoritative coin price and replays a purchase without another debit', async () => {
  const { database, economy, auth } = services();
  const guest = await auth.createGuest('購買玩家');
  const request = { sku: 'item_haste', qty: 2, purchaseId: 'virtual-coins-buy-0001' };
  const first = await economy.purchase(guest.playerId, request);
  assert.equal(first.profile.coins, CURRENCY_POLICY.initialGrant - 70);
  assert.equal(first.profile.gems, 0);
  assert.equal(first.profile.inventory.find((row) => row.sku === request.sku)!.qty, 2);
  const debit = database.calls.find((call) => call.sql.startsWith('UPDATE accounts SET coins=coins-$2'))!;
  assert.deepEqual(debit.values, [guest.playerId, 70]);
  assert.deepEqual(await economy.purchase(guest.playerId, request), first);
  assert.equal(database.calls.filter((call) => call.sql.startsWith('UPDATE accounts SET coins=coins-$2')).length, 1);
  assert.equal(database.orders.size, 1);
  assert.equal(database.ledger.length, 2); // initial grant + one purchase
});

test('insufficient virtual coins produce no inventory/order/ledger mutation', async () => {
  const { database, economy, auth } = services();
  const guest = await auth.createGuest('餘額不足玩家');
  const before = structuredClone({ inventory: database.inventory, orders: database.orders, ledger: database.ledger });
  const at = database.calls.length;
  await assert.rejects(economy.purchase(guest.playerId, { sku: 'item_haste', qty: 99, purchaseId: 'virtual-coins-poor-0001' }),
    (error: any) => error.code === 'insufficient_funds');
  assert.deepEqual({ inventory: database.inventory, orders: database.orders, ledger: database.ledger }, before);
  assert.equal((await economy.profile(guest.playerId)).coins, CURRENCY_POLICY.initialGrant);
  assert.equal(database.calls.slice(at).some((call) => /^INSERT INTO (inventory|purchases|ledger)/.test(call.sql)), false);
});

test('actual authoritative settlement uses the published win/other amounts and never credits replay twice', async () => {
  const { database, economy, auth } = services();
  const one = await auth.createGuest('勝方玩家'), two = await auth.createGuest('另一玩家');
  const request = [{ playerId: one.playerId, won: true }, { playerId: two.playerId, won: false }];
  const result = await economy.settleMatch('policy-online-match-0001', request);
  assert.equal(result.results.find((row) => row.playerId === one.playerId)!.coins, CURRENCY_POLICY.matchRewards.win);
  assert.equal(result.results.find((row) => row.playerId === two.playerId)!.coins, CURRENCY_POLICY.matchRewards.other);
  assert.deepEqual(await economy.settleMatch('policy-online-match-0001', [...request].reverse()), result);
  assert.equal((await economy.profile(one.playerId)).coins, CURRENCY_POLICY.initialGrant + CURRENCY_POLICY.matchRewards.win);
  assert.equal((await economy.profile(two.playerId)).coins, CURRENCY_POLICY.initialGrant + CURRENCY_POLICY.matchRewards.other);
  assert.equal(database.calls.filter((call) => call.sql.startsWith('UPDATE accounts SET coins=coins+$2')).length, 2);
});

test('actual verified P2P settlement shares online reward amounts and credits each match only once', async () => {
  const { database, economy, auth } = services();
  const one = await auth.createGuest('P2P勝方'), two = await auth.createGuest('P2P另一方');
  const matchId = `policy-p2p-${randomUUID()}`, summaryHash = 'a'.repeat(64), inputLogHash = 'b'.repeat(64);
  // A provider fixture at the already-verified stage; this does not certify replay/signature validation.
  database.p2pPlayers = [{ player_id: one.playerId, slot: 0 }, { player_id: two.playerId, slot: 1 }];
  database.p2pMatch = { match_id: matchId, state: 'pending_verification', expires_at: new Date(Date.now() + 60000),
    start_deadline: null, summary: { winnerId: one.playerId, finalFrame: 1 }, summary_hash: summaryHash,
    input_log_hash: inputLogHash, input_log: [[0, 0, 0]] };
  const p2p = new P2pService(database.database(), economy);
  const request = { matchId, summaryHash, inputLogHash, winnerId: one.playerId, consumed: [] };
  const response = await p2p.verified(request) as { results: { playerId: string; coins: number }[] };
  assert.equal(response.results.find((row) => row.playerId === one.playerId)!.coins, CURRENCY_POLICY.matchRewards.win);
  assert.equal(response.results.find((row) => row.playerId === two.playerId)!.coins, CURRENCY_POLICY.matchRewards.other);
  assert.deepEqual(await p2p.verified(request), response);
  assert.equal((await economy.profile(one.playerId)).coins, CURRENCY_POLICY.initialGrant + CURRENCY_POLICY.matchRewards.win);
  assert.equal(database.calls.filter((call) => call.sql.startsWith('UPDATE accounts SET coins=coins+$2')).length, 2);
});
