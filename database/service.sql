-- 서비스 DB. 서비스(게임)마다 하나. 엔진 게임 서버가 쓰는 테이블이고, 카트리지의 게임 데이터 테이블도 여기에 둠
-- 공용 계정 DB(database/account.sql)와는 다른 DB라 외래 키 없이 account_id(입장권에 든 계정 id)로만 이어짐
-- 개발용, 스테이징 DB는 docker compose가 처음 만들 때 이 파일을 실행함(database/docker/002-service-database.sh)
-- 이미 있는 DB에 바꾼 내용을 넣을 때는 database/migrations의 파일을 씀

-- 이 서비스에 들어온 계정. 처음 로그인할 때 행을 만듦
CREATE TABLE IF NOT EXISTS players (
    account_id  BIGINT PRIMARY KEY,
    -- 처음 로그인한 뒤 정하므로 비어 있을 수 있음. 이 서비스 안에서 유일. 규칙 검사는 서버(isValidNickname)가 함
    nickname    TEXT UNIQUE,
    -- 클라이언트 옵션(음량, 언어 등). 서버는 내용을 해석하지 않음
    options     JSONB NOT NULL DEFAULT '{}'::jsonb,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_login  TIMESTAMPTZ
);

-- 쓴 입장권의 nonce(16진수). 입장권을 한 번만 쓰게 함. 만료 시각이 지나고 조금 뒤 게임 서버가 지움
CREATE TABLE IF NOT EXISTS used_tickets (
    nonce       TEXT PRIMARY KEY,
    expires_at  TIMESTAMPTZ NOT NULL
);

CREATE INDEX IF NOT EXISTS used_tickets_expires_at ON used_tickets (expires_at);
