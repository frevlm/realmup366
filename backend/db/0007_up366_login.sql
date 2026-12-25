ALTER TABLE app_accounts
    ALTER COLUMN username DROP NOT NULL,
    ALTER COLUMN password_hash DROP NOT NULL,
    ADD CONSTRAINT app_accounts_local_credentials CHECK ((username IS NULL) = (password_hash IS NULL)),
    ADD CONSTRAINT app_accounts_identity CHECK (username IS NOT NULL OR up366_uid IS NOT NULL);
