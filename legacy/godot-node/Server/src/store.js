import { DatabaseSync } from 'node:sqlite';
import { createHash, randomBytes, randomUUID } from 'node:crypto';
import { mkdirSync } from 'node:fs';
import { dirname } from 'node:path';

export class AppError extends Error {
  constructor(code, message, status = 400) { super(message); this.code = code; this.status = status; }
}
const tokenHash = token => createHash('sha256').update(token).digest('hex');
export class Store {
  constructor(path = ':memory:') {
    if (path !== ':memory:') mkdirSync(dirname(path), { recursive: true });
    this.db = new DatabaseSync(path);
    this.db.exec(`PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL;
      CREATE TABLE IF NOT EXISTS players(id TEXT PRIMARY KEY,name TEXT NOT NULL,token_hash TEXT UNIQUE NOT NULL,coins INTEGER NOT NULL CHECK(coins>=0));
      CREATE TABLE IF NOT EXISTS catalog(sku TEXT PRIMARY KEY,name TEXT NOT NULL,price INTEGER NOT NULL CHECK(price>=0),kind TEXT NOT NULL,active INTEGER NOT NULL DEFAULT 1);
      CREATE TABLE IF NOT EXISTS inventory(player_id TEXT NOT NULL REFERENCES players(id),sku TEXT NOT NULL REFERENCES catalog(sku),quantity INTEGER NOT NULL,PRIMARY KEY(player_id,sku));
      CREATE TABLE IF NOT EXISTS orders(id TEXT PRIMARY KEY,player_id TEXT NOT NULL REFERENCES players(id),request_id TEXT NOT NULL,sku TEXT NOT NULL REFERENCES catalog(sku),price INTEGER NOT NULL,created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,UNIQUE(player_id,request_id));
      INSERT OR IGNORE INTO catalog VALUES('theme_ocean','Ocean',100,'theme',1);
      INSERT OR IGNORE INTO catalog VALUES('theme_sunset','Sunset',150,'theme',1);`);
  }
  identity(name, token) {
    if (typeof token !== 'string' || token.length > 128) throw new AppError('invalid_token', 'Invalid guest token');
    if (token) {
      const row = this.db.prepare('SELECT id FROM players WHERE token_hash=?').get(tokenHash(token));
      if (!row) throw new AppError('invalid_token', 'Guest token is unknown');
      return { id: row.id, token };
    }
    if (typeof name !== 'string' || !name.trim() || name.trim().length > 24) throw new AppError('invalid_name', 'Name must contain 1–24 characters');
    const id = randomUUID(); token = randomBytes(32).toString('hex');
    this.db.prepare('INSERT INTO players VALUES(?,?,?,500)').run(id, name.trim(), tokenHash(token));
    return { id, token };
  }
  profile(id) {
    const row = this.db.prepare('SELECT id,name,coins FROM players WHERE id=?').get(id);
    if (!row) throw new AppError('unknown_player', 'Unknown player');
    return { ...row, inventory: this.db.prepare('SELECT sku,quantity FROM inventory WHERE player_id=? ORDER BY sku').all(id) };
  }
  catalog(admin = false) {
    return this.db.prepare(`SELECT sku,name,price,kind${admin ? ',active' : ''} FROM catalog ${admin ? '' : 'WHERE active=1'} ORDER BY sku`).all();
  }
  buy(id, sku, requestId) {
    if (typeof sku !== 'string' || !/^[a-z0-9_]{1,48}$/.test(sku) || typeof requestId !== 'string' || !/^[a-zA-Z0-9_-]{1,80}$/.test(requestId)) throw new AppError('invalid_purchase', 'Provide a SKU and a unique requestId (1–80 letters, digits, - or _)');
    this.db.exec('BEGIN IMMEDIATE');
    try {
      const previous = this.db.prepare('SELECT sku FROM orders WHERE player_id=? AND request_id=?').get(id, requestId);
      if (previous) {
        if (previous.sku !== sku) throw new AppError('idempotency_conflict', 'This requestId was used for a different SKU');
        this.db.exec('COMMIT'); return this.profile(id);
      }
      const item = this.db.prepare('SELECT * FROM catalog WHERE sku=? AND active=1').get(sku);
      if (!item) throw new AppError('unknown_sku', 'Item is unavailable');
      if (this.db.prepare('SELECT 1 FROM inventory WHERE player_id=? AND sku=?').get(id, sku)) throw new AppError('already_owned', 'This cosmetic is already owned');
      const debit = this.db.prepare('UPDATE players SET coins=coins-? WHERE id=? AND coins>=?').run(item.price, id, item.price);
      if (!debit.changes) throw new AppError('insufficient_funds', 'Not enough coins');
      this.db.prepare('INSERT INTO inventory VALUES(?,?,1)').run(id, sku);
      this.db.prepare('INSERT INTO orders(id,player_id,request_id,sku,price) VALUES(?,?,?,?,?)').run(randomUUID(), id, requestId, sku, item.price);
      this.db.exec('COMMIT'); return this.profile(id);
    } catch (error) { this.db.exec('ROLLBACK'); throw error; }
  }
  upsertItem(sku, item) {
    if (!/^[a-z0-9_]{1,48}$/.test(sku) || typeof item.name !== 'string' || !item.name.trim() || item.name.length > 64 || !Number.isSafeInteger(item.price) || item.price < 0 || item.price > 1000000 || item.kind !== 'theme' || typeof item.active !== 'boolean') throw new AppError('invalid_item', 'Require SKU, name (1–64), integer price (0–1000000), kind theme and boolean active');
    this.db.prepare('INSERT INTO catalog VALUES(?,?,?,?,?) ON CONFLICT(sku) DO UPDATE SET name=excluded.name,price=excluded.price,kind=excluded.kind,active=excluded.active').run(sku, item.name.trim(), item.price, item.kind, Number(item.active));
  }
  orders() { return this.db.prepare('SELECT id,player_id,request_id,sku,price,created_at FROM orders ORDER BY rowid DESC LIMIT 200').all(); }
  close() { this.db.close(); }
}
