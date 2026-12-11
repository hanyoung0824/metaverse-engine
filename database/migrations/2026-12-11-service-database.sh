#!/usr/bin/env bash
# 2026-12-08-one-login-per-account.sql 다음에 넣음: 서비스 DB를 따로 만들고, 닉네임과 옵션을 계정 DB에서 서비스 DB로 옮김
#   - 서비스 DB(metaverse_service)와 그 사용자를 만듦 (database/docker/002-service-database.sh)
#   - accounts의 nickname, options를 서비스 DB의 players로 복사함
#   - 계정 DB에서 accounts.nickname, accounts.options, login_tickets를 지움 (입장권은 이제 서명함)
# postgres 컨테이너 안에서 실행함. 먼저 새 compose.yaml로 postgres를 다시 띄워 환경 변수와 /schema, /migrations를 넣음
#   docker compose up -d postgres
#   docker compose exec postgres bash /migrations/2026-12-11-service-database.sh
set -euo pipefail

account() {
    psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB" "$@"
}

service() {
    psql -v ON_ERROR_STOP=1 -U metaverse_service -d metaverse_service "$@"
}

bash /docker-entrypoint-initdb.d/002-service-database.sh

# 다른 DB끼리는 SQL로 바로 옮길 수 없어서 COPY로 내보내고 받음
account -c "\copy (SELECT account_id, nickname, options, created_at, last_login FROM accounts) TO STDOUT" |
    service -c "\copy players (account_id, nickname, options, created_at, last_login) FROM STDIN"

echo "players: $(service -tAc 'SELECT count(*) FROM players'), nicknames: $(service -tAc 'SELECT count(nickname) FROM players')"

account <<'SQL'
BEGIN;
ALTER TABLE accounts DROP COLUMN nickname, DROP COLUMN options;
DROP TABLE login_tickets;
COMMIT;
SQL

echo "done"
