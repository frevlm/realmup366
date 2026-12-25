CREATE TABLE app_accounts (
    id BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    username TEXT NOT NULL UNIQUE CHECK (username ~ '^[a-z0-9_]{3,32}$'),
    password_hash TEXT NOT NULL,
    up366_uid BIGINT UNIQUE CHECK (up366_uid > 0),
    up366_cookie TEXT,
    CHECK ((up366_uid IS NULL) = (up366_cookie IS NULL))
);

CREATE TABLE app_sessions (
    token_hash TEXT PRIMARY KEY,
    account_id BIGINT NOT NULL REFERENCES app_accounts(id) ON DELETE CASCADE,
    expires_at TIMESTAMPTZ NOT NULL DEFAULT (now() + interval '7 days')
);
CREATE INDEX idx_app_sessions_expires_at ON app_sessions (expires_at);

ALTER TABLE reports
    ADD COLUMN account_id BIGINT REFERENCES app_accounts(id) ON DELETE CASCADE,
    ADD CONSTRAINT account_reports_expire CHECK (account_id IS NULL OR cache_expires_at IS NOT NULL);
CREATE INDEX idx_reports_account_id ON reports (account_id) WHERE account_id IS NOT NULL;
