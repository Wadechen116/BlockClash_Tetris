'use strict';
// SQL-protocol model only: real services still parse, authenticate, sign and validate.
const { createPrivateKey, createPublicKey } = require('node:crypto');
const { hashToken } = require('../../../backend/dist/auth.service');
const { LeaseDatabase } = require('../ab-smoke/lease-db.cjs');
const IDS = ['11111111-1111-4111-8111-111111111111', '22222222-2222-4222-8222-222222222222'];
const TOKENS = ['a'.repeat(64), 'b'.repeat(64)];
const result = rows => ({ rows: structuredClone(rows), rowCount: rows.length, command: 'SELECT' });
const write = (rows = []) => ({ ...result(rows), rowCount: 1, command: 'UPDATE' });

class EnrollmentDatabase extends LeaseDatabase {
  constructor() {
    super({ seed: false });
    this.ticketRequests = new Map();
    const issuer = createPrivateKey({ key: Buffer.from('302e020100300506032b6570042204209d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60', 'hex'), format: 'der', type: 'pkcs8' });
    process.env.P2P_TICKET_KEY_ID = 'test-rfc8032-1';
    process.env.P2P_TICKET_PRIVATE_KEY_PEM = issuer.export({ format: 'pem', type: 'pkcs8' }).toString();
    this.issuer = { kid: 'test-rfc8032-1', publicKey: createPublicKey(issuer).export({ format: 'der', type: 'spki' }).subarray(-32).toString('base64url') };
    for (const id of IDS) {
      this.accounts.set(id, { id, name: 'Enrollment fixture', coins: 500, gems: 0, mmr: 1000, theme: 'neon', skin: 'default' });
      for (const sku of ['item_slow', 'item_haste', 'item_obscure']) this.inventory.set(`${id}:${sku}`, { player_id: id, sku, qty: 100 });
    }
  }
  async transaction(work) {
    return super.transaction(async () => {
      const saved = structuredClone(this.ticketRequests);
      try { return await work(this); } catch (error) { this.ticketRequests = saved; throw error; }
    });
  }
  async query(sql, values = []) {
    const id = String(values[0]), match = this.matches.get(id);
    if (sql.startsWith('SELECT player_id FROM sessions')) {
      const index = TOKENS.findIndex(token => hashToken(token) === id);
      return result(index < 0 ? [] : [{ player_id: IDS[index] }]);
    }
    if (sql.startsWith('SELECT 1 FROM online_matches') || sql.startsWith('SELECT 1 FROM item_consumptions')) return result([]);
    if (sql.startsWith('SELECT registration,expires_at,state')) return result(match ? [match] : []);
    if (sql.startsWith('SELECT 1 FROM p2p_matches WHERE p2p_code') || sql.startsWith('SELECT match_id FROM p2p_matches WHERE p2p_code'))
      return result([...this.matches.values()].filter(m => m.p2p_code === id).map(m => ({ match_id: m.match_id })));
    if (sql.startsWith('INSERT INTO p2p_matches')) {
      if (this.matches.size >= 16 || this.matches.has(id)) throw Error('Fixture match limit/duplicate.');
      const registration = JSON.parse(values[2]), expires_at = new Date(this.now + 1800000);
      this.matches.set(id, { match_id: id, p2p_code: values[1], registration, seed: values[3], rules_version: values[4], state: 'registered',
        created_at: new Date(this.now), expires_at, ready_at: null, start_deadline: null, finalized_at: null,
        summary: null, summary_hash: null, input_log_hash: null, input_log: null, terminal_request: null, terminal_response: null });
      this.players.set(id, []); this.tickets.set(id, []); this.signatures.set(id, []); this.reservations.set(id, []);
      return write([{ expires_at }]);
    }
    if (sql.startsWith('INSERT INTO p2p_match_players')) {
      this.players.get(id).push({ player_id: values[1], slot: values[2], session_pub_key: values[3] }); return write();
    }
    if (sql.startsWith('SELECT 1 FROM p2p_match_players')) return result((this.players.get(id) || []).filter(p => p.player_id === values[1]));
    if (sql.startsWith('SELECT match_id,request,response FROM p2p_tickets')) {
      const prior = this.ticketRequests.get(`${id}:${values[1]}`); return result(prior ? [prior] : []);
    }
    if (sql.startsWith('SELECT 1 FROM p2p_tickets')) return result((this.tickets.get(id) || []).filter(t => t.player_id === values[1]));
    if (sql.startsWith('SELECT count(*)::int AS n FROM p2p_tickets')) return result([{ n: (this.tickets.get(id) || []).length }]);
    if (sql.startsWith('UPDATE inventory i SET qty=qty-')) {
      const sku = values[1], qty = Number(values[2]), item = this.inventory.get(`${id}:${sku}`);
      if (!item || item.qty < qty) return result([]);
      const before = item.qty; item.qty -= qty;
      this.inventoryEvents.push({ player_id: id, sku, delta: -qty, qty_before: before, qty_after: item.qty, reason: this._context?.reason, reference: this._context?.reference });
      return write([{ qty: item.qty }]);
    }
    if (sql.startsWith('INSERT INTO p2p_tickets')) {
      const player = this.players.get(id).find(p => p.player_id === values[1]);
      this.tickets.get(id).push({ player_id: player.player_id, slot: player.slot, signed_ticket: JSON.parse(values[5]) });
      this.tickets.get(id).sort((a, b) => a.slot - b.slot);
      this.ticketRequests.set(`${player.player_id}:${values[2]}`, { match_id: id, request: JSON.parse(values[3]), response: JSON.parse(values[6]) }); return write();
    }
    if (sql.startsWith('INSERT INTO p2p_reservations')) {
      this.reservations.get(id).push({ match_id: id, player_id: values[1], slot: values[2], sku: values[3], uses: values[4], consumed: null, finalized_at: null }); return write();
    }
    if (sql.startsWith('UPDATE p2p_matches SET state=$2::varchar')) {
      match.state = values[1]; const deadline = Number(values[2]) * 1000;
      match.start_deadline = new Date(Math.min(match.start_deadline?.getTime() ?? deadline, deadline));
      if (match.state === 'ready') match.ready_at = new Date(this.now); return write();
    }
    if (sql.startsWith('SELECT summary_hash,session_sig FROM p2p_submissions')) return result((this.signatures.get(id) || []).filter(s => s.player_id === values[1]));
    if (sql.startsWith('UPDATE p2p_matches SET summary=')) {
      Object.assign(match, { summary: JSON.parse(values[1]), summary_hash: values[2], input_log_hash: values[3], input_log: JSON.parse(values[4]) }); return write();
    }
    if (sql.startsWith('INSERT INTO p2p_submissions')) {
      this.signatures.get(id).push({ player_id: values[1], summary_hash: values[2], session_sig: values[3] }); return write();
    }
    if (sql.startsWith('SELECT count(*)::int AS n FROM p2p_submissions')) return result([{ n: (this.signatures.get(id) || []).length }]);
    if (sql === 'UPDATE p2p_matches SET state=$2 WHERE match_id=$1') { match.state = values[1]; return write(); }
    return super.query(sql, values);
  }
}
module.exports = { EnrollmentDatabase };
