-- 2026-12-08-one-login-per-account.sql 다음에 넣음: 로그인 토큰 테이블을 만듦
-- 게스트 계정의 subject는 게스트 토큰의 해시이므로 그대로 로그인 토큰으로 옮김. 이미 받은 게스트 토큰을 계속 쓸 수 있음
BEGIN;

CREATE TABLE login_tokens (
    token_hash  TEXT PRIMARY KEY,
    account_id  BIGINT NOT NULL REFERENCES accounts (account_id) ON DELETE CASCADE,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_used   TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE INDEX login_tokens_account_id ON login_tokens (account_id);

INSERT INTO login_tokens (token_hash, account_id, created_at, last_used)
SELECT subject, account_id, created_at, coalesce(last_login, created_at) FROM accounts WHERE provider = 0;

COMMIT;
