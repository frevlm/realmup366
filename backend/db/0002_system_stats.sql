CREATE TABLE IF NOT EXISTS system_stats (
    id             INTEGER PRIMARY KEY,
    report_count   BIGINT NOT NULL DEFAULT 0,
    section_count  BIGINT NOT NULL DEFAULT 0,
    question_count BIGINT NOT NULL DEFAULT 0,
    wrong_count    BIGINT NOT NULL DEFAULT 0,
    event_count    BIGINT NOT NULL DEFAULT 0,
    view_total     BIGINT NOT NULL DEFAULT 0,
    export_total   BIGINT NOT NULL DEFAULT 0
);

INSERT INTO system_stats (id, report_count, section_count, question_count, wrong_count, event_count, view_total, export_total)
VALUES (
    1,
    (SELECT COUNT(*) FROM reports),
    (SELECT COUNT(*) FROM sections),
    (SELECT COUNT(*) FROM questions),
    (SELECT COUNT(*) FROM questions WHERE is_wrong = true),
    (SELECT COUNT(*) FROM report_events),
    COALESCE((SELECT SUM(view_count) FROM reports), 0)::bigint,
    COALESCE((SELECT SUM(export_count) FROM reports), 0)::bigint
)
ON CONFLICT (id) DO NOTHING;
