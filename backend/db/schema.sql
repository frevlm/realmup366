-- The whole schema. It sets up a new database, and brings one made by an earlier
-- release to the same shape, dropping what this release no longer uses.
DROP TABLE IF EXISTS report_events, questions, sections, reports, system_stats, sync_runs CASCADE;
DROP FUNCTION IF EXISTS ensure_up366_binding_user() CASCADE;
DROP TABLE IF EXISTS up366_users CASCADE;

CREATE TABLE IF NOT EXISTS app_accounts (
    id            BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    username      TEXT NOT NULL UNIQUE CHECK (username ~ '^[a-z0-9_]{3,32}$'),
    password_hash TEXT NOT NULL,
    is_admin      BOOLEAN NOT NULL DEFAULT FALSE,
    disabled      BOOLEAN NOT NULL DEFAULT FALSE
);
-- Accounts from the UP366-only sign-in preview have no password and cannot sign in.
DELETE FROM app_accounts WHERE username IS NULL OR password_hash IS NULL;
ALTER TABLE app_accounts
    DROP CONSTRAINT IF EXISTS app_accounts_local_credentials,
    DROP CONSTRAINT IF EXISTS app_accounts_admin_enabled,
    ALTER COLUMN username SET NOT NULL,
    ALTER COLUMN password_hash SET NOT NULL;

CREATE TABLE IF NOT EXISTS app_sessions (
    token_hash TEXT PRIMARY KEY,
    account_id BIGINT NOT NULL REFERENCES app_accounts(id) ON DELETE CASCADE,
    expires_at TIMESTAMPTZ NOT NULL DEFAULT (now() + interval '7 days')
);
CREATE INDEX IF NOT EXISTS idx_app_sessions_account_id ON app_sessions (account_id);
CREATE INDEX IF NOT EXISTS idx_app_sessions_expires_at ON app_sessions (expires_at);

-- The UP366 student session cookie, encrypted for its account and UID.
CREATE TABLE IF NOT EXISTS up366_bindings (
    up366_uid    BIGINT PRIMARY KEY CHECK (up366_uid > 0),
    account_id   BIGINT NOT NULL REFERENCES app_accounts(id) ON DELETE CASCADE,
    up366_cookie TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_up366_bindings_account_id ON up366_bindings (account_id, up366_uid);
-- Drop the version prefix; cookies sealed by the first single-binding release need a new binding.
DELETE FROM up366_bindings WHERE up366_cookie NOT LIKE 'v2:%';
UPDATE up366_bindings SET up366_cookie = substr(up366_cookie, 4);

-- A homework report pulled from UP366, as one JSON document, kept for a week.
CREATE TABLE reports (
    id         BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    account_id BIGINT NOT NULL REFERENCES app_accounts(id) ON DELETE CASCADE,
    cache_key  TEXT NOT NULL,
    body       JSONB NOT NULL,
    expires_at TIMESTAMPTZ NOT NULL DEFAULT (now() + interval '7 days'),
    UNIQUE (account_id, cache_key)
);
