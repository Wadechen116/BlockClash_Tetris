import { createServer } from './app.js';
import { resolve } from 'node:path';
const port = Number(process.env.PORT || 8080);
if (!Number.isInteger(port) || port < 0 || port > 65535) throw new Error('PORT must be 0–65535');
const app = createServer({dbPath: process.env.DB_PATH || resolve('Server/data/tetris.sqlite'), adminToken: process.env.ADMIN_TOKEN || ''});
try {
  const address = await app.listen(port, process.env.HOST || '127.0.0.1');
  console.log(`Tetris server: http://${address.address}:${address.port} (WebSocket /ws)`);
  if (!process.env.ADMIN_TOKEN) console.log('Admin API disabled: set ADMIN_TOKEN to enable.');
} catch (error) { console.error(error.message); await app.close(); process.exitCode = 1; }
let stopping = false;
for (const signal of ['SIGINT', 'SIGTERM']) process.on(signal, async () => { if (stopping) return; stopping = true; await app.close(); });
