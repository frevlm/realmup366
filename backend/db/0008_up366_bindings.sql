CREATE TABLE up366_bindings (
    up366_uid BIGINT PRIMARY KEY CHECK (up366_uid > 0),
    account_id BIGINT NOT NULL REFERENCES app_accounts(id) ON DELETE CASCADE,
    up366_cookie TEXT NOT NULL
);
CREATE INDEX idx_up366_bindings_account_id ON up366_bindings (account_id, up366_uid);

INSERT INTO up366_bindings (up366_uid, account_id, up366_cookie)
SELECT up366_uid, id, up366_cookie
FROM app_accounts
WHERE username IS NOT NULL AND up366_uid IS NOT NULL;

-- The preview could issue sessions through UP366 for any previously bound account.
DELETE FROM app_sessions s USING app_accounts a
WHERE s.account_id = a.id AND a.up366_uid IS NOT NULL;

UPDATE reports r
SET source_key = 'up366-cache:binding:' || b.account_id || ':' || b.up366_uid || ':' ||
    substr(r.source_key, length('up366-cache:account:' || b.account_id || ':') + 1)
FROM up366_bindings b
WHERE r.account_id = b.account_id
  AND r.source_key LIKE 'up366-cache:account:' || b.account_id || ':%';

ALTER TABLE app_accounts
    DROP CONSTRAINT app_accounts_identity,
    DROP COLUMN up366_uid,
    DROP COLUMN up366_cookie;
