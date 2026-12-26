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

-- name: all_source_keys :many
SELECT id, source_key, title
FROM reports
WHERE source_key IS NOT NULL AND cache_expires_at IS NULL
ORDER BY id DESC;

-- name: overview_counts :one
SELECT
    (SELECT COUNT(*) FROM reports) AS "reports!",
    (SELECT COUNT(*) FROM sections) AS "sections!",
    (SELECT COUNT(*) FROM questions) AS "questions!",
    (SELECT COUNT(*) FROM questions WHERE is_wrong) AS "wrong_questions!",
    (SELECT COUNT(*) FROM report_events) AS "events!",
    COALESCE((SELECT SUM(view_count) FROM reports), 0)::bigint AS "views!",
    COALESCE((SELECT SUM(export_count) FROM reports), 0)::bigint AS "exports!";

-- name: question_kind_stats :many
SELECT
    question_kind AS "kind!",
    COUNT(*) AS "total!",
    COALESCE(SUM(CASE WHEN is_wrong THEN 1 ELSE 0 END), 0)::bigint AS "wrong!"
FROM questions
WHERE report_id IN (SELECT id FROM reports WHERE cache_expires_at IS NULL)
GROUP BY question_kind
ORDER BY COUNT(*) DESC, question_kind ASC;

-- name: list_formatted_questions :many
SELECT
    id, report_id, question_kind, is_wrong, formatted_json
FROM questions
WHERE report_id IN (SELECT id FROM reports WHERE cache_expires_at IS NULL) /*@filter*/
ORDER BY id DESC
LIMIT NULLIF(:limit, 0::bigint) OFFSET :offset;

-- name: export_questions :many
SELECT
    q.section_id, r.title AS "report_title!", s.title AS "section_title!",
    q.id, q.q_number, q.q_type, q.full_score, q.score,
    q.full_score_text, q.score_text, q.knowledge_text, q.is_wrong,
    q.stem, q.stem_blank, q.blanks_json, q.options_json, q.answer, q.analysis,
    q.question_kind, q.formatted_json
FROM questions q
JOIN sections s ON s.id = q.section_id
JOIN reports r ON r.id = q.report_id
WHERE r.cache_expires_at IS NULL /*@filter*/
ORDER BY r.id DESC, s.ord ASC, q.ord ASC;

-- name: list_questions_for_reformat :many
SELECT
    q.id, s.title AS "section_title!", q.q_number, q.q_type,
    q.full_score, q.score, q.full_score_text, q.score_text,
    q.knowledge_text, q.is_wrong, q.stem, q.stem_blank,
    q.blanks_json, q.options_json, q.answer, q.analysis,
    q.question_kind, q.formatted_json
FROM questions q
JOIN sections s ON s.id = q.section_id
JOIN reports r ON r.id = q.report_id AND r.account_id IS NULL
ORDER BY q.id ASC
LIMIT :limit OFFSET :offset;

-- name: update_question_formatted :exec
UPDATE questions
SET question_kind = :question_kind,
    formatted_json = :formatted_json
WHERE id = :id;

-- name: expire_stale_sync_runs :exec
UPDATE sync_runs
SET status = 'error',
    message = CASE WHEN message = '' THEN '任务超时（15 分钟无心跳，已自动标记过期）' ELSE message || '（超时已过期）' END,
    finished_at = COALESCE(finished_at, now()),
    updated_at = now()
WHERE status = 'running' AND updated_at < now() - interval '15 minutes';

-- name: create_sync_run :one
INSERT INTO sync_runs (status, total_items, current_item, message)
VALUES (:status, :total_items, :current_item, :message)
RETURNING id;

-- name: update_sync_run :exec
UPDATE sync_runs
SET status = :status,
    total_items = :total_items,
    processed_items = :processed_items,
    synced_items = :synced_items,
    skipped_items = :skipped_items,
    failed_items = :failed_items,
    current_item = :current_item,
    message = :message,
    finished_at = CASE WHEN :status IN ('done', 'error', 'failed', 'cancelled') THEN COALESCE(finished_at, now()) ELSE NULL::timestamptz END,
    updated_at = now()
WHERE id = :id;

-- name: recent_sync_runs :many
SELECT
    id, status, total_items, processed_items, synced_items,
    skipped_items, failed_items, current_item, message,
    started_at, updated_at, finished_at
FROM sync_runs
ORDER BY id DESC
LIMIT :limit;

-- name: create_account :opt
INSERT INTO app_accounts (username, password_hash)
VALUES (:username, :password_hash)
ON CONFLICT (username) DO NOTHING
RETURNING id;

-- name: account_credentials :opt
SELECT id, password_hash FROM app_accounts WHERE username = :username;

-- name: create_session :exec
INSERT INTO app_sessions (token_hash, account_id) VALUES (:token_hash, :account_id);

-- name: lock_enabled_account :opt
SELECT id FROM app_accounts WHERE id = :id AND NOT disabled FOR UPDATE;

-- name: session_account :opt
SELECT a.id, a.username, a.is_admin
FROM app_sessions s
JOIN app_accounts a ON a.id = s.account_id
WHERE s.token_hash = :token_hash AND s.expires_at > now() AND a.username IS NOT NULL AND NOT a.disabled;

-- name: list_accounts :many
SELECT a.id, a.username, a.is_admin, a.disabled,
       (SELECT count(*) FROM up366_bindings b WHERE b.account_id = a.id) AS "binding_count!"
FROM app_accounts a
WHERE a.username IS NOT NULL AND strpos(a.username, :search::text) > 0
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
