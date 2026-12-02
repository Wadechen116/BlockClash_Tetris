# Transaction recovery and inventory reconciliation

This source milestone implements the first four priorities from Claude's
[`PAYMENT_REVIEW.md`](../docs/review/PAYMENT_REVIEW.md). PostgreSQL setup and real
payments remain deferred. These changes do not enable a payment provider.

## Safe retries

`Database.transaction` uses at most three attempts for PostgreSQL `40P01`
(deadlock), `40001` (serialization failure), and `55P03` (lock contention).
Each retry requires an acknowledged `ROLLBACK`; the connection is released
before randomized backoff. Unknown COMMIT outcomes, failed rollbacks,
business `ApiError`s, and other SQLSTATEs are not automatically replayed.
A COMMIT response whose command is ROLLBACK is treated as failure.

Callbacks must await every query, propagate SQL errors, and perform external
I/O only through their supplied SQL connection. Do not send notifications,
HTTP requests, or file writes inside a transaction callback. Compute stable
request IDs before invoking it. Pure calculation and signing may be repeated
after rollback; no result should escape before commit succeeds.

Exhausted contention returns HTTP 503, `error.code=transaction_busy`, and
`Retry-After: 1`. A client retry must preserve its original `purchaseId`,
`useId`, or match/verdict identifier and body. A connection timeout or lost
response is not proof of failure: retrieve/retry using the same idempotency
key instead of inventing a new purchase. Retried purchases return the original
saved profile snapshot; refresh the current profile separately.

Each attempt retains a 5-second lock timeout and 10-second per-statement
timeout. Retries therefore increase the possible request duration; ingress
and C++ worker timeouts need to account for multiple attempts, or preserve
the same request identifier when retrying a timed-out request. The statement
timeout is not an overall transaction deadline. Logs contain bounded
SQLSTATE, attempt, and phase fields, without SQL, parameters, or error text.

## Expired P2P reservations

Each match's refund and finalization remain one atomic transaction. A failure
is logged independently and does not abort the rest of the sweep. Sweep-only
locking takes a nonblocking match advisory lock, then a match row lock with
`SKIP LOCKED`, then account locks in the existing order. This avoids reversing
the settlement lock order.

The sweep handles up to 50 candidates with a soft 25-second budget and a
keyset cursor that wraps. Failed or busy candidates remain pending and are
retried on later passes. Cursor timestamps retain PostgreSQL microseconds as
text rather than round-tripping through JavaScript's millisecond Date values.
The budget does not interrupt an active refund transaction. The current cursor
is process-local, so restarts and additional workers may revisit candidates;
database locks and terminal state checks prevent duplicate finalization.

## Inventory journal and operator reconciliation

Migration 004 must run transactionally through the migration runner. It locks
inventory during cutover, records an explicit baseline for existing rows,
and installs triggers for subsequent INSERT/UPDATE/DELETE changes. Historical
pre-migration events are not reconstructed. Purchases, consumption, guest
grants, P2P reservations, and refunds add journal entries in the same transaction
as the inventory mutation. Application context describes normal operations;
unannotated SQL still receives a database-operation and transaction reference.
Invalid annotations fail the mutation instead of silently dropping its audit.

Currency and inventory ledgers reject UPDATE/DELETE/TRUNCATE. Inventory key
rewrites and TRUNCATE are rejected; use journaled operations instead. These
guards do not protect against a database owner or superuser disabling triggers.
Deploy with a separate non-owner runtime role and explicit privileges; role
provisioning is still deferred with database setup.

After configuring PostgreSQL, an operator can run:

```sh
npx tsx scripts/reconcile-ledger.ts
```

The script uses a REPEATABLE READ READ ONLY transaction to check inventory
totals and chains, currency totals and chains, and purchase debits. It reports
total issue counts with bounded samples, performs no repairs, and exits 0 for
clean checks, 1 for discrepancies, or 2 for execution/configuration failure.
This is an operator command, not a public endpoint or a scheduled production
job. A trigger test or concurrency claim requires the opt-in PostgreSQL suites
with `TEST_DATABASE_URL`; mock tests alone do not establish database behavior.

## Remaining cross-service recovery work

Ordinary online item consumption still debits immediately. A worker crash or
an effect becoming illegal between debit and application needs the proposed
online match reserve/commit/release contract and durable application recovery.
The current implementation must not be described as exactly-once gameplay
delivery. P2P replay-verification polling also still returns the first pending
transcript without a lease or cursor; an unverifiable head entry can delay later
entries. These require separate coordinated C++/backend contract work and are
not closed by the expiry-sweep or SQL retry tests in this milestone.
