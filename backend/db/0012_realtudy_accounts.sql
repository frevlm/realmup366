-- Accounts now come from realtudy (study.revlm.com): people sign in there and are sent back. The
-- accounts made here before are deleted, with their sessions, UP366 bindings and cached reports.
DELETE FROM app_accounts;
ALTER TABLE app_accounts
    ADD COLUMN realtudy_id BIGINT NOT NULL UNIQUE,
    DROP COLUMN password_hash,
    DROP CONSTRAINT app_accounts_username_check;

-- Assignments whose wrong answers have gone to realtudy.
CREATE TABLE realtudy_pushed (
    up366_uid     BIGINT NOT NULL REFERENCES up366_bindings (up366_uid) ON DELETE CASCADE,
    study_task_id TEXT NOT NULL,
    PRIMARY KEY (up366_uid, study_task_id)
);
