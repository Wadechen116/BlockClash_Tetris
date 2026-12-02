CREATE TABLE p2p_verifier_jobs (
  match_id varchar(128) PRIMARY KEY REFERENCES p2p_matches(match_id),
  attempt integer NOT NULL DEFAULT 0 CHECK (attempt BETWEEN 0 AND 8),
  next_attempt_at timestamptz NOT NULL DEFAULT clock_timestamp(),
  quarantined boolean NOT NULL DEFAULT false,
  worker_id uuid,
  claim_request_id uuid,
  claim_token_hash char(64),
  lease_until timestamptz,
  terminal_worker_id uuid,
  terminal_token_hash char(64),
  CHECK ((worker_id IS NULL AND claim_request_id IS NULL AND claim_token_hash IS NULL AND lease_until IS NULL)
      OR (worker_id IS NOT NULL AND claim_request_id IS NOT NULL AND claim_token_hash IS NOT NULL AND lease_until IS NOT NULL)),
  CHECK ((terminal_worker_id IS NULL)=(terminal_token_hash IS NULL))
);
CREATE INDEX p2p_verifier_jobs_worker_idx ON p2p_verifier_jobs(worker_id) WHERE worker_id IS NOT NULL;
CREATE INDEX p2p_verifier_jobs_due_idx ON p2p_verifier_jobs(next_attempt_at,match_id) WHERE NOT quarantined;

-- Exact uncertain-retry responses contain the secret claim token and transcript. They are
-- internal-only records, never public state/logs. Restrict runtime/backup access accordingly.
CREATE TABLE p2p_verifier_claim_requests (
  request_id uuid PRIMARY KEY,
  worker_id uuid NOT NULL,
  match_id varchar(128) REFERENCES p2p_matches(match_id),
  response jsonb NOT NULL CHECK (jsonb_typeof(response->'matches')='array'
    AND jsonb_array_length(response->'matches') BETWEEN 0 AND 1),
  created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
  retain_until timestamptz NOT NULL DEFAULT clock_timestamp()+interval '24 hours'
);
CREATE INDEX p2p_verifier_claim_retention_idx ON p2p_verifier_claim_requests(retain_until);

CREATE TABLE p2p_verifier_relinquishments (
  token_hash char(64) PRIMARY KEY,
  match_id varchar(128) NOT NULL REFERENCES p2p_matches(match_id),
  worker_id uuid NOT NULL,
  reason varchar(32) NOT NULL CHECK (reason IN ('transient_failure','shutdown','unsupported_worker')),
  response jsonb NOT NULL,
  created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
  retain_until timestamptz NOT NULL DEFAULT clock_timestamp()+interval '24 hours'
);
CREATE INDEX p2p_verifier_relinquish_retention_idx ON p2p_verifier_relinquishments(retain_until);
