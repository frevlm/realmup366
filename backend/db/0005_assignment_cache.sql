ALTER TABLE reports ADD COLUMN cache_expires_at TIMESTAMPTZ;

CREATE INDEX idx_reports_cache_expires_at ON reports (cache_expires_at)
WHERE cache_expires_at IS NOT NULL;
