-- name: report_by_id :opt
SELECT
    id, source_key, title, source_url, tags, notes,
    score, full_score, view_count, export_count, created_at, updated_at
FROM reports
WHERE id = :id AND account_id IS NOT DISTINCT FROM NULLIF(:account_id::bigint, 0)
  AND (cache_expires_at IS NULL OR cache_expires_at > now());

-- name: cached_report_id :opt
SELECT id
FROM reports
WHERE source_key = :source_key AND account_id = :account_id AND cache_expires_at > now();

-- name: delete_expired_assignment_cache :exec
DELETE FROM reports
WHERE cache_expires_at <= now();

-- name: upsert_report :one
INSERT INTO reports (source_key, title, source_url, tags, notes, score, full_score, cache_expires_at, account_id)
VALUES (
    NULLIF(:source_key, ''),
    :title,
    :source_url,
    :tags,
    :notes,
    CASE WHEN :has_score THEN :score ELSE NULL::double precision END,
    CASE WHEN :has_full_score THEN :full_score ELSE NULL::double precision END,
    CASE WHEN :temporary THEN now() + interval '168 hours' END,
    NULLIF(:account_id::bigint, 0)
)
ON CONFLICT (source_key) DO UPDATE SET
    title = EXCLUDED.title,
    source_url = EXCLUDED.source_url,
    tags = EXCLUDED.tags,
    notes = EXCLUDED.notes,
    score = EXCLUDED.score,
    full_score = EXCLUDED.full_score,
    cache_expires_at = EXCLUDED.cache_expires_at,
    updated_at = now()
WHERE reports.account_id IS NOT DISTINCT FROM EXCLUDED.account_id
RETURNING id;

-- name: update_report_meta :exec
UPDATE reports
SET title = :title,
    tags = :tags,
    notes = :notes,
    updated_at = now()
WHERE id = :id AND account_id IS NULL;

-- name: insert_section :one
INSERT INTO sections (report_id, ord, title)
VALUES (:report_id, :ord, :title)
RETURNING id;

-- name: sections_by_report :many
SELECT id, title
FROM sections
WHERE report_id = :report_id
ORDER BY ord ASC, id ASC;

-- name: questions_by_report :many
SELECT
    id, section_id, q_number, q_type, full_score, score,
    full_score_text, score_text, knowledge_text, is_wrong,
    stem, stem_blank, blanks_json, options_json, answer, analysis,
    question_kind, formatted_json
FROM questions
WHERE report_id = :report_id
ORDER BY section_id ASC, ord ASC, id ASC;

-- name: list_reports :many
SELECT
    r.id, r.source_key, r.title, r.source_url, r.tags, r.notes,
    r.score, r.full_score, r.view_count, r.export_count, r.created_at, r.updated_at,
    (SELECT COUNT(*) FROM questions q WHERE q.report_id = r.id) AS "question_count!",
    (SELECT COUNT(*) FROM questions q WHERE q.report_id = r.id AND q.is_wrong) AS "wrong_count!"
FROM reports r
WHERE r.cache_expires_at IS NULL /*@filter*/
ORDER BY r.updated_at DESC, r.id DESC
LIMIT :limit OFFSET :offset;

-- name: count_reports :one
SELECT COUNT(*) AS "total!"
FROM reports r
WHERE r.cache_expires_at IS NULL /*@filter*/;

-- name: delete_sections_by_report :exec
DELETE FROM sections
WHERE report_id = :report_id;

-- name: delete_report :exec
DELETE FROM reports
WHERE id = :id AND account_id IS NULL;

-- name: overview_counts :one
SELECT
    (SELECT COUNT(*) FROM reports) AS "reports!",
    (SELECT COUNT(*) FROM sections) AS "sections!",
    (SELECT COUNT(*) FROM questions) AS "questions!",
    (SELECT COUNT(*) FROM questions WHERE is_wrong) AS "wrong_questions!",
    (SELECT COUNT(*) FROM report_events) AS "events!",
    COALESCE((SELECT SUM(view_count) FROM reports), 0)::bigint AS "views!",
    COALESCE((SELECT SUM(export_count) FROM reports), 0)::bigint AS "exports!";

-- name: realtudy_account :one
INSERT INTO app_accounts (realtudy_id, username) VALUES (:realtudy_id, :username)
ON CONFLICT (realtudy_id) DO UPDATE SET username = EXCLUDED.username
RETURNING id, username, is_admin, disabled;

-- name: cache_session :exec
INSERT INTO app_sessions (token_hash, account_id, expires_at)
VALUES (:token_hash, :account_id, now() + interval '5 minutes')
ON CONFLICT (token_hash) DO NOTHING;

-- name: realtudy_bindings :many
SELECT b.account_id, a.realtudy_id AS "realtudy_id!", b.up366_uid
FROM up366_bindings b JOIN app_accounts a ON a.id = b.account_id
WHERE a.realtudy_id IS NOT NULL AND NOT a.disabled;

-- name: was_pushed :opt
SELECT up366_uid FROM realtudy_pushed WHERE up366_uid = :up366_uid AND study_task_id = :study_task_id;

-- name: mark_realtudy_pushed :exec
INSERT INTO realtudy_pushed (up366_uid, study_task_id) VALUES (:up366_uid, :study_task_id)
ON CONFLICT DO NOTHING;

-- name: session_account :opt
SELECT a.id, a.username, a.is_admin
FROM app_sessions s
JOIN app_accounts a ON a.id = s.account_id
WHERE s.token_hash = :token_hash AND s.expires_at > now() AND a.username IS NOT NULL AND NOT a.disabled;

-- name: list_accounts :many
SELECT a.id, a.username, a.is_admin, a.disabled,
       (SELECT count(*) FROM up366_bindings b WHERE b.account_id = a.id) AS "binding_count!"
FROM app_accounts a
WHERE a.username IS NOT NULL AND strpos(lower(a.username), lower(:search::text)) > 0
ORDER BY a.id DESC
LIMIT :limit OFFSET :offset;

-- name: lock_account_by_username :opt
SELECT id, is_admin, disabled FROM app_accounts WHERE username = :username FOR UPDATE;

-- name: lock_accounts_for_admin_action :many
SELECT id, is_admin, disabled FROM app_accounts
WHERE id IN (:actor_id, :target_id) AND username IS NOT NULL
ORDER BY id FOR UPDATE;

-- name: update_account_admin :exec
UPDATE app_accounts SET is_admin = :is_admin WHERE id = :id;

-- name: update_account_disabled :exec
UPDATE app_accounts SET disabled = :disabled WHERE id = :id;

-- name: delete_account_sessions :exec
DELETE FROM app_sessions WHERE account_id = :account_id;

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

-- name: delete_session :exec
DELETE FROM app_sessions WHERE token_hash = :token_hash;

-- name: delete_expired_sessions :exec
DELETE FROM app_sessions WHERE expires_at <= now();
