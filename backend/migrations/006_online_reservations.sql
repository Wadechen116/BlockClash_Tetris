CREATE TABLE online_matches (
  match_id uuid PRIMARY KEY,
  worker_id uuid NOT NULL,
  rules_version varchar(64) NOT NULL,
  request jsonb NOT NULL,
  reserve_response jsonb NOT NULL DEFAULT '{}'::jsonb,
  state varchar(16) NOT NULL DEFAULT 'reserved' CHECK (state IN ('reserved','settled','released','expired')),
  expires_at timestamptz NOT NULL DEFAULT clock_timestamp()+interval '1800 seconds',
  terminal_request jsonb,
  terminal_response jsonb,
  created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
  finalized_at timestamptz,
  CHECK ((state='reserved' AND finalized_at IS NULL AND terminal_response IS NULL)
    OR (state<>'reserved' AND finalized_at IS NOT NULL AND terminal_response IS NOT NULL))
);
CREATE INDEX online_match_expiry_idx ON online_matches(expires_at,match_id) WHERE state='reserved';
CREATE TABLE online_match_players (
  match_id uuid NOT NULL REFERENCES online_matches(match_id),
  player_id uuid NOT NULL REFERENCES accounts(id),
  team integer NOT NULL CHECK (team IN (0,1)),
  player_order integer NOT NULL CHECK (player_order BETWEEN 0 AND 9),
  PRIMARY KEY(match_id,player_id),
  UNIQUE(match_id,player_order)
);
CREATE TABLE online_reservations (
  match_id uuid NOT NULL,
  player_id uuid NOT NULL,
  slot integer NOT NULL CHECK (slot BETWEEN 0 AND 7),
  sku varchar(64) NOT NULL REFERENCES catalog(sku),
  uses integer NOT NULL CHECK (uses BETWEEN 1 AND 99),
  consumed integer CHECK (consumed BETWEEN 0 AND uses),
  finalized_at timestamptz,
  PRIMARY KEY(match_id,player_id,slot),
  UNIQUE(match_id,player_id,sku),
  FOREIGN KEY(match_id,player_id) REFERENCES online_match_players(match_id,player_id),
  CHECK ((finalized_at IS NULL AND consumed IS NULL) OR (finalized_at IS NOT NULL AND consumed IS NOT NULL))
);
CREATE INDEX online_reserved_inventory_idx ON online_reservations(player_id,sku) WHERE finalized_at IS NULL;
-- UUID aliases in legacy text workflows must participate in the same identity check.
CREATE INDEX online_collision_legacy_settlement_idx ON match_settlements(lower(match_id));
CREATE INDEX online_collision_p2p_idx ON p2p_matches(lower(match_id));
CREATE INDEX online_collision_item_use_idx ON item_consumptions(lower(context->>'matchId'));
