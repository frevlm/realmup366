ALTER TABLE app_accounts
    ADD COLUMN is_admin BOOLEAN NOT NULL DEFAULT FALSE,
    ADD COLUMN disabled BOOLEAN NOT NULL DEFAULT FALSE,
    ADD CONSTRAINT app_accounts_admin_enabled CHECK (NOT is_admin OR NOT disabled);

CREATE INDEX idx_app_sessions_account_id ON app_sessions (account_id);
