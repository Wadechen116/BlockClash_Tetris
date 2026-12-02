-- Establish an explicit inventory cutover baseline and journal every subsequent mutation.
-- Run inside the migration runner's transaction. ACCESS EXCLUSIVE prevents a concurrent
-- mutation from falling between the snapshot and trigger installation.
LOCK TABLE inventory IN ACCESS EXCLUSIVE MODE;
LOCK TABLE ledger IN SHARE ROW EXCLUSIVE MODE;

CREATE TABLE inventory_ledger (
  id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  player_id uuid NOT NULL REFERENCES accounts(id),
  sku varchar(64) NOT NULL REFERENCES catalog(sku),
  delta integer NOT NULL,
  qty_before integer NOT NULL CHECK (qty_before BETWEEN 0 AND 1000000),
  qty_after integer NOT NULL CHECK (qty_after BETWEEN 0 AND 1000000),
  operation varchar(16) NOT NULL CHECK (operation IN ('baseline','insert','update','delete')),
  reason varchar(48) NOT NULL CHECK (char_length(reason) BETWEEN 1 AND 48),
  reference varchar(160) NOT NULL CHECK (char_length(reference) BETWEEN 1 AND 160),
  details jsonb NOT NULL DEFAULT '{}'::jsonb CHECK (jsonb_typeof(details)='object'),
  transaction_id bigint NOT NULL DEFAULT txid_current(),
  database_actor name NOT NULL DEFAULT session_user,
  created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
  CHECK (delta=qty_after-qty_before),
  CHECK ((operation IN ('baseline','insert') AND qty_before=0)
      OR operation='update' OR (operation='delete' AND qty_after=0))
);
CREATE INDEX inventory_ledger_account_sku_idx ON inventory_ledger(player_id,sku,id);
CREATE INDEX inventory_ledger_reference_idx ON inventory_ledger(reason,reference,id);

-- A cutover baseline records the observed quantity, not reconstructed pre-migration events.
-- Include zero-quantity rows so their existence at the cutover is also explicit.
INSERT INTO inventory_ledger(player_id,sku,delta,qty_before,qty_after,operation,reason,reference,details)
SELECT player_id,sku,qty,0,qty,'baseline','migration_baseline','schema:4',
       '{"source":"migration","historicalEventsReconstructed":false}'::jsonb
FROM inventory ORDER BY player_id,sku;

CREATE FUNCTION reject_economy_ledger_mutation() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  RAISE EXCEPTION '% is append-only', TG_TABLE_NAME USING ERRCODE='42501';
END;
$$;
CREATE TRIGGER ledger_no_update_delete
  BEFORE UPDATE OR DELETE ON ledger FOR EACH STATEMENT EXECUTE FUNCTION reject_economy_ledger_mutation();
CREATE TRIGGER ledger_no_truncate
  BEFORE TRUNCATE ON ledger FOR EACH STATEMENT EXECUTE FUNCTION reject_economy_ledger_mutation();
CREATE TRIGGER inventory_ledger_no_update_delete
  BEFORE UPDATE OR DELETE ON inventory_ledger FOR EACH STATEMENT EXECUTE FUNCTION reject_economy_ledger_mutation();
CREATE TRIGGER inventory_ledger_no_truncate
  BEFORE TRUNCATE ON inventory_ledger FOR EACH STATEMENT EXECUTE FUNCTION reject_economy_ledger_mutation();

-- Inventory-ledger INSERTs are emitted only by an enclosing inventory trigger. This is an
-- additional accidental-write guard, not protection from an owner who can disable triggers.
CREATE FUNCTION reject_direct_inventory_ledger_insert() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  IF pg_trigger_depth() < 2 THEN
    RAISE EXCEPTION 'inventory_ledger entries are generated from inventory mutations' USING ERRCODE='42501';
  END IF;
  RETURN NEW;
END;
$$;
CREATE TRIGGER inventory_ledger_no_direct_insert
  BEFORE INSERT ON inventory_ledger FOR EACH ROW EXECUTE FUNCTION reject_direct_inventory_ledger_insert();

CREATE FUNCTION protect_inventory_identity() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  IF NEW.player_id IS DISTINCT FROM OLD.player_id OR NEW.sku IS DISTINCT FROM OLD.sku THEN
    RAISE EXCEPTION 'inventory identity is immutable; use a journaled delete and insert' USING ERRCODE='22023';
  END IF;
  RETURN NEW;
END;
$$;
CREATE TRIGGER inventory_identity_immutable
  BEFORE UPDATE ON inventory FOR EACH ROW EXECUTE FUNCTION protect_inventory_identity();
-- TRUNCATE would bypass row DELETE triggers; reject it rather than silently losing history.
CREATE TRIGGER inventory_no_truncate
  BEFORE TRUNCATE ON inventory FOR EACH STATEMENT EXECUTE FUNCTION reject_economy_ledger_mutation();

CREATE FUNCTION journal_inventory_mutation() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE
  previous_quantity integer;
  following_quantity integer;
  target_player uuid;
  target_sku varchar(64);
  context_json jsonb;
  context_raw text;
  event_reason text;
  event_reference text;
  event_details jsonb;
BEGIN
  IF TG_OP='INSERT' THEN
    previous_quantity := 0; following_quantity := NEW.qty;
    target_player := NEW.player_id; target_sku := NEW.sku;
  ELSIF TG_OP='DELETE' THEN
    previous_quantity := OLD.qty; following_quantity := 0;
    target_player := OLD.player_id; target_sku := OLD.sku;
  ELSE
    IF OLD.qty=NEW.qty THEN RETURN NEW; END IF;
    previous_quantity := OLD.qty; following_quantity := NEW.qty;
    target_player := NEW.player_id; target_sku := NEW.sku;
  END IF;

  context_raw := NULLIF(current_setting('tetris.inventory_context',true),'');
  IF context_raw IS NOT NULL THEN
    -- Invalid annotation fails the mutation; an audit failure must not become a silent skip.
    IF octet_length(context_raw)>8192 THEN
      RAISE EXCEPTION 'inventory journal context is too large' USING ERRCODE='22023';
    END IF;
    context_json := context_raw::jsonb;
    IF jsonb_typeof(context_json)<>'object'
       OR jsonb_typeof(context_json->'reason') IS DISTINCT FROM 'string'
       OR jsonb_typeof(context_json->'reference') IS DISTINCT FROM 'string'
       OR char_length(context_json->>'reason') NOT BETWEEN 1 AND 48
       OR char_length(context_json->>'reference') NOT BETWEEN 1 AND 160
       OR jsonb_typeof(context_json->'details') IS DISTINCT FROM 'object' THEN
      RAISE EXCEPTION 'inventory journal context is invalid' USING ERRCODE='22023';
    END IF;
    event_reason := context_json->>'reason';
    event_reference := context_json->>'reference';
    event_details := context_json->'details';
  ELSE
    -- This covers every other path, including P2P reservation/refund and direct SQL. Missing
    -- application annotations reduce semantic detail, but never omit the mutation itself.
    event_reason := 'inventory.' || lower(TG_OP);
    event_reference := 'tx:' || txid_current()::text;
    event_details := '{"source":"database_trigger","applicationContext":false}'::jsonb;
  END IF;
  INSERT INTO inventory_ledger(player_id,sku,delta,qty_before,qty_after,operation,reason,reference,details)
  VALUES(target_player,target_sku,following_quantity-previous_quantity,previous_quantity,
         following_quantity,lower(TG_OP),event_reason,event_reference,event_details);
  IF TG_OP='DELETE' THEN RETURN OLD; END IF;
  RETURN NEW;
END;
$$;
CREATE TRIGGER inventory_journal
  AFTER INSERT OR UPDATE OR DELETE ON inventory FOR EACH ROW EXECUTE FUNCTION journal_inventory_mutation();

REVOKE UPDATE, DELETE, TRUNCATE ON ledger, inventory_ledger FROM PUBLIC;
-- Production runtime role: SELECT/INSERT only on ledgers, USAGE on their identity sequences;
-- no ownership, DDL, TRIGGER or ability to change session_replication_role. Trigger functions
-- run with invoker rights. Grant these privileges explicitly to the deployment's role.
