#!/usr/bin/env bash
# postgres 컨테이너가 처음 만들어질 때 001-account.sql(계정 DB) 다음에 실행됨 (/docker-entrypoint-initdb.d/)
# 서비스 DB(metaverse_service)와 그 DB만 쓰는 사용자(metaverse_service)를 만들고 database/service.sql을 넣음
# 게임 서버는 이 사용자로 붙으므로 계정 DB에는 접속할 수 없음
# 이미 있는 DB에는 database/migrations/2026-12-11-service-database.sh가 이 파일을 다시 씀
# 필요한 것: 환경 변수 POSTGRES_USER, POSTGRES_DB(계정 DB), SERVICE_DB_PASSWORD, /schema/service.sql
set -euo pipefail

: "${SERVICE_DB_PASSWORD:?SERVICE_DB_PASSWORD must be set}"

psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB" -v password="$SERVICE_DB_PASSWORD" <<'SQL'
CREATE ROLE metaverse_service LOGIN PASSWORD :'password';
CREATE DATABASE metaverse_service OWNER metaverse_service;
-- 기본으로는 모든 사용자가 모든 DB에 접속할 수 있음. 계정 DB와 서비스 DB를 각자의 사용자만 쓰게 함
REVOKE CONNECT ON DATABASE metaverse_account FROM PUBLIC;
REVOKE CONNECT ON DATABASE metaverse_service FROM PUBLIC;
SQL

# 테이블 주인이 metaverse_service가 되도록 그 사용자로 만듦
psql -v ON_ERROR_STOP=1 -U metaverse_service -d metaverse_service -f /schema/service.sql
