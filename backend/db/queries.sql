-- name: ping :one
SELECT 1 AS "ok!";

-- name: delete_expired :exec
WITH sessions AS (DELETE FROM app_sessions WHERE expires_at <= now())
DELETE FROM reports WHERE expires_at <= now();

-- name: realtudy_account :one
INSERT INTO app_accounts (realtudy_id, username) VALUES (:realtudy_id, :username)
ON CONFLICT (realtudy_id) DO UPDATE SET username = EXCLUDED.username
RETURNING id, username, is_admin, disabled;

-- name: create_session :exec
INSERT INTO app_sessions (token_hash, account_id) VALUES (:token_hash, :account_id);

-- name: session_account :opt
SELECT a.id, a.username, a.is_admin
FROM app_sessions s
JOIN app_accounts a ON a.id = s.account_id
WHERE s.token_hash = :token_hash AND s.expires_at > now() AND NOT a.disabled;

-- name: delete_session :exec
DELETE FROM app_sessions WHERE token_hash = :token_hash;

-- name: delete_account_sessions :exec
DELETE FROM app_sessions WHERE account_id = :account_id;

-- name: list_accounts :many
SELECT a.id, a.username, a.is_admin, a.disabled,
       (SELECT count(*) FROM up366_bindings b WHERE b.account_id = a.id) AS "binding_count!"
FROM app_accounts a
WHERE strpos(lower(a.username), lower(:search::text)) > 0
ORDER BY a.id DESC
LIMIT :limit OFFSET :offset;

-- name: set_admin :exec
UPDATE app_accounts SET is_admin = :is_admin WHERE id = :id;

-- name: set_admin_by_username :exec
UPDATE app_accounts SET is_admin = true WHERE username = :username AND NOT disabled;

-- name: set_disabled :exec
UPDATE app_accounts SET disabled = :disabled WHERE id = :id;

-- name: bound_up366_uids :many
SELECT up366_uid FROM up366_bindings WHERE account_id = :account_id ORDER BY up366_uid;

-- name: bound_cookie :opt
SELECT up366_cookie FROM up366_bindings WHERE account_id = :account_id AND up366_uid = :up366_uid;

-- name: upsert_up366_binding :opt
INSERT INTO up366_bindings (up366_uid, account_id, up366_cookie)
VALUES (:up366_uid, :account_id, :up366_cookie)
ON CONFLICT (up366_uid) DO UPDATE SET up366_cookie = EXCLUDED.up366_cookie
WHERE up366_bindings.account_id = EXCLUDED.account_id
RETURNING up366_uid;

-- name: cached_report_id :opt
SELECT id FROM reports WHERE account_id = :account_id AND cache_key = :cache_key AND expires_at > now();

-- name: save_report :one
INSERT INTO reports (account_id, cache_key, body)
VALUES (:account_id, :cache_key, :body)
ON CONFLICT (account_id, cache_key) DO UPDATE SET body = EXCLUDED.body, expires_at = EXCLUDED.expires_at
RETURNING id;

-- name: report_body :opt
SELECT body FROM reports WHERE id = :id AND account_id = :account_id AND expires_at > now();

-- name: realtudy_bindings :many
SELECT b.account_id, a.realtudy_id, b.up366_uid
FROM up366_bindings b JOIN app_accounts a ON a.id = b.account_id
WHERE NOT a.disabled;

-- name: was_pushed :opt
SELECT up366_uid FROM realtudy_pushed WHERE up366_uid = :up366_uid AND study_task_id = :study_task_id;

-- name: mark_pushed :exec
INSERT INTO realtudy_pushed (up366_uid, study_task_id) VALUES (:up366_uid, :study_task_id)
ON CONFLICT DO NOTHING;

-- name: cached_body :opt
SELECT body FROM reports WHERE account_id = :account_id AND cache_key = :cache_key AND expires_at > now();

-- name: delete_cached :exec
DELETE FROM reports WHERE account_id = :account_id AND starts_with(cache_key, :prefix::text);
