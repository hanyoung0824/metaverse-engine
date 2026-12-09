-- 2026-12-08-login-tokens.sql 다음에 넣음: 로그인 API 서버가 주는 게임 서버 입장권 테이블
BEGIN;

CREATE TABLE login_tickets (
    ticket_hash  TEXT PRIMARY KEY,
    account_id   BIGINT NOT NULL REFERENCES accounts (account_id) ON DELETE CASCADE,
    expires_at   TIMESTAMPTZ NOT NULL
);

COMMIT;
