// Loopback integration fixture. Actual compiled Nest controllers/business services/guards,
// with explicit in-memory SQL protocol models. NOT PostgreSQL, a game deployment or money.
const { createRequire } = require('node:module');
const path = require('node:path');
const fromBackend = createRequire(path.resolve(__dirname, '../../../backend/package.json'));
fromBackend('reflect-metadata');
const { Controller, Get, Module, Req, UseGuards } = fromBackend('@nestjs/common');
const { NestFactory } = fromBackend('@nestjs/core');
const { Database } = require('../../../backend/dist/database');
const { EconomyService } = require('../../../backend/dist/economy.service');
const { InternalGuard, PlayerGuard, RateGuard } = require('../../../backend/dist/security');
const { AuthService } = require('../../../backend/dist/auth.service');
const { configureHttp } = require('../../../backend/dist/http');
const { OnlineController, OnlineEnabledGuard } = require('../../../backend/dist/online/online.controller');
const { OnlineService } = require('../../../backend/dist/online/online.service');
const { P2pController, P2pInternalController } = require('../../../backend/dist/p2p/p2p.controller');
const { P2pService } = require('../../../backend/dist/p2p/p2p.service');
const { OnlineDatabase } = require('./online-db.cjs');
const { LeaseDatabase } = require('./lease-db.cjs');

if (process.env.NODE_ENV === 'production') throw new Error('Test fixture is forbidden in production.');
if (process.env.DATABASE_URL || process.env.TEST_DATABASE_URL) throw new Error('Unset database URLs before running this database-free fixture.');
// Public test credential; it is never a fallback for the production application.
process.env.INTERNAL_API_KEY = 'ab-smoke-worker-key-not-for-production-20261202';
process.env.ONLINE_RESERVATIONS_ENABLED = 'true';
process.env.P2P_VERIFIER_LEASES_ENABLED = 'true';
const enrollment = process.env.BC_AB_P2P_ENROLLMENT === '1';
if (enrollment && process.env.BC_AB_REPLAY_ARTIFACT) throw new Error('Select enrollment or replay seed, not both.');
const { EnrollmentDatabase } = require('../p2p-positive/enrollment-db.cjs');
const online = new OnlineDatabase(), lease = enrollment ? new EnrollmentDatabase() : new LeaseDatabase();
if (process.env.BC_AB_REPLAY_ARTIFACT) {
  const { readFileSync } = require('node:fs');
  const { seedReplay } = require('../p2p-positive/seed.cjs');
  seedReplay(lease, JSON.parse(readFileSync(process.env.BC_AB_REPLAY_ARTIFACT, 'utf8')));
}

class OnlineWireModule {}
Module({ controllers: [OnlineController], providers: [
  { provide: Database, useValue: online }, OnlineService, InternalGuard, RateGuard, OnlineEnabledGuard,
] })(OnlineWireModule);
class LeaseWireModule {}
class FixtureProfile {
  profile(request) { return { profile: request.player }; }
}
Controller('v1')(FixtureProfile);
UseGuards(RateGuard, PlayerGuard)(FixtureProfile);
Get('profile')(FixtureProfile.prototype, 'profile', Object.getOwnPropertyDescriptor(FixtureProfile.prototype, 'profile'));
Req()(FixtureProfile.prototype, 'profile', 0);
Module({ controllers: [P2pInternalController, ...(enrollment ? [P2pController, FixtureProfile] : [])], providers: [
  { provide: Database, useValue: lease }, EconomyService, P2pService, InternalGuard, RateGuard, AuthService, PlayerGuard,
] })(LeaseWireModule);

class FixtureState {
  state() { return { testOnly: true, storage: 'in-memory-sql-model', database: false, online: online.snapshot(), lease: lease.snapshot() }; }
}
Controller('fixture')(FixtureState);
UseGuards(InternalGuard)(FixtureState);
Get('state')(FixtureState.prototype, 'state', Object.getOwnPropertyDescriptor(FixtureState.prototype, 'state'));
class WireModule {}
Module({ imports: [OnlineWireModule, LeaseWireModule], controllers: [FixtureState], providers: [InternalGuard] })(WireModule);

(async () => {
  const port = Number(process.env.BC_AB_SMOKE_PORT || 17832);
  const ttl = Number(process.env.BC_AB_SMOKE_TTL_SECONDS || 900);
  if (!Number.isInteger(port) || port < 1024 || port > 65535) throw new Error('Invalid loopback test port.');
  if (!Number.isInteger(ttl) || ttl < 30 || ttl > 1800) throw new Error('Invalid test lifetime.');
  const app = await NestFactory.create(WireModule, { logger: false, bodyParser: false });
  configureHttp(app);
  await app.listen(port, '127.0.0.1');
  console.log(JSON.stringify({ event: 'ab_smoke_ready', url: await app.getUrl(), testOnly: true,
    storage: 'in-memory-sql-model', database: false, lifetimeSeconds: ttl }));
  let closing = false;
  const close = async () => { if (!closing) { closing = true; await app.close(); } };
  process.once('SIGINT', () => { close().finally(() => process.exit(0)); });
  process.once('SIGTERM', () => { close().finally(() => process.exit(0)); });
  setTimeout(() => { close().finally(() => process.exit(0)); }, ttl * 1000).unref();
})().catch(error => {
  console.error(JSON.stringify({ event: 'ab_smoke_failed', reason: String(error?.message || 'startup failure') }));
  process.exitCode = 1;
});
