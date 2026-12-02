'use strict';
// Read-only guard for the native fixture wrapper. No mutation before identity is verified.
(async () => {
  const response = await fetch('http://127.0.0.1:17832/fixture/state', {
    headers: { authorization: 'Bearer ab-smoke-worker-key-not-for-production-20261202' },
    signal: AbortSignal.timeout(10000), redirect: 'error',
  });
  const body = await response.json();
  if (!response.ok || body.testOnly !== true || body.database !== false || body.storage !== 'in-memory-sql-model')
    throw new Error('Target is not the expected local SQL-model fixture.');
  console.log('PASS: local SQL-model fixture identity verified; no database connected.');
})().catch(() => { console.error('Fixture preflight failed; native mutations were not started.'); process.exitCode = 1; });
