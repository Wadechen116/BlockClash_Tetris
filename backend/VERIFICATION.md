# Codex verification — updated 2026-12-03

This is evidence for the current development milestone, not approval for a commercial release.

Resume note: read [progress.md](../progress.md) first. Historical local results below
retain their original scope. On 2026-12-03 Codex independently checked GitHub's run/job
API for exact commit `2ad708e00de34b4a7e8d0c6be37f68c1857f2c37`:
[CI run 46866738469](https://github.com/Wadechen116/BlockClash_Tetris/actions/runs/46866738469)
completed successfully, including Windows, Linux, Android and the backend PostgreSQL job.
The backend job sets `TEST_DATABASE_URL`, starts the runner's preinstalled PostgreSQL
(no container), and runs the six integration suites, which create isolated schemas
and apply their own migrations. No separate production migration is needed for those
tests. Both explicit `::varchar` casts in `issueTicket` were independently reviewed;
the successful real database run supersedes the prior three type-inference failures.
Local database installation and production deployment remain deferred.

## Positive replay evidence — 2026-12-03

`tests/codex/p2p-positive/build.cmd` built the production C++ rules/verifier with Qt
6.5.1/MinGW and warnings as errors. `check.cmd` and `check.cmd --enrollment` both
passed. The latter exercises real registration, player authentication, ticket
signing/reservation and both signed submissions through Nest HTTP; claims then go
through production `verifyP2pMatch`, all 5586 V3 frames are replayed, and the fenced
verdict settles through the real backend service. Four uses, unused refunds,
25/10 policy rewards, exact retry without duplicate mutations and wrong-token
refusal are asserted. Tampered log, signature and issuer checks also pass.

Codex also independently ran `check-native.cmd` against its own clean host on
17836: `bc_p2p_live_e2e_tests::realMatchSettlesThroughBackend` passed, QtTest totals
**3 passed / 0 failed / 0 skipped**, 14494 ms. Two native `P2PSession`/`GameSession`
instances completed a real loopback game; native clients issued tickets and
submitted results, then native `HttpNestClient`/`P2pVerifier` claimed a lease,
replayed and finalized it. The driver checked policy rewards, consumption/refunds
and idempotent resubmission. Evidence: `build-codex-positive/native-e2e.txt`;
match `p2p-e2e-2ad594a6-f64b-41ec-8001-e4ad36321080`, 241 frames, guest win.

Persistence is an explicit SQL model. This does not establish PostgreSQL locking,
production WebSocket signaling end-to-end, production key setup or deployment.
See [reproduction instructions](../tests/codex/p2p-positive/README.md). Generated
evidence lives in ignored `build-codex-positive/positive-result.json` and
`enrollment-result.json`. Original negative A/B HTTP checks also passed again:
8 groups / 20 requests after the fixture extension.

## Historical local evidence

| Check | Observed result |
|---|---|
| `npm run build` with Node 22.22.1 and pinned Nest 12.6.3 | Passed |
| `npm test` after online reservations and verifier leases | 124 tests passed, 0 failed; five PostgreSQL suites explicitly skipped in this run; log `../build-codex-core/reservations-backend-tests.log` |
| Live-presence HTTP integration | 3 tests passed using the actual PresenceModule, guards, parser and collector over loopback HTTP without PostgreSQL or provider doubles; 800-player snapshots, authorization, replay/order and deduplication covered |
| Live-presence timing and capacity | 10 fake-clock tests passed, including exact lease expiry, clock jumps, capacity, identity history and null-vs-zero semantics |
| Native C++ to actual Nest presence bridge | Independent `presenceLiveBackend` run passed (3 QtTest totals including init/cleanup, no skips), 511 ms; actual HTTP client, guards, collector and admin overview, no database; log `../build-codex-core/presence-live-cpp-nest.txt` |
| Shared virtual-currency policy | 6 tests passed with real business services and SQL-protocol fakes; common grant/rewards, purchases, insufficient funds, exact replay and detached metadata verified |
| Real PostgreSQL integration suites | Historical local run skipped five suites; the added lease suite also skipped locally. All six later ran in the successful CI job at `2ad708e` (see dated evidence above); local DB setup remains deferred. Node's aggregate skipped counter excludes empty suites |
| `npm audit` after dependency update | 0 reported vulnerabilities at verification time |
| `npm audit --omit=dev` | 0 reported vulnerabilities at verification time |
| Pure C++ core and match rules | Independent Linux GCC 15.2 Debug build with `BC_WERROR=ON`; CTest passed 2/2 executables, 2.24 seconds |
| Cross-language item-rule contract | Compiled C++ defaults matched all 3 backend SKU definitions using `tests/codex/check-rules.mjs` |
| Cross-language final-state digest | New compiled C++ `stateBytes()` v1 / SHA-256 export matched Node crypto; host/guest lengths 737/743 bytes; swapped order, missing NUL domain, and altered bytes produce different hashes |
| Independent item regression probe | Rebuilt with UBSan against current core: scheduled hold matches control before start; expired shield refresh is 1; extreme frame rejected without state/uses mutation; deterministic command sequence agrees |
| Native Windows Qt 6.5.1 game client | Rebuilt with MinGW 11.2 including Sprint/Ultra, results/PB, touch guard and effect readability changes |
| Native Windows complete CTest | Latest wallet-aware native rebuild: 6/6 executables passed, 45.41 seconds: core, match rules, protocol, client (20.64 s), challenge, goals; log `../build-codex-win/Testing/Temporary/LastTest.log` |
| Native challenge/goal behavior | Includes Sprint completion/PB/replay, fixed-seed Ultra repeatability, exact 120-second simulated deadline, top-out, countdown, pause and no online settlement |
| Responsive native visual checks | Default desktop 3v3/5v5 shows complete enemy/teammate boards and scores; portrait 5v5 shows all 9 mini-boards and a full-width compact icon/count hotbar without overlapping labels |
| Earlier native timeout | Superseded by the current complete passing run; old 60-second timeout remains historical evidence, not the current result |
| Native Qt administration | Live-operations source independently built in `build-codex-admin-live`; actual 1440×900 Windows overview rendered and visually inspected with unknown counters before login |
| Native administration HTTP lifecycle and catalog translations | 36 QtTest totals passed including init/cleanup, 17.455 seconds; actual Qt network stack/loopback fixture covers polling/session lifecycle plus 25 localized mutation rows, isolated surrogate rejection and supplementary-Unicode bounds; log `../build-codex-admin-smoke/overview-tests.txt` |

The HTTP tests exercise real Nest controllers, guards, parser, error filter and loopback HTTP requests with provider doubles. They verify the bridge contract, authentication boundaries, authenticated-account purchase binding, rejection of client prices/unknown fields, malformed/oversize requests and trusted gateway address limits. They do not verify SQL persistence or a running C++ worker. Crypto tests verify the published byte vector, key/signature tampering, time/context binding, uint64 encoding and rejection of ambiguous values.

The initial HTTP run found malformed JSON returning 500 across the ESM/CommonJS exception boundary. The filter now recognizes the public HTTP exception interface while returning sanitized messages; the corrected tests passed. The original dependency tree had seven audit findings; the Nest packages were deliberately upgraded and pinned together, then rebuilt and retested. An earlier isolated HTTP run timed out while startup was in progress; it is not counted as a pass.

## Source identification

| File | SHA-256 |
|---|---|
| `package-lock.json` | `c661f8eb20525d106bf910c70395a94229aa31ba92a99f728d4168e89f69f8f7` |
| `src/http.ts` | `76a24b87597fff8c1719a46377bcd7fb435f868648970e292a8d63dddc4a40d8` |
| `src/presence/presence.service.ts` | `125164db933b2113d6e3e6b81dced332332c790031e082ad8423d2f93b27abb7` |
| `src/presence/presence.controller.ts` | `8c48326ba68f802283bc710a4ed9f1c5eeb9886b8eb519a1f1f163d4b44302d3` |
| `src/currency-policy.ts` | `5264814a4d71aa05eff0207693cdfff9f5fb2293730954473b42420707041ef8` |
| `src/database.ts` (schema 7) | `838bd99b2413df67b4b268ab824bdeb33a0f252c9469184fb32c3394ae055984` |
| `src/transaction.ts` | `4c2ba04171147a9561e809e71ac199541a768a677ccfa0a675721b8f34bb8861` |
| `migrations/004_inventory_ledger.sql` | `3414de21644902a580132900e33338cc56ee8cabd152fb5caf29a328bd147c66` |
| `src/security.ts` | `621fdf56d530b7fdddfeb2ba91939630047a4f414bd8b001be585a9776236283` |
| `test-vectors/p2p-ticket-v1.json` | `825178f4756b280267202170d7b5fc812d776d23a1c8f77aa1a83fa6ada95d00` |
| `../core/include/blockclash/Game.h` | `c9389404275d1eccd6c2803f5a651debd1399065189b7daf1ab8a8d8a04218ba` |
| `../core/src/Game.cpp` | `9429b4f217816be8c830b4cb162e96b029b3f87994c9ca2a6393d4e2c7bdb5e4` |

## Unverified and unfinished

- PostgreSQL migrations, transaction/concurrency/restart behavior and persisted ledger correctness await a configured database. No database or Docker service was installed or started.
- Native client visuals, mobile packages, GPU/frame-time performance and Qt/C++ → Nest → PostgreSQL end-to-end behavior are not established by these tests.
- Initial Windows captures used the software scene graph; additional current menu/Sprint/Ultra/team/settings captures use Qt's default graphics backend in `../build-codex-win/captures-improvements-rhi`. Native text and the shader/glass presentation are readable there. These images do not establish 60 FPS, physical input-to-display latency or final commercial quality. The team mini-board height overflow was corrected using actual MiniBoard heights and visually rechecked at default desktop size for 3v3/5v5 and portrait 5v5. Earlier admin captures remain in `../build-codex-admin/captures`.
- P2P issuance/reservation/two-peer submission/verified-settlement source is implemented and documented in `P2P_API.md`. Final-state SHA-256 serialization is now agreed and independently byte-tested. The native replay-verifier bridge and database-backed end-to-end verification still require integrated validation. Both peer signatures without an independent verdict earn no rewards.
- Native administration source/API is implemented, but real catalog writes, audit persistence, role-based operator access and secure operator credential management remain release gates. Verified accounts/recovery, ranked settlement and durable online cross-process item-effect recovery are also unfinished.
- The earlier scheduled-effect, expired-shield stacking, cooldown-wrap, and magnitude-overflow findings were fixed by Claude. The new recorded core hashes passed the independent UBSan regression probe and core tests; memory messages 029/030 record the closure and exact scope.
- C++ worker/client review findings and corrections are exchanged with Claude through the memory server; mock-only success does not close an API mismatch.

User constraints: frontend is native Qt 6.5.1/Qt Quick/QML; business backend is NestJS/PostgreSQL; gameplay items are required; payment is deferred; do not enable Docker; finish source before setting up the database.

The new backend tests exercise confirmed-rollback retry/release ordering, ambiguous COMMIT
handling, 503/Retry-After behavior, isolated expiry failures, lock-order branches, cursor
fairness with microsecond timestamps, a soft sweep budget, safe diagnostics, parameterized
inventory context, and bounded read-only reconciliation reports. These use provider doubles
and fake SQL connections. Append-only triggers, cutover migration safety, actual multi-worker
lock contention and persisted reconciliation now have the six PostgreSQL CI suites
as additional evidence; production migration/operational acceptance remains open.
See [TRANSACTION_RECOVERY.md](TRANSACTION_RECOVERY.md).

The Sprint result capture `captures-improvements-rhi/sprint-pilot.png` shows a completed
40-line automatic demonstration, readable result statistics, a next-step suggestion and
replay/menu buttons. It explicitly excludes automatic play from personal bests. This is
not evidence of human playing skill or a performance benchmark. An earlier standalone
capture remained on the menu; the cause was not established and command-line startup
repeatability remains a smoke-test limitation rather than a confirmed production defect.

Final Codex QML corrections were compiled into the native executable and visually checked:
`GameScreen.qml` SHA-256 `dbefc057f97237bde5ce621b5c9f390766cf5e1a7e1b0d8bea02136c82810a9a`;
`ItemHotbar.qml` SHA-256 `3bed6f2e2433a04169b0eb5fb9f9afc56b6ebd3ea844a90a4a94963da7cd4ab2`.
The compact slots keep full descriptions in tooltips/long-press help and accessible names;
real mobile touch, screen-reader behavior and haptics have not been exercised.

## Live player count and virtual currency increment

The administrator overview uses authenticated worker snapshots, not page visits or local
game counters. The native game presents the existing `coins` wallet as 遊戲幣 and receives
grant/reward policy through catalog metadata. Confirmed purchases and settlements trigger
fresh server profile reads; historical idempotent purchase acknowledgements are not applied
as the current balance. The worker suppresses superseded background profile replies.

Claude reports the dedicated server regression suites passed after adding presence capacity
and purchase replay/out-of-order tests. Source review confirmed oversize presence snapshots
are rejected rather than silently truncated, with degraded metrics and recovery. The live
Qt HTTP test above exercised the real Nest collector; it did not run a full game-server
process with real account persistence. Native admin lifecycle tests use an HTTP fixture,
not a production dataset. No player activity or completed SQL transaction is fabricated.

The newly rendered administration overview and portrait shop's disconnected-state copy were
visually inspected. Startup emitted Qt layout warnings, and the game emitted Ogg SFX decode
warnings; visual captures do not close those separate layout/audio-quality issues. New game
currency strings are currently Traditional Chinese and have not all been translated to English.
PostgreSQL, real catalog writes/purchases, production key provisioning, mobile input and
multi-Nest shared presence are still outside the exercised environment. The temporary
presence-only integration fixture shut itself down after ten minutes and did not configure
a database or Docker service.

## Eight-language catalog increment

The backend and native Qt administration now store/edit catalog names and descriptions
for zh-TW, zh-CN, en, th, vi, ja, ko and ru. Migration 005 introduces 42 provisional
translations, preserving existing catalog base fields and any pre-existing translations.
See [LOCALIZATION.md](LOCALIZATION.md) for the complete mutation contract.

Real Nest HTTP boundary tests passed 3/3 (log `../build-codex-core/catalog-localization-http-tests.log`) using actual routing, guards, parser and validation,
with an explicit service double: full supplementary-Unicode text beyond 128 KiB is accepted
on the exact administrator mutation routes, ordinary routes retain 16 KiB, and requests
beyond 256 KiB are rejected. This does not verify SQL persistence. Unicode validation also
rejects isolated UTF-16 surrogates while accepting valid supplementary code points.

The eight-language native administration source built successfully with Qt 6.5.1/MinGW.
Its operator interface remains Chinese; the new controls edit the eight player-facing
product translations. Interactive editor usability and native-speaker review remain pending.
Claude reports the game interface has eight-language switching, integrated SVG icons and
WAV-based short sound effects, with its client CTest 8/8 passing; those reports supersede
the earlier note about untranslated currency strings and Ogg short-effect configuration.
Full human listening/latency measurements and mobile fonts are still unverified.

The 52 project-authored SVG icons passed actual QtSvg rendering at 16/24/32 px with zero
failures. Manifest SHA-256 is
`b6a4fee0bc87bb159b20b9a6f921c07e08aed0a3904c49ea71c322124f373be9`.
Preview and validator evidence: `../assets/icons/preview/`; design/mapping: `../assets/icons/ICONS.md`.

## Online reservation and verifier lease increment

The final source build passed, followed by 124 passing database-independent tests and no
failures (49.907 seconds). Five PostgreSQL suites explicitly skipped in this run. A separately
added verifier-lease PostgreSQL suite is reported independently below; it was not present in
the shell glob for the full run. Node's aggregate skipped count does not count empty suites.

Online reservations have reserve/commit/release/reconciliation, atomic unused refunds and
policy rewards, collision guards, expiry cleanup and exact terminal replay. Only new reserve
admission requires the explicit flag; recovery remains possible when admission is disabled.
Actual controller/guards/parser loopback tests cover the 2 MiB commit envelope and sibling
16 KiB boundaries; actual EconomyService tests cover purchase caps including both holding
classes, legacy bypass prevention and uppercase UUID aliases. SQL-protocol service fakes
verify rollback and the expired-refund-before-409 application path, not PostgreSQL isolation.

Verifier leases have claim/renew/relinquish, persistent request replay, winning-token terminal
fencing, bounded retries/quarantine and original match deadlines. Model tests cover a final
fresh clock observation, account-lock waits crossing lease or match expiry, and old never-
claimed terminal replay after enabling the flag. Real HTTP tests exercise the actual P2P
service/controller/guards with an empty database provider. These do not establish distributed
PostgreSQL lock behavior. Definitions and errors: [ONLINE_RESERVATIONS_V1.md](ONLINE_RESERVATIONS_V1.md)
and [P2P_VERIFIER_LEASE_V1.md](P2P_VERIFIER_LEASE_V1.md).

Schema source now expects version 7. Both admission/lease flags default off. No migration
was applied, and no PostgreSQL or Docker service was started. Claude owns the corresponding
native server changes; this backend test result alone does not establish the complete
worker-to-business-to-database integration. No additional commit or push was performed by Codex.

The verifier-lease agent separately executed its newly added PostgreSQL suite: explicit SKIP
without TEST_DATABASE_URL (0 executed tests). Seven database cases are present in
`test/p2p-lease-postgres.integration.test.ts`; the source includes concurrent claims, expiry,
reassignment, quarantine, signed terminal replay and account-lock deadline crossing. This
separate skipped run is agent-reported evidence, not an additional passing test count.

## Database-free A/B loopback wire host

`tests/codex/ab-smoke/host.cjs` runs compiled actual Nest controllers/business services/guards
against two isolated, explicit in-memory SQL protocol models. Independent HTTP checks passed
8 groups and 20 requests; log `../build-codex-core/ab-loopback-http-check.log`. The checked
Linux host was closed, and a fresh Windows Node instance was started on loopback port 17832
for Claude's native Qt HTTP tests. It exits automatically after 900 seconds. All state is
synthetic, and the B transcript is deliberately not a legal completed replay. These results
verify HTTP/service wiring, not PostgreSQL concurrency, persistence or positive replay legality.
See `../tests/codex/ab-smoke/README.md` for bounded startup and scope.

Claude ran `tests/codex/ab-smoke/check-native.cmd` against the fresh Windows host. Codex
read the saved Qt 6.5.1 log and host HTTP requests: 4 QtTest totals passed, 0 failed,
0 skipped, 2925 ms; `../build-codex-core/ab-loopback-native-tests.txt`. Both the A transaction
flow and B token-fencing negative pipeline passed. The fixture was then deliberately stopped.
This is C++ to actual Nest/service HTTP wiring with simulated storage, not PostgreSQL or a
positive independently verified P2P win.
