'use strict';

// Synthetic SQL-protocol model for the loopback-only A/B wire fixture. This is NOT
// PostgreSQL, durable money, distributed-lock evidence or a legal replay artifact.
const { generateKeyPairSync, sign } = require('node:crypto');
const { signTicket } = require('../../../backend/dist/p2p/crypto');
const { parseInputLog, parseSummary, summaryHash, resultSigningBytes } = require('../../../backend/dist/p2p/transcript');

const PLAYERS = Object.freeze(['11111111-1111-4111-8111-111111111111', '22222222-2222-4222-8222-222222222222']);
const MATCH_ID = 'p2p-wire-smoke-0001';
const MAX_CALLS = 256;
const MAX_RECORDS = 4096;
const result = (rows = [], command = 'SELECT') => ({ rows: structuredClone(rows), rowCount: rows.length, command });
const written = (count = 1, rows = [], command = 'UPDATE') => ({ rows: structuredClone(rows), rowCount: count, command });
const inventoryKey = (player, sku) => `${player}:${sku}`;
function modelError(message) { return new Error(`Synthetic lease fixture: ${message}`); }
function compareKey(a, b) { return a < b ? -1 : a > b ? 1 : 0; }

function syntheticMatch(matchId, remainingMs) {
  const now = Date.now();
  const issuedAt = Math.floor(now / 1000);
  const issuer = generateKeyPairSync('ed25519');
  const sessionKeys = [generateKeyPairSync('ed25519'), generateKeyPairSync('ed25519')];
  const raw = (key) => key.export({ format: 'der', type: 'spki' }).subarray(-32).toString('base64url');
  const kid = 'ab-wire-fixture-only';
  const registration = { matchId, p2pCode: 'ABWIRE01', seed: '123', rulesVersion: 'bc-rules-1',
    players: PLAYERS.map((playerId, index) => ({ playerId, sessionPubKey: raw(sessionKeys[index].publicKey) })) };
  const tickets = PLAYERS.map((playerId, slot) => ({ player_id: playerId, slot,
    signed_ticket: signTicket({ v: 1, kid, ticketId: `ab-fixture-ticket-${slot}`, matchId, seed: '123',
      playerId, peerPlayerId: PLAYERS[1 - slot], items: slot === 0 ? [{ slot: 0, sku: 'item_haste', uses: 1 }] : [],
      rulesVersion: 'bc-rules-1', sessionPubKey: registration.players[slot].sessionPubKey,
      issuedAt, expiresAt: issuedAt + Math.min(900, Math.max(1, Math.floor(remainingMs / 1000))) }, issuer.privateKey) }));
  const inputLog = [[0, 0, 0]];
  const log = parseInputLog(inputLog, 1);
  // Deliberately NOT the computed game state/winner. Real independent replay must reject
  // this synthetic one-frame "winner"; valid signatures prove only the wire envelope.
  const summary = parseSummary({ v: 1, matchId, ticketIds: tickets.map((entry) => entry.signed_ticket.ticketId),
    finalFrame: 1, inputLogHash: log.hash, finalStateHash: 'a'.repeat(64), winnerId: PLAYERS[0], rulesVersion: 'bc-rules-1' });
  const signatures = PLAYERS.map((player_id, index) => ({ player_id,
    session_sig: sign(null, resultSigningBytes(summary), sessionKeys[index].privateKey).toString('base64url') }));
  return {
    match: { match_id: matchId, p2p_code: 'ABWIRE01', state: 'pending_verification', seed: '123', rules_version: 'bc-rules-1',
      created_at: new Date(now), ready_at: new Date(now), start_deadline: null, expires_at: new Date(now + remainingMs),
      finalized_at: null, registration, summary, summary_hash: summaryHash(summary), input_log_hash: log.hash,
      input_log: inputLog, terminal_request: null, terminal_response: null },
    players: registration.players.map((entry, slot) => ({ player_id: entry.playerId, slot, session_pub_key: entry.sessionPubKey })),
    tickets, signatures, issuer: { kid, publicKey: raw(issuer.publicKey) },
  };
}

class LeaseDatabase {
  constructor(options = {}) {
    if (options === null || typeof options !== 'object' || Array.isArray(options)) throw modelError('invalid constructor options');
    this.matches = new Map(); this.jobs = new Map(); this.claims = new Map(); this.releases = new Map();
    this.players = new Map(); this.tickets = new Map(); this.signatures = new Map(); this.reservations = new Map();
    this.accounts = new Map(); this.inventory = new Map(); this.settlements = new Map();
    this.ledger = []; this.inventoryEvents = [];
    this.busy = new Set(); this.rowBusy = new Set();
    this.calls = []; this.callsDropped = 0; this.commits = 0; this.rollbacks = 0;
    this._tail = Promise.resolve(); this._context = undefined;
    this.issuer = null;
    if (options.seed !== false) this.add(options.matchId || MATCH_ID, options.remainingMs ?? 1800000);
  }
  get now() { return Date.now(); } // Real wall clock; no frozen 2026/model clock.
  async onModuleInit() {} // Nest useValue lifecycle; there is intentionally no DB connection.
  async onModuleDestroy() {}

  add(id = MATCH_ID, remainingMs = 1800000) {
    if (this.matches.has(id)) throw modelError('seed match already exists');
    if (typeof id !== 'string' || !/^[A-Za-z0-9_.:-]{8,128}$/.test(id)
      || !Number.isSafeInteger(remainingMs) || remainingMs < 1000 || remainingMs > 1800000) throw modelError('invalid synthetic match');
    const seed = syntheticMatch(id, remainingMs);
    this.matches.set(id, seed.match); this.players.set(id, seed.players); this.tickets.set(id, seed.tickets);
    this.signatures.set(id, seed.signatures); this.issuer = seed.issuer;
    for (const [slot, playerId] of PLAYERS.entries()) {
      if (this.accounts.has(playerId)) continue;
      const coins = slot === 0 ? 465 : 500;
      this.accounts.set(playerId, { id: playerId, name: slot === 0 ? 'Synthetic wire host' : 'Synthetic wire peer', coins, gems: 0, mmr: 1000, theme: 'neon', skin: 'default' });
      this.inventory.set(inventoryKey(playerId, 'neon'), { player_id: playerId, sku: 'neon', qty: 1 });
      this.ledger.push({ player_id: playerId, currency: 'coins', delta: 500, balance_after: 500, reason: 'synthetic_guest_grant', reference: 'fixture-only' });
      if (slot === 0) {
        this.ledger.push({ player_id: playerId, currency: 'coins', delta: -35, balance_after: 465, reason: 'synthetic_purchase', reference: 'fixture-only' });
        this.inventory.set(inventoryKey(playerId, 'item_haste'), { player_id: playerId, sku: 'item_haste', qty: 0 });
      }
    }
    this.reservations.set(id, [{ match_id: id, player_id: PLAYERS[0], slot: 0, sku: 'item_haste', uses: 1, consumed: null, finalized_at: null }]);
    return id;
  }

  async transaction(work) {
    let release;
    const previous = this._tail;
    this._tail = new Promise((resolve) => { release = resolve; });
    await previous;
    const saved = structuredClone([this.matches, this.jobs, this.claims, this.releases, this.players, this.tickets,
      this.signatures, this.reservations, this.accounts, this.inventory, this.settlements, this.ledger, this.inventoryEvents]);
    this._context = undefined;
    try { const value = await work(this); ++this.commits; return value; }
    catch (error) {
      [this.matches, this.jobs, this.claims, this.releases, this.players, this.tickets, this.signatures,
        this.reservations, this.accounts, this.inventory, this.settlements, this.ledger, this.inventoryEvents] = saved;
      ++this.rollbacks;
      throw error;
    } finally { this._context = undefined; release(); }
  }

  _record(sql, values) {
    // Never retain parameter values: claim-response JSON contains a live secret claimToken.
    this.calls.push({ at: new Date().toISOString(), sql: sql.replace(/\s+/g, ' ').slice(0, 200), parameters: values.length });
    if (this.calls.length > MAX_CALLS) { this.calls.shift(); ++this.callsDropped; }
  }
  _storeBounded(table, key, value) {
    if (!table.has(key) && table.size >= MAX_RECORDS) throw modelError('bounded fixture record limit reached');
    table.set(key, structuredClone(value));
  }
  async query(sql, values = []) {
    if (typeof sql !== 'string' || !Array.isArray(values)) throw modelError('unsupported query arguments');
    this._record(sql, values);
    const now = this.now;
    const id = String(values[0]);
    const match = this.matches.get(id), job = this.jobs.get(id);
    if (sql.startsWith('SELECT pg_try_advisory')) return result([{ acquired: !this.busy.has(id) }]);
    if (sql.startsWith('SELECT pg_advisory')) return result();
    if (sql.startsWith('SELECT * FROM p2p_matches')) return result(match && !this.rowBusy.has(id) ? [match] : []);
    if (sql.startsWith('SELECT worker_id,match_id,response')) return result(this.claims.has(id) ? [this.claims.get(id)] : []);
    if (sql.startsWith('SELECT j.*')) return result(job ? [{ ...job, usable: !!job.lease_until && job.lease_until.getTime() > now && match.expires_at.getTime() > now,
      match_expired: match.expires_at.getTime() <= now }] : []);
    if (sql.startsWith('SELECT j.match_id')) return result([...this.jobs.values()].filter((row) => row.worker_id === values[0]
      && row.lease_until?.getTime() > now && this.matches.get(row.match_id)?.state === 'pending_verification'
      && this.matches.get(row.match_id).expires_at.getTime() > now && !row.quarantined).slice(0, 1));
    if (sql.startsWith('DELETE FROM p2p_verifier_')) {
      const table = sql.includes('claim_requests') ? this.claims : this.releases;
      const expired = [...table].filter(([, row]) => row.retained <= now).slice(0, 32);
      expired.forEach(([key]) => table.delete(key)); return written(expired.length, [], 'DELETE');
    }
    if (sql.startsWith('SELECT m.match_id,')) {
      const cursor = values[0] ? [new Date(String(values[0])).getTime(), new Date(String(values[1])).getTime(), String(values[2])] : undefined;
      const rows = [...this.matches.values()].map((m) => ({ m, j: this.jobs.get(m.match_id) }))
        .filter(({ m, j }) => m.state === 'pending_verification' && !m.finalized_at && m.expires_at.getTime() > now && !j?.quarantined
          && (!j?.lease_until || j.lease_until.getTime() <= now) && ((j?.next_attempt_at?.getTime() ?? m.created_at.getTime()) <= now || j?.lease_until?.getTime() <= now))
        .map(({ m, j }) => ({ match_id: m.match_id, next_cursor: (j?.next_attempt_at ?? m.created_at).toISOString(), created_cursor: m.created_at.toISOString() }))
        .sort((a, b) => compareKey(a.next_cursor, b.next_cursor) || compareKey(a.created_cursor, b.created_cursor) || compareKey(a.match_id, b.match_id))
        .filter((row) => !cursor || new Date(row.next_cursor).getTime() > cursor[0]
          || (new Date(row.next_cursor).getTime() === cursor[0] && (new Date(row.created_cursor).getTime() > cursor[1]
          || (new Date(row.created_cursor).getTime() === cursor[1] && row.match_id > cursor[2]))));
      return result(rows.slice(0, 32));
    }
    if (sql.startsWith('SELECT 1 FROM p2p_matches')) return result(match && (!sql.includes('expires_at>') || match.expires_at.getTime() > now) ? [{}] : []);
    if (sql.startsWith('INSERT INTO p2p_verifier_jobs')) {
      if (!job) this.jobs.set(id, { match_id: id, attempt: 0, next_attempt_at: new Date(now), quarantined: false,
        worker_id: null, claim_request_id: null, claim_token_hash: null, lease_until: null, terminal_worker_id: null, terminal_token_hash: null });
      return written(1, [], 'INSERT');
    }
    if (sql.startsWith('SELECT 1 FROM p2p_verifier_jobs')) return result(job?.next_attempt_at.getTime() <= now ? [{}] : []);
    if (sql.startsWith('UPDATE p2p_verifier_jobs SET attempt=')) {
      if (!job || !match || match.expires_at.getTime() <= now) return written(0);
      Object.assign(job, { attempt: job.attempt + 1, worker_id: values[1], claim_request_id: values[2], claim_token_hash: values[3],
        lease_until: new Date(Math.min(now + 60000, match.expires_at.getTime())) });
      return written(1, [{ attempt: job.attempt, lease_epoch: job.lease_until.getTime() / 1000 }]);
    }
    if (sql.startsWith('UPDATE p2p_verifier_jobs SET next_attempt_at=')) {
      const timeout = sql.includes('next_attempt_at=lease_until+');
      if (!job || (!timeout && (!job.lease_until || job.lease_until.getTime() <= now || match.expires_at.getTime() <= now))) return written(0);
      const due = (timeout ? job.lease_until.getTime() : now) + Number(values[1]) * 1000;
      Object.assign(job, { next_attempt_at: new Date(due), quarantined: job.attempt >= 8,
        worker_id: null, claim_request_id: null, claim_token_hash: null, lease_until: null });
      return written(1, [{ next_epoch: due / 1000, quarantined: job.quarantined }]);
    }
    if (sql.startsWith('UPDATE p2p_verifier_jobs SET lease_until=')) {
      if (!job?.lease_until || job.lease_until.getTime() <= now) return written(0);
      job.lease_until = new Date(Math.min(Math.max(job.lease_until.getTime(), now + 60000), match.expires_at.getTime()));
      return written(1, [{ lease_epoch: job.lease_until.getTime() / 1000 }]);
    }
    if (sql.startsWith('INSERT INTO p2p_verifier_claim_requests')) {
      const nonempty = values.length === 4;
      this._storeBounded(this.claims, id, { worker_id: values[1], match_id: nonempty ? values[2] : null,
        response: JSON.parse(String(values[nonempty ? 3 : 2])), retained: now + 86400000 }); return written(1, [], 'INSERT');
    }
    if (sql.startsWith('SELECT * FROM p2p_verifier_relinquishments')) return result(this.releases.has(id) ? [this.releases.get(id)] : []);
    if (sql.startsWith('INSERT INTO p2p_verifier_relinquishments')) {
      this._storeBounded(this.releases, id, { match_id: values[1], worker_id: values[2], reason: values[3],
        response: JSON.parse(String(values[4])), retained: now + 86400000 }); return written(1, [], 'INSERT');
    }
    if (sql.startsWith('SELECT expires_at<=')) return result([{ expired: !match || match.expires_at.getTime() <= now }]);
    if (sql.startsWith('UPDATE p2p_verifier_jobs SET terminal_worker_id=')) {
      if (!job) return written(0);
      Object.assign(job, { terminal_worker_id: values[1], terminal_token_hash: values[2], worker_id: null,
        claim_request_id: null, claim_token_hash: null, lease_until: null }); return written();
    }
    if (sql.startsWith('SELECT count(*)::int AS n FROM p2p_verifier_jobs')) return result([{ n: [...this.jobs.values()].filter((row) => this.matches.get(row.match_id).state === 'pending_verification'
      && this.matches.get(row.match_id).expires_at.getTime() > now && (row.quarantined || (row.attempt >= 8 && row.lease_until?.getTime() <= now))).length }]);

    // Queries used by actual P2pService claim payload construction/finalization/state/sweep.
    if (sql.startsWith('SELECT 1 FROM p2p_match_players')) return result((this.players.get(id) || []).some((row) => row.player_id === values[1]) ? [{}] : []);
    if (sql.startsWith('SELECT player_id,slot,session_pub_key')) return result(this.players.get(id) || []);
    if (sql.startsWith('SELECT t.player_id,p.slot,t.signed_ticket')) return result(this.tickets.get(id) || []);
    if (sql.startsWith('SELECT player_id,session_sig FROM p2p_submissions')) return result(this.signatures.get(id) || []);
    if (sql.startsWith('SELECT player_id FROM p2p_submissions')) return result((this.signatures.get(id) || []).map((row) => ({ player_id: row.player_id })));
    if (sql.startsWith('SELECT id FROM accounts')) return result(this.accounts.has(id) ? [{ id }] : []);
    if (sql.startsWith('SELECT * FROM p2p_reservations')) return result((this.reservations.get(id) || []).filter((row) => !row.finalized_at)
      .sort((a, b) => compareKey(a.player_id, b.player_id) || compareKey(a.sku, b.sku) || a.slot - b.slot));
    if (sql.startsWith("SELECT set_config('tetris.inventory_context'")) { this._context = JSON.parse(String(values[0])); return result(); }
    if (sql.startsWith('INSERT INTO inventory')) {
      const playerId = String(values[0]), sku = String(values[1]), amount = Number(values[2]);
      const key = inventoryKey(playerId, sku); const previous = this.inventory.get(key)?.qty ?? 0;
      if (!this.accounts.has(playerId) || !Number.isInteger(amount) || amount < 0 || previous + amount > 1000000) throw modelError('inventory constraint violation');
      this.inventory.set(key, { player_id: playerId, sku, qty: previous + amount });
      this.inventoryEvents.push({ player_id: playerId, sku, delta: amount, qty_before: previous, qty_after: previous + amount,
        reason: this._context?.reason || 'fixture.inventory_insert', reference: this._context?.reference || 'fixture-only' });
      return written(1, [], 'INSERT');
    }
    if (sql.startsWith('UPDATE p2p_reservations')) {
      const row = (this.reservations.get(id) || []).find((entry) => entry.player_id === values[1] && entry.slot === Number(values[2]));
      if (!row || row.finalized_at) return written(0);
      row.consumed = Number(values[3]); row.finalized_at = new Date(now); return written();
    }
    if (sql.startsWith('SELECT 1 FROM match_settlements')) return result(this.settlements.has(id) ? [{}] : []);
    if (sql.startsWith('UPDATE accounts SET coins=coins+')) {
      const account = this.accounts.get(id), reward = Number(values[1]);
      if (!account || account.coins > 1000000000 - reward) return written(0);
      account.coins += reward; return written(1, [{ coins: account.coins }]);
    }
    if (sql.startsWith('INSERT INTO ledger')) {
      if (this.ledger.some((row) => row.player_id === id && row.currency === 'coins' && row.reason === 'match_reward' && row.reference === values[3])) throw modelError('duplicate reward ledger key');
      this.ledger.push({ player_id: id, currency: 'coins', delta: Number(values[1]), balance_after: Number(values[2]), reason: 'match_reward', reference: values[3] });
      return written(1, [], 'INSERT');
    }
    if (sql.startsWith('INSERT INTO match_settlements')) {
      if (this.settlements.has(id)) throw modelError('duplicate match settlement');
      this.settlements.set(id, { request: JSON.parse(String(values[1])), response: JSON.parse(String(values[2])) }); return written(1, [], 'INSERT');
    }
    if (sql.startsWith("UPDATE p2p_matches SET state='settled'") || sql.startsWith("UPDATE p2p_matches SET state='rejected'")) {
      if (!match) return written(0);
      match.state = sql.includes("state='settled'") ? 'settled' : 'rejected';
      match.terminal_request = JSON.parse(String(values[1])); match.terminal_response = JSON.parse(String(values[2])); match.finalized_at = new Date(now); return written();
    }
    if (sql.startsWith("UPDATE p2p_matches SET state='expired'")) {
      if (!match) return written(0);
      match.state = 'expired'; match.terminal_response = JSON.parse(String(values[1])); match.finalized_at = new Date(now); return written();
    }
    if (sql.startsWith('SELECT match_id,expires_at::text AS expires_at_cursor')) {
      const cursor = values[0] ? [new Date(String(values[0])).getTime(), String(values[1])] : undefined;
      return result([...this.matches.values()].filter((row) => !row.finalized_at && !['settled', 'rejected', 'expired'].includes(row.state)
        && (row.expires_at.getTime() <= now || (row.state === 'registered' && row.start_deadline?.getTime() <= now))
        && (!cursor || row.expires_at.getTime() > cursor[0] || (row.expires_at.getTime() === cursor[0] && row.match_id > cursor[1])))
        .sort((a, b) => a.expires_at.getTime() - b.expires_at.getTime() || compareKey(a.match_id, b.match_id)).slice(0, 50)
        .map((row) => ({ match_id: row.match_id, expires_at_cursor: row.expires_at.toISOString() })));
    }
    if (sql.startsWith("SELECT match_id FROM p2p_matches WHERE state='pending_verification'")) return result([...this.matches.values()]
      .filter((row) => row.state === 'pending_verification' && row.expires_at.getTime() > now).sort((a, b) => a.created_at - b.created_at).slice(0, 1).map((row) => ({ match_id: row.match_id })));
    if (sql.startsWith('SELECT a.id,a.name,a.coins')) {
      const account = this.accounts.get(id);
      return result(account ? [{ ...account, inventory: [...this.inventory.values()].filter((row) => row.player_id === id && row.qty > 0).map((row) => ({ sku: row.sku, qty: row.qty })) }] : []);
    }
    throw modelError(`unsupported SQL family ${sql.split(/\s+/, 1)[0] || 'unknown'}`);
  }

  snapshot() {
    // Explicit allowlist: no claims/release rows, raw token/hash, request JSON or private keys.
    return structuredClone({ testOnly: true, storage: 'in-memory-sql-model', database: false, syntheticTranscript: true,
      independentReplayVerified: false, now: new Date().toISOString(),
      capabilities: { claim: true, renew: true, relinquish: true, reject: true, verifiedHandler: true, legalReplay: this.replayFixture === true },
      issuer: this.issuer,
      matches: [...this.matches.values()].map((row) => ({ matchId: row.match_id, state: row.state, rulesVersion: row.rules_version,
        expiresAt: row.expires_at.toISOString(), finalizedAt: row.finalized_at?.toISOString() ?? null })),
      jobs: [...this.jobs.values()].map((row) => ({ matchId: row.match_id, attempt: row.attempt, quarantined: row.quarantined,
        nextAttemptAt: row.next_attempt_at?.toISOString() ?? null, leaseUntil: row.lease_until?.toISOString() ?? null, active: !!row.worker_id })),
      accounts: [...this.accounts.values()].map((row) => ({ playerId: row.id, coins: row.coins, gems: row.gems })),
      inventory: [...this.inventory.values()], reservations: [...this.reservations.values()].flat(), ledger: this.ledger,
      inventoryEvents: this.inventoryEvents, settlements: this.settlements.size,
      claims: this.claims.size, relinquishments: this.releases.size, commits: this.commits, rollbacks: this.rollbacks,
      callsDropped: this.callsDropped, calls: this.calls,
    });
  }
}

module.exports = { LeaseDatabase };
