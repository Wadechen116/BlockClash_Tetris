import { createServer as createHttpServer } from 'node:http';
import { randomInt, randomUUID, timingSafeEqual } from 'node:crypto';
import { WebSocketServer, WebSocket } from 'ws';
import { Store, AppError } from './store.js';
import { Game } from './engine.js';

const ACTIONS = new Set(['left', 'right', 'down', 'rotate', 'drop', 'hold']);
export function createServer({ dbPath = ':memory:', adminToken = '', tickMs = 50, seed } = {}) {
  const store = new Store(dbPath);
  const sessions = new Set(), identities = new Map(), rooms = new Map(), invites = new Map();
  const queues = new Map(Array.from({length: 5}, (_, i) => [i + 1, new Set()]));
  const http = createHttpServer(async (req, res) => {
    const json = (status, body) => { res.writeHead(status, {'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store'}); res.end(JSON.stringify(body)); };
    try {
      const path = new URL(req.url, 'http://localhost').pathname;
      if (path === '/health' && req.method === 'GET') return json(200, { status: 'ok', protocol: 1 });
      if (!path.startsWith('/admin/')) return json(404, {error: 'not_found'});
      const supplied = Buffer.from(req.headers.authorization || ''), expected = Buffer.from(`Bearer ${adminToken}`);
      if (!adminToken || supplied.length !== expected.length || !timingSafeEqual(supplied, expected)) return json(401, {error: 'unauthorized'});
      if (path === '/admin/catalog' && req.method === 'GET') return json(200, {catalog: store.catalog(true)});
      if (path === '/admin/orders' && req.method === 'GET') return json(200, {orders: store.orders()});
      const match = /^\/admin\/catalog\/([a-z0-9_]{1,48})$/.exec(path);
      if (match && req.method === 'PUT') {
        let body = '', size = 0;
        for await (const chunk of req) { size += chunk.length; if (size > 4096) throw new AppError('body_too_large', 'Maximum body is 4096 bytes', 413); body += chunk; }
        let data; try { data = JSON.parse(body); } catch { throw new AppError('invalid_json', 'Invalid JSON'); }
        if (!data || typeof data !== 'object' || Array.isArray(data)) throw new AppError('invalid_item', 'JSON object required');
        store.upsertItem(match[1], data); return json(200, {catalog: store.catalog(true)});
      }
      return json(404, {error: 'not_found'});
    } catch (error) { json(error.status || 500, {error: error.code || 'internal_error', message: error instanceof AppError ? error.message : 'Internal server error'}); }
  });
  http.requestTimeout = 10000;
  http.headersTimeout = 10000;
  const wss = new WebSocketServer({noServer: true, maxPayload: 4096});
  http.on('upgrade', (req, socket, head) => {
    if (new URL(req.url, 'http://localhost').pathname !== '/ws' || sessions.size >= 128) { socket.end('HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\n\r\n'); return; }
    wss.handleUpgrade(req, socket, head, ws => wss.emit('connection', ws));
  });
  const send = (session, body) => {
    if (session?.ws.readyState !== WebSocket.OPEN) return;
    if (session.ws.bufferedAmount > 1024 * 1024) { session.ws.terminate(); return; }
    session.ws.send(JSON.stringify(body));
  };
  const errorTo = (s, error) => send(s, {type: 'error', code: error.code || 'internal_error', message: error instanceof AppError ? error.message : 'Internal server error'});
  function notifyQueue(size) {
    const queue = queues.get(size);
    for (const s of queue) send(s, {type: 'queued', teamSize: size, waiting: queue.size, required: size * 2});
  }
  function cancel(s) {
    if (s.queue) { const size = s.queue; queues.get(size).delete(s); s.queue = null; notifyQueue(size); }
    if (s.invite) { invites.delete(s.invite); s.invite = null; }
  }
  function snapshot(room) {
    return {type: 'state', roomId: room.id, mode: room.mode, status: room.status, winner: room.winner,
      players: room.players.map(p => ({id: p.id, name: p.name, team: p.team, ...p.game.snapshot()}))};
  }
  function broadcast(room) { const state = snapshot(room); for (const p of room.players) if (p.session) send(p.session, state); }
  function checkEnd(room) {
    if (room.status === 'finished') return;
    const alive = new Set(room.players.filter(p => !p.game.over).map(p => p.team));
    if ((room.mode === 'solo' && !alive.size) || (room.mode !== 'solo' && alive.size <= 1)) {
      room.status = 'finished'; room.winner = room.mode === 'solo' ? null : (alive.values().next().value ?? null);
      rooms.delete(room.id);
    }
  }
  function leave(s, announce = true) {
    cancel(s);
    const room = s.room;
    if (room) {
      const player = room.players.find(p => p.session === s);
      if (player) { player.game.over = true; player.session = null; }
      s.room = null; checkEnd(room); broadcast(room);
    }
    if (announce) send(s, {type: 'left'});
  }
  function available(s) {
    if (s.room?.status === 'finished') leave(s, false);
    if (s.room || s.queue || s.invite) throw new AppError('busy', 'Leave the current game, queue or invitation first');
  }
  function start(humans, mode, size = 1) {
    const roomSeed = seed ?? randomInt(0x7fffffff);
    const room = {id: randomUUID(), mode, status: 'playing', winner: null, players: []};
    humans.forEach((s, i) => {
      cancel(s); const profile = store.profile(s.id);
      room.players.push({id: s.id, name: profile.name, team: Math.floor(i / size), session: s, game: new Game(roomSeed), elapsed: 0}); s.room = room;
    });
    if (mode === 'cpu') room.players.push({id: 'cpu', name: 'CPU', team: 1, session: null, game: new Game(roomSeed), elapsed: 0, cpu: true});
    rooms.set(room.id, room); broadcast(room); return room;
  }
  function event(room, source, result) {
    const attack = Math.min(6, Math.max(0, result?.attack || 0));
    if (attack) {
      const targets = room.players.filter(p => p.team !== source.team && !p.game.over);
      if (targets.length) targets[(room.attackIndex = (room.attackIndex ?? -1) + 1) % targets.length].game.addGarbage(attack);
    }
    checkEnd(room);
  }
  function profile(s) { send(s, {type: 'profile', profile: store.profile(s.id), catalog: store.catalog()}); }
  wss.on('connection', ws => {
    const s = {ws, id: null, room: null, queue: null, invite: null, window: Date.now(), count: 0, inputs: 0, alive: true, connectedAt: Date.now()}; sessions.add(s);
    ws.on('error', () => {});
    ws.on('pong', () => { s.alive = true; });
    ws.on('message', (buffer, binary) => {
      try {
        if (ws.readyState !== WebSocket.OPEN) return;
        const now = Date.now();
        if (now - s.window >= 1000) { s.window = now; s.count = 0; s.inputs = 0; }
        if (++s.count > 90) { ws.close(1008, 'Rate limit'); return; }
        if (binary) throw new AppError('invalid_json', 'Text JSON messages required');
        let m; try { m = JSON.parse(buffer.toString()); } catch { throw new AppError('invalid_json', 'Invalid JSON'); }
        if (!m || typeof m !== 'object' || Array.isArray(m) || typeof m.type !== 'string') throw new AppError('invalid_message', 'Object with type required');
        if (m.type === 'hello') {
          if (s.id) throw new AppError('already_authenticated', 'Already authenticated');
          const identity = store.identity(m.name ?? 'Player', m.token ?? '');
          const old = identities.get(identity.id);
          if (old) { leave(old, false); old.ws.close(1008, 'Session replaced'); }
          s.id = identity.id; identities.set(s.id, s);
          send(s, {type: 'welcome', playerId: s.id, token: identity.token, profile: store.profile(s.id), catalog: store.catalog()}); return;
        }
        if (!s.id) throw new AppError('unauthenticated', 'Send hello first');
        switch (m.type) {
          case 'start':
            if (!['solo', 'cpu'].includes(m.mode)) throw new AppError('invalid_mode', 'Mode must be solo or cpu');
            available(s); start([s], m.mode); break;
          case 'queue': {
            if (!Number.isInteger(m.teamSize) || m.teamSize < 1 || m.teamSize > 5) throw new AppError('invalid_team_size', 'teamSize must be an integer from 1 to 5');
            available(s); s.queue = m.teamSize; const queue = queues.get(m.teamSize); queue.add(s); notifyQueue(m.teamSize);
            if (queue.size >= 2 * m.teamSize) start([...queue].slice(0, 2 * m.teamSize), m.teamSize === 1 ? 'pvp' : 'team', m.teamSize);
            break;
          }
          case 'cancel': cancel(s); send(s, {type: 'cancelled'}); break;
          case 'leave': leave(s); break;
          case 'input': {
            if (!ACTIONS.has(m.action)) throw new AppError('invalid_action', 'Unknown game action');
            if (++s.inputs > 35) throw new AppError('input_rate_limit', 'Maximum 35 inputs per second');
            if (!s.room || s.room.status !== 'playing') throw new AppError('not_playing', 'No active game');
            const player = s.room.players.find(p => p.id === s.id);
            if (player.game.over) throw new AppError('eliminated', 'Your board is eliminated');
            event(s.room, player, player.game.input(m.action)); broadcast(s.room); break;
          }
          case 'create_room': {
            available(s); let code; do { code = randomInt(0x1000000).toString(16).toUpperCase().padStart(6, '0'); } while (invites.has(code));
            s.invite = code; invites.set(code, s); send(s, {type: 'room_created', code}); break;
          }
          case 'join_room': {
            available(s); const code = typeof m.code === 'string' ? m.code.toUpperCase() : ''; const host = invites.get(code);
            if (!host || host === s) throw new AppError('invalid_room', 'Invitation not found');
            start([host, s], 'pvp'); break;
          }
          case 'shop': profile(s); break;
          case 'buy': store.buy(s.id, m.sku, m.requestId); profile(s); break;
          default: throw new AppError('unknown_message', 'Unknown message type');
        }
      } catch (error) { errorTo(s, error); }
    });
    ws.on('close', () => { leave(s, false); sessions.delete(s); if (identities.get(s.id) === s) identities.delete(s.id); });
  });
  const timer = setInterval(() => {
    for (const room of rooms.values()) {
      for (const p of room.players) {
        if (room.status !== 'playing' || p.game.over) continue;
        p.elapsed += tickMs;
        const delay = p.cpu ? 650 : Math.max(90, 800 - (p.game.snapshot().level - 1) * 55);
        if (p.elapsed >= delay) { p.elapsed = 0; event(room, p, p.cpu ? p.game.cpuStep() : p.game.tick()); }
      }
      broadcast(room);
    }
  }, tickMs);
  timer.unref();
  const heartbeat = setInterval(() => {
    for (const s of sessions) {
      if (!s.alive || (!s.id && Date.now() - s.connectedAt > 30000)) { s.ws.terminate(); continue; }
      s.alive = false; s.ws.ping();
    }
  }, 30000); heartbeat.unref();
  return {http, store,
    listen(port = 8080, host = '127.0.0.1') { return new Promise((resolve, reject) => { http.once('error', reject); http.listen(port, host, () => { http.off('error', reject); resolve(http.address()); }); }); },
    async close() { clearInterval(timer); clearInterval(heartbeat); for (const s of sessions) s.ws.terminate(); await new Promise(resolve => wss.close(resolve)); if (http.listening) await new Promise((resolve, reject) => http.close(error => error ? reject(error) : resolve())); store.close(); }
  };
}
