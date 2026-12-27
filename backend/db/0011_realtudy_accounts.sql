-- Accounts now live in realtudy (study.revlm.com). app_sessions only remembers a realtudy
-- session for a few minutes, and local names mirror realtudy's.
ALTER TABLE app_accounts
    ADD COLUMN realtudy_id BIGINT UNIQUE,
    DROP CONSTRAINT app_accounts_local_credentials,
    DROP CONSTRAINT app_accounts_username_check;
DELETE FROM app_sessions;

-- Assignments whose wrong answers have gone to realtudy.
CREATE TABLE realtudy_pushed (
    up366_uid BIGINT NOT NULL REFERENCES up366_users (up366_uid) ON DELETE CASCADE,
    study_task_id TEXT NOT NULL,
    PRIMARY KEY (up366_uid, study_task_id)
);
