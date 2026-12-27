#!/usr/bin/env bash
# One-time: move this site's accounts into realtudy, which owns accounts from now on.
#   UP366_DSN=... REALTUDY_DSN=... OWNER=<up366 user name> deploy/move-accounts-to-realtudy.sh
# Run it after both databases have migrated (realtudy 0009_users, this site 0011) and before
# people start signing in. OWNER's account becomes realtudy user 1, which holds what was learned
# before realtudy had accounts. Everyone keeps their user name and password. Nothing is changed
# when a name is already taken in realtudy by someone else.
set -euo pipefail
: "${UP366_DSN:?}" "${REALTUDY_DSN:?}" "${OWNER:?}"
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
chmod 700 "$dir"

psql "$UP366_DSN" -XqAt -v ON_ERROR_STOP=1 -c "\copy (SELECT id, username, password_hash FROM app_accounts
  WHERE username IS NOT NULL AND password_hash IS NOT NULL AND realtudy_id IS NULL ORDER BY id) TO '$dir/accounts.csv' CSV"
echo "$(wc -l < "$dir/accounts.csv") accounts to move"
[ -s "$dir/accounts.csv" ] || exit 0

psql "$REALTUDY_DSN" -Xq -v ON_ERROR_STOP=1 -v owner="$OWNER" <<SQL
BEGIN;
CREATE TEMP TABLE moving (up366_id BIGINT, username TEXT, password_hash TEXT);
\copy moving FROM '$dir/accounts.csv' CSV
-- The owner takes user 1 if no one has; if they already signed up there, their realtudy password stays.
UPDATE users SET username = m.username, password_hash = m.password_hash
FROM moving m WHERE users.id = 1 AND users.password_hash = '' AND m.username = :'owner';
SELECT set_config('move.owner', :'owner', true) AS ignored \gset
DO \$\$
DECLARE taken TEXT;
BEGIN
  IF NOT EXISTS (SELECT FROM moving WHERE username = current_setting('move.owner')) THEN
    RAISE EXCEPTION 'OWNER is not an account here';
  END IF;
  SELECT string_agg(m.username, ', ') INTO taken FROM moving m JOIN users u USING (username)
  WHERE NOT (u.id = 1 AND m.username = current_setting('move.owner'));
  IF taken IS NOT NULL THEN RAISE EXCEPTION 'already taken in realtudy: %', taken; END IF;
END \$\$;
WITH made AS (
  INSERT INTO users (username, password_hash)
  SELECT username, password_hash FROM moving WHERE username <> :'owner' RETURNING id
)
INSERT INTO knowledge (user_id, subject, key, detail)
SELECT made.id, k.subject, k.key, k.detail FROM made, knowledge k WHERE k.user_id IS NULL
ON CONFLICT DO NOTHING;
\copy (SELECT up366_id, 1 FROM moving WHERE username = current_setting('move.owner') UNION ALL SELECT m.up366_id, u.id FROM moving m JOIN users u USING (username) WHERE m.username <> current_setting('move.owner')) TO '$dir/map.csv' CSV
COMMIT;
SQL

psql "$UP366_DSN" -Xq -v ON_ERROR_STOP=1 <<SQL
BEGIN;
CREATE TEMP TABLE moved (up366_id BIGINT, realtudy_id BIGINT);
\copy moved FROM '$dir/map.csv' CSV
UPDATE app_accounts a SET realtudy_id = m.realtudy_id, password_hash = NULL FROM moved m WHERE a.id = m.up366_id;
DELETE FROM app_sessions;
COMMIT;
SQL
echo "$(wc -l < "$dir/map.csv") accounts now sign in through realtudy"
