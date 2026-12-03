'use strict';
// Only used by the loopback SQL-model fixture. No production persistence.
const assert = require('node:assert/strict');
const { createPublicKey, verify } = require('node:crypto');
const { canonicalBytes } = require('../../../backend/dist/p2p/crypto');
const t = require('../../../backend/dist/p2p/transcript');

function seedReplay(db, artifact) {
  const { entry, issuer } = artifact;
  const summary = t.parseSummary(entry.summary);
  const log = t.parseInputLog(entry.inputLog, summary.finalFrame);
  assert.equal(log.hash, summary.inputLogHash);
  assert.equal(log.hash, entry.inputLogHash);
  assert.equal(t.summaryHash(summary), entry.summaryHash);
  assert.equal(entry.registration.matchId, summary.matchId);
  const publicKey = createPublicKey({ key: Buffer.concat([Buffer.from('302a300506032b6570032100', 'hex'), Buffer.from(issuer.publicKey, 'base64url')]), format: 'der', type: 'spki' });
  const tickets = entry.registration.players.map((player, slot) => {
    const signed = entry.tickets.find(ticket => ticket.playerId === player.playerId);
    assert.equal(signed.ticketId, summary.ticketIds[slot]);
    assert.equal(signed.matchId, summary.matchId);
    assert.equal(signed.sessionPubKey, player.sessionPubKey);
    const { sig, ...payload } = signed;
    assert(verify(null, Buffer.concat([Buffer.from('Tetris/P2P/ticket/v1\0'), canonicalBytes(payload)]), publicKey, Buffer.from(sig, 'base64url')));
    const signature = entry.signatures.find(s => s.player_id === player.playerId);
    t.verifyResultSignature(summary, signature.session_sig, player.sessionPubKey);
    return { player_id: player.playerId, slot, signed_ticket: signed };
  });
  t.consumptionFromLog(log, tickets.map(t => t.signed_ticket));
  db.matches.clear(); db.players.clear(); db.tickets.clear(); db.signatures.clear();
  db.reservations.clear(); db.accounts.clear(); db.inventory.clear(); db.ledger = []; db.inventoryEvents = [];
  db.replayFixture = true;
  const id = summary.matchId, now = Date.now();
  db.matches.set(id, { match_id: id, p2p_code: entry.registration.p2pCode, state: 'pending_verification',
    seed: entry.registration.seed, rules_version: summary.rulesVersion, created_at: new Date(now),
    ready_at: new Date(now), start_deadline: null, expires_at: new Date(entry.expiresAt * 1000),
    finalized_at: null, registration: entry.registration, summary, summary_hash: entry.summaryHash,
    input_log_hash: log.hash, input_log: log.rows, terminal_request: null, terminal_response: null });
  db.players.set(id, entry.registration.players.map((p, slot) => ({ player_id: p.playerId, session_pub_key: p.sessionPubKey, slot })));
  db.tickets.set(id, tickets); db.signatures.set(id, entry.signatures); db.issuer = issuer;
  db.reservations.set(id, tickets.flatMap(t => t.signed_ticket.items.map(item => ({ match_id: id, player_id: t.player_id,
    ...item, consumed: null, finalized_at: null }))));
  for (const p of entry.registration.players) {
    db.accounts.set(p.playerId, { id: p.playerId, name: 'Public replay fixture', coins: 500, gems: 0, mmr: 1000, theme: 'neon', skin: 'default' });
    for (const sku of ['item_slow', 'item_haste', 'item_obscure'])
      db.inventory.set(`${p.playerId}:${sku}`, { player_id: p.playerId, sku, qty: 0 });
  }
}
module.exports = { seedReplay };
