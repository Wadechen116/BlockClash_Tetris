# Native worker to Nest A/B wire fixture

This fixture runs the **actual compiled Nest controllers, business services, guards and
HTTP parser** against explicitly simulated SQL providers. It installs/connects no database.
It checks the native HTTP contract, not PostgreSQL persistence, lock behavior or production
deployment. All accounts, balances and transcripts here are synthetic test data.

Build the current backend with `npm --prefix backend run build`, then start from the repo root:

```sh
node tests/codex/ab-smoke/host.cjs
node tests/codex/ab-smoke/check-http.cjs
```

Windows equivalents: `tests\codex\ab-smoke\start.cmd` and `check.cmd` in separate terminals.
Compiled backend dependencies must already be installed. No credentials/database are provisioned.
Unset `DATABASE_URL` and `TEST_DATABASE_URL`; production mode is rejected. Bind is always
127.0.0.1. Default port 17832 (`BC_AB_SMOKE_PORT`), default lifetime 900 seconds
(`BC_AB_SMOKE_TTL_SECONDS`, bounded 30–1800). Ctrl+C closes the host; it also exits automatically.

Internal Bearer test key: `ab-smoke-worker-key-not-for-production-20261202` (public test value).
The host enables both experimental backend flags inside its isolated process. It does not
enable flags in a real backend/worker deployment. For native tests use this base URL and key;
never substitute a production address or key into this fixture.

Online fixture players are `11111111-1111-4111-8111-111111111111` and
`22222222-2222-4222-8222-222222222222`. Both start with 500 synthetic coins and 100 of each
supported item SKU. Use fresh UUID match/use/worker IDs on each run. The online routes support
reserve, commit, release, exact replay and reconciliation through the real OnlineService.

The lease fixture seeds synthetic pending match `p2p-wire-smoke-0001`. Claims, renewal,
relinquishment and rejection exercise the real P2P service/lease logic. Its synthetic transcript
does **not** establish a legal completed game or positive independent replay verification.
A real replay verifier should reject an invalid synthetic transcript; never report such a
negative pipeline check as a verified winning game. A separately exported valid signed replay
artifact is required before testing positive replay finalization.

The reproducible positive V3 replay and optional real registration/ticket/submission
path are now in [p2p-positive](../p2p-positive/README.md). They use separate, short-lived
hosts. The default fixture described here keeps its original negative transcript.

Authenticated `GET /fixture/state` exposes detached synthetic state for test assertions and
excludes claim tokens. There are no seed/reset routes or real purchase/account endpoints.
Restarting the host discards all simulated state. The checks intentionally mutate only this
in-memory fixture and must not be pointed at a real service.

Claude's opt-in native `tst_nest_live_ab` target can be run with `check-native.cmd` after it
is built in `build-claude-server-win`. The wrapper sets Qt 6.5.1 paths, both fixed fixture
players, `item_slow`, and the B negative pipeline. It writes QtTest evidence to
`build-codex-core/ab-loopback-native-tests.txt`. Run it on a fresh host: the negative reject
case finalizes the one synthetic B match. The script does not build or start any service.
