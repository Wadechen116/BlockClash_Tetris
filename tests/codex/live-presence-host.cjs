// Isolated integration fixture ONLY. Real compiled Nest presence module/guards/collector;
// the catalog route returns an empty test fixture so the native operator can authenticate.
// No accounts, purchases, balances, SQL, database fallback, or production server are provided.
const { createRequire } = require('node:module');
const path = require('node:path');
const fromBackend = createRequire(path.resolve(__dirname, '../../backend/package.json'));
fromBackend('reflect-metadata');
const { Controller, Get, Module, UseGuards } = fromBackend('@nestjs/common');
const { NestFactory } = fromBackend('@nestjs/core');
const { PresenceModule } = require('../../backend/dist/presence/presence.module');
const { AdminGuard } = require('../../backend/dist/admin/security');
const { RateGuard } = require('../../backend/dist/security');
const { configureHttp } = require('../../backend/dist/http');

if (process.env.NODE_ENV === 'production') throw new Error('Test fixture cannot run in production.');
// Deliberately public test credentials, never production defaults.
process.env.INTERNAL_API_KEY = 'presence-smoke-worker-key-not-for-production-20261202';
process.env.ADMIN_API_KEY = 'presence-smoke-admin-key-not-for-production-20261202';
class SmokeCatalog {
  catalog() { return { items: [] }; }
}
Controller('admin/v1')(SmokeCatalog);
UseGuards(RateGuard, AdminGuard)(SmokeCatalog);
Get('catalog')(SmokeCatalog.prototype, 'catalog', Object.getOwnPropertyDescriptor(SmokeCatalog.prototype, 'catalog'));
class SmokeModule {}
Module({ imports: [PresenceModule], controllers: [SmokeCatalog], providers: [AdminGuard, RateGuard] })(SmokeModule);

(async () => {
  const app = await NestFactory.create(SmokeModule, { logger: false, bodyParser: false });
  configureHttp(app);
  const port = Number(process.env.BC_SMOKE_PORT || 17831);
  if (!Number.isInteger(port) || port < 1024 || port > 65535) throw new Error('Invalid test port.');
  await app.listen(port, '127.0.0.1');
  console.log(JSON.stringify({ event: 'presence_smoke_ready', url: await app.getUrl(), testOnly: true, database: false }));
  let closing = false;
  const close = async () => { if (!closing) { closing = true; await app.close(); } };
  process.once('SIGINT', () => { close().finally(() => process.exit(0)); });
  process.once('SIGTERM', () => { close().finally(() => process.exit(0)); });
  setTimeout(() => { close().finally(() => process.exit(0)); }, 10 * 60 * 1000).unref();
})().catch(() => { console.error('Presence integration fixture failed.'); process.exitCode = 1; });
