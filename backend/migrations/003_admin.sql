CREATE TABLE admin_audit (
  id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  actor varchar(32) NOT NULL CHECK (actor ~ '^key:[0-9a-f]{16}$'),
  action varchar(48) NOT NULL CHECK (action IN ('catalog.create', 'catalog.update')),
  target varchar(64) NOT NULL CHECK (char_length(target) BETWEEN 1 AND 64),
  details jsonb NOT NULL CHECK (jsonb_typeof(details) = 'object'),
  created_at timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX admin_audit_target_idx ON admin_audit(target, id DESC);
CREATE INDEX purchases_admin_page_idx ON purchases(created_at DESC, player_id, purchase_id);
CREATE INDEX purchases_player_page_idx ON purchases(player_id, created_at DESC, purchase_id);

-- Ordinary SQL mutation of existing audit records is forbidden, including TRUNCATE.
-- A database owner/superuser can disable triggers; use a restricted runtime role and backups.
CREATE FUNCTION reject_admin_audit_mutation() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  RAISE EXCEPTION 'admin_audit is append-only' USING ERRCODE = '42501';
END;
$$;
CREATE TRIGGER admin_audit_no_update_delete
  BEFORE UPDATE OR DELETE ON admin_audit FOR EACH ROW EXECUTE FUNCTION reject_admin_audit_mutation();
CREATE TRIGGER admin_audit_no_truncate
  BEFORE TRUNCATE ON admin_audit FOR EACH STATEMENT EXECUTE FUNCTION reject_admin_audit_mutation();
