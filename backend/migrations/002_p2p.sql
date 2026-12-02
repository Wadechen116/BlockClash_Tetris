CREATE TABLE p2p_matches (
  match_id varchar(128) PRIMARY KEY,
  p2p_code varchar(16) NOT NULL UNIQUE,
  registration jsonb NOT NULL,
  seed varchar(20) NOT NULL,
  rules_version varchar(64) NOT NULL,
  state varchar(32) NOT NULL DEFAULT 'registered' CHECK (state IN ('registered','ready','pending_peer','pending_verification','settled','rejected','expired')),
  summary jsonb,
  summary_hash char(64),
  input_log_hash char(64),
  input_log jsonb,
  ready_at timestamptz,
  start_deadline timestamptz,
  expires_at timestamptz NOT NULL DEFAULT now()+interval '1800 seconds',
  terminal_request jsonb,
  terminal_response jsonb,
  created_at timestamptz NOT NULL DEFAULT now(),
  finalized_at timestamptz
);
CREATE INDEX p2p_expiry_idx ON p2p_matches(expires_at) WHERE finalized_at IS NULL;
CREATE INDEX p2p_start_deadline_idx ON p2p_matches(start_deadline) WHERE state='registered' AND finalized_at IS NULL;
CREATE INDEX p2p_verification_idx ON p2p_matches(created_at) WHERE state='pending_verification';
CREATE TABLE p2p_match_players (
  match_id varchar(128) NOT NULL REFERENCES p2p_matches(match_id),
  player_id uuid NOT NULL REFERENCES accounts(id),
  slot integer NOT NULL CHECK (slot IN (0,1)),
  session_pub_key char(43) NOT NULL,
  PRIMARY KEY(match_id,player_id),
  UNIQUE(match_id,slot)
);
CREATE TABLE p2p_tickets (
  match_id varchar(128) NOT NULL,
  player_id uuid NOT NULL,
  request_id varchar(128) NOT NULL,
  request jsonb NOT NULL,
  ticket_id varchar(128) NOT NULL UNIQUE,
  signed_ticket jsonb NOT NULL,
  response jsonb NOT NULL,
  created_at timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY(match_id,player_id),
  UNIQUE(player_id,request_id),
  FOREIGN KEY(match_id,player_id) REFERENCES p2p_match_players(match_id,player_id)
);
CREATE TABLE p2p_reservations (
  match_id varchar(128) NOT NULL,
  player_id uuid NOT NULL,
  slot integer NOT NULL CHECK (slot BETWEEN 0 AND 7),
  sku varchar(64) NOT NULL REFERENCES catalog(sku),
  uses integer NOT NULL CHECK (uses BETWEEN 1 AND 99),
  consumed integer CHECK (consumed BETWEEN 0 AND uses),
  finalized_at timestamptz,
  PRIMARY KEY(match_id,player_id,slot),
  FOREIGN KEY(match_id,player_id) REFERENCES p2p_tickets(match_id,player_id)
);
CREATE INDEX p2p_reserved_inventory_idx ON p2p_reservations(player_id,sku) WHERE finalized_at IS NULL;
CREATE TABLE p2p_submissions (
  match_id varchar(128) NOT NULL,
  player_id uuid NOT NULL,
  summary_hash char(64) NOT NULL,
  session_sig varchar(86) NOT NULL,
  created_at timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY(match_id,player_id),
  FOREIGN KEY(match_id,player_id) REFERENCES p2p_match_players(match_id,player_id)
);
