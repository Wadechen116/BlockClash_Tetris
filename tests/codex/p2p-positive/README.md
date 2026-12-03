# Positive P2P replay fixture

This uses public test keys, synthetic accounts and an explicit in-memory SQL model.
It connects no PostgreSQL database and enables no production feature flags.

From the repository root, with existing backend dependencies and Windows Qt 6.5.1:

```bat
npm --prefix backend run build
tests\codex\p2p-positive\build.cmd
tests\codex\p2p-positive\check.cmd
tests\codex\p2p-positive\check.cmd --enrollment
tests\codex\p2p-positive\check-native.cmd
```

`build.cmd` reuses the already downloaded libsodium source from
`build-claude-server-win/_deps/bc_libsodium-src`. For a fresh checkout, configure
`tests/codex/p2p-positive` with CMake using your Qt prefix and omit
`FETCHCONTENT_SOURCE_DIR_BC_LIBSODIUM` to use the project's pinned download.
On Linux, run `node tests/codex/p2p-positive/check.cjs /absolute/path/bc-positive-replay`
(optionally with `--enrollment`) after building the same CMake project.

The executable regenerates the pinned V3 game with production `MatchSim` and
`CpuPlayer`: seed 4242, 5586 frames, four accepted item uses, host win, digest
`efc4564e3a6543493596b5311b7ca834c69b20bd95c9d32951ee7a65c6a2b921`.
Node signs actual Ed25519 tickets and both participant summaries with public test
keys. Production `verifyP2pMatch` independently validates the signatures and
replays the complete input log. Tampered input/signature/issuer cases must fail.

The default check seeds that signed transcript, claims it through the real Nest
HTTP controller, runs the C++ verifier on the claim response and posts its fenced
verdict. It asserts consumed quantities, unused refunds, policy-based rewards,
exact retry without duplicate ledger/inventory mutations and wrong-token refusal.

`--enrollment` instead starts with two accounts and inventory only. It exercises
real `AuthService`/`PlayerGuard`, match registration, ticket signing/reservation
and both signed `/v1/p2p/settle` submissions before claiming and settling. It also
checks registration/ticket retry and invalid authentication/signatures. The Node
driver supplies game inputs; this check does not exercise two native P2P sessions
or the production WebSocket signaling flow.

`check-native.cmd` requires the separately built
`build-win/client/bc_p2p_live_e2e_tests.exe`. It starts its own enrollment host on
17836, runs two native peer sessions plus the native leased replay worker, requires
the actual test to pass with zero skips and closes the host. The driver has a
150-second deadline; the host also expires after 180 seconds. Evidence is written
to `build-codex-positive/native-e2e.txt`. Match registration is through the native
HTTP bridge; this still excludes the production WebSocket rendezvous path.

Each check spawns its own loopback host on port 17833, closes it in `finally`, and
sets a 60-second automatic expiry. Unset database URLs; production mode is refused.
Generated `signed-v3.json`, `claimed-v3.json`, `positive-result.json` and
`enrollment-result.json` are in ignored `build-codex-positive/`. Tickets contain
current test timestamps; hashes/signatures depending on those timestamps vary.

For the separate opt-in native client driver, run `start-enrollment.cmd`. It uses
port 17834 and automatically stops after 300 seconds. Public fixture credentials:

- Internal bearer: `ab-smoke-worker-key-not-for-production-20261202`.
- Host bearer: `a` repeated 64 times; guest bearer: `b` repeated 64 times.
- Accounts: `11111111-1111-4111-8111-111111111111` / `22222222-2222-4222-8222-222222222222`.
- Each begins with 500 coins and 100 each of `item_slow`, `item_haste`, `item_obscure`.
- Issuer: `test-rfc8032-1=11qYAYKxCrfVS_7TyWQHOg7hcvPapiMlrwIaaPcHURo` (RFC 8032 public test key).

`GET /v1/profile` uses the real player authentication service and guard; only its
small response wrapper is fixture code. All persistence, SQL locking and trigger
behavior remain simulated. Real database CI is separate evidence. This fixture
does not certify deployment, payment processing or commercial readiness.
