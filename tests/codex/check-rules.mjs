import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createRequire } from 'node:module';
const require = createRequire(import.meta.url);
const { itemRules } = require('../../backend/dist/item-rules.js');
if (!process.argv[2]) throw new Error('Pass the compiled export-rules executable path.');
const core = JSON.parse(execFileSync(process.argv[2], { encoding: 'utf8', timeout: 5000 }));
const backend = itemRules();
assert.equal(backend.coreRulesVersion, core.coreRulesVersion);
assert.equal(backend.ticksPerSecond, core.ticksPerSecond);
const kinds = ['none', 'gravity_up', 'gravity_down', 'preview_hide', 'garbage_shield', 'instant_garbage', 'hold_lock', 'board_shake'];
const targets = ['self', 'opponent', 'all_enemies', 'ally'];
const stacks = ['refresh_max', 'refresh_add', 'replace'];
for (const { sku, ...rule } of backend.items) {
  const native = core.items.find((item) => item.itemId === rule.itemId);
  assert.ok(native, `Missing core item ID for ${sku}`);
  assert.deepEqual(rule, { ...native, kind: kinds[native.kind], target: targets[native.target], stack: stacks[native.stack] }, sku);
}
console.log(`Matched ${backend.items.length} backend SKU definitions to compiled C++ core rules (${backend.rulesVersion}).`);
