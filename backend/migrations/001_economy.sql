CREATE TABLE IF NOT EXISTS schema_migrations (
  version integer PRIMARY KEY,
  applied_at timestamptz NOT NULL DEFAULT now()
);

CREATE TABLE accounts (
  id uuid PRIMARY KEY,
  name varchar(96) NOT NULL,
  coins bigint NOT NULL DEFAULT 0 CHECK (coins BETWEEN 0 AND 1000000000),
  gems bigint NOT NULL DEFAULT 0 CHECK (gems BETWEEN 0 AND 1000000000),
  mmr integer NOT NULL DEFAULT 1000,
  theme varchar(64) NOT NULL DEFAULT 'neon',
  skin varchar(64) NOT NULL DEFAULT 'default',
  created_at timestamptz NOT NULL DEFAULT now()
);
CREATE TABLE sessions (
  token_hash char(64) PRIMARY KEY,
  player_id uuid NOT NULL REFERENCES accounts(id),
  expires_at timestamptz NOT NULL,
  created_at timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX sessions_player_idx ON sessions(player_id);
CREATE INDEX sessions_expiry_idx ON sessions(expires_at);

CREATE TABLE catalog (
  sku varchar(64) PRIMARY KEY,
  name varchar(96) NOT NULL,
  kind varchar(16) NOT NULL CHECK (kind IN ('theme','skin','effect','item')),
  price bigint NOT NULL CHECK (price BETWEEN 1 AND 10000000),
  currency varchar(8) NOT NULL CHECK (currency IN ('coins','gems')),
  stackable boolean NOT NULL DEFAULT false,
  description text NOT NULL DEFAULT '',
  active boolean NOT NULL DEFAULT true,
  version integer NOT NULL DEFAULT 1
);
CREATE TABLE inventory (
  player_id uuid NOT NULL REFERENCES accounts(id),
  sku varchar(64) NOT NULL REFERENCES catalog(sku),
  qty integer NOT NULL CHECK (qty BETWEEN 0 AND 1000000),
  PRIMARY KEY(player_id, sku)
);
CREATE TABLE purchases (
  player_id uuid NOT NULL REFERENCES accounts(id),
  purchase_id varchar(128) NOT NULL,
  sku varchar(64) NOT NULL REFERENCES catalog(sku),
  qty integer NOT NULL CHECK (qty BETWEEN 1 AND 99),
  unit_price bigint NOT NULL,
  currency varchar(8) NOT NULL,
  catalog_version integer NOT NULL,
  response jsonb NOT NULL,
  created_at timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY(player_id, purchase_id)
);
CREATE TABLE ledger (
  id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  player_id uuid NOT NULL REFERENCES accounts(id),
  currency varchar(8) NOT NULL CHECK (currency IN ('coins','gems')),
  delta bigint NOT NULL CHECK (delta <> 0),
  balance_after bigint NOT NULL CHECK (balance_after BETWEEN 0 AND 1000000000),
  reason varchar(32) NOT NULL,
  reference varchar(160) NOT NULL,
  created_at timestamptz NOT NULL DEFAULT now(),
  UNIQUE(player_id, currency, reason, reference)
);
CREATE TABLE item_consumptions (
  player_id uuid NOT NULL REFERENCES accounts(id),
  use_id varchar(128) NOT NULL,
  sku varchar(64) NOT NULL REFERENCES catalog(sku),
  context jsonb NOT NULL,
  response jsonb NOT NULL,
  created_at timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY(player_id, use_id)
);
CREATE TABLE match_settlements (
  match_id varchar(128) PRIMARY KEY,
  request jsonb NOT NULL,
  response jsonb NOT NULL,
  created_at timestamptz NOT NULL DEFAULT now()
);

INSERT INTO catalog(sku,name,kind,price,currency,stackable,description) VALUES
('neon','霓光競技場','theme',100,'coins',false,'青紫霓光棋盤主題。'),
('ocean','深海脈衝','theme',180,'coins',false,'沉靜海藍棋盤主題。'),
('sunset','落日熔金','theme',180,'coins',false,'暖橘與金色棋盤主題。'),
('item_haste','疾速核心','item',35,'coins',true,'讓對手方塊下落加速，效果由對戰規則版本決定。'),
('item_slow','緩降場','item',40,'coins',true,'暫時減緩自己的方塊下落，提升操作餘裕。'),
('item_obscure','迷霧屏障','item',45,'coins',true,'暫時遮蔽對手的下一個方塊預覽。');
