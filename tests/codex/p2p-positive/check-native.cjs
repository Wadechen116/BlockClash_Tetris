'use strict';
// Runs the opt-in native client/worker driver against its own isolated fixture.
const { spawn } = require('node:child_process');
const path = require('node:path');
const fs = require('node:fs');
const root = path.resolve(__dirname, '../../..');
if (process.env.DATABASE_URL || process.env.TEST_DATABASE_URL || process.env.NODE_ENV === 'production')
  throw Error('This check requires a database-free development environment.');
const env = { ...process.env, BC_AB_P2P_ENROLLMENT: '1', BC_AB_REPLAY_ARTIFACT: '',
  BC_AB_SMOKE_PORT: '17836', BC_AB_SMOKE_TTL_SECONDS: '180', QT_QPA_PLATFORM: 'offscreen',
  BC_P2P_E2E_URL: 'http://127.0.0.1:17836',
  BC_P2P_E2E_INTERNAL_KEY: 'ab-smoke-worker-key-not-for-production-20261202',
  BC_P2P_E2E_HOST_BEARER: 'a'.repeat(64), BC_P2P_E2E_GUEST_BEARER: 'b'.repeat(64),
  BC_TICKET_KEYRING: 'test-rfc8032-1=11qYAYKxCrfVS_7TyWQHOg7hcvPapiMlrwIaaPcHURo' };
const host = spawn(process.execPath, [path.join(root, 'tests/codex/ab-smoke/host.cjs')], { cwd: root, env });
let started = false, driver;
const timer = setTimeout(() => { console.error('Fixture readiness timeout'); host.kill(); process.exitCode = 1; }, 10000);
host.stderr.pipe(process.stderr);
host.on('error', error => { clearTimeout(timer); console.error(error); process.exitCode = 1; });
host.on('exit', code => { clearTimeout(timer); if (!started) process.exitCode = code || 1; });
host.stdout.on('data', data => {
  if (started || !data.toString().includes('ab_smoke_ready')) return;
  started = true; clearTimeout(timer);
  const log = path.join(root, 'build-codex-positive/native-e2e.txt');
  fs.writeFileSync(log, '');
  driver = spawn(path.join(root, 'build-win/client/bc_p2p_live_e2e_tests.exe'),
    ['-o', log + ',txt', '-v1'], { cwd: root, env, stdio: 'inherit' });
  const deadline = setTimeout(() => { console.error('Native driver deadline exceeded'); driver.kill(); }, 150000);
  driver.on('error', error => { clearTimeout(deadline); console.error(error); host.kill(); process.exitCode = 1; });
  driver.on('exit', code => {
    clearTimeout(deadline); host.kill();
    const evidence = fs.readFileSync(log, 'utf8');
    const passed = code === 0 && evidence.includes('PASS   : TestP2pLiveE2e::realMatchSettlesThroughBackend()')
      && /Totals:.*0 failed, 0 skipped/.test(evidence);
    process.exitCode = passed ? 0 : 1;
    console.log(passed ? 'PASS: native peers -> Nest -> native leased verifier -> settled; zero skips.' : 'FAIL: native integration incomplete; inspect native-e2e.txt.');
  });
});
