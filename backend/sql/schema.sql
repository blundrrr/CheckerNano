CREATE TABLE IF NOT EXISTS devices (
    address       TEXT           PRIMARY KEY,
    device_id     TEXT,
    active        BOOLEAN        NOT NULL DEFAULT TRUE,
    sol_balance   NUMERIC(24,9)  NOT NULL DEFAULT 0,
    usd_balance   NUMERIC(24,6)  NOT NULL DEFAULT 0,
    assets        JSONB          NOT NULL DEFAULT '[]'::jsonb,
    last_seen     TIMESTAMPTZ    NOT NULL DEFAULT now(),
    created_at    TIMESTAMPTZ    NOT NULL DEFAULT now(),
    updated_at    TIMESTAMPTZ    NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS idx_devices_active ON devices (active) WHERE active;

CREATE TABLE IF NOT EXISTS transactions (
    address        TEXT        NOT NULL REFERENCES devices(address) ON DELETE CASCADE,
    signature      TEXT        NOT NULL,
    type           TEXT,
    ts             BIGINT      NOT NULL,
    fee            BIGINT,
    sol_change     BIGINT      NOT NULL DEFAULT 0,
    token_changes  JSONB       NOT NULL DEFAULT '[]'::jsonb,
    created_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (address, signature)
);
CREATE INDEX IF NOT EXISTS idx_tx_address_ts ON transactions (address, ts DESC);
