-- 2026-12-08 이전에 만든 DB에 넣음: 로그인 방식 테이블, 계정당 방식 하나
-- psql "$ACCOUNT_DATABASE_URL" -f database/migrations/2026-12-08-auth-providers.sql
BEGIN;

CREATE TABLE IF NOT EXISTS auth_providers (
    provider     TEXT PRIMARY KEY,
    description  TEXT NOT NULL
);

INSERT INTO auth_providers (provider, description) VALUES
    ('guest', '게스트. subject는 게스트 토큰의 SHA-256 (16진수)'),
    ('google', '구글 로그인. subject는 ID 토큰의 sub')
ON CONFLICT (provider) DO NOTHING;

ALTER TABLE auth_identities
    ADD CONSTRAINT auth_identities_provider_fkey FOREIGN KEY (provider) REFERENCES auth_providers (provider),
    ADD CONSTRAINT auth_identities_account_id_provider_key UNIQUE (account_id, provider);

DROP INDEX IF EXISTS auth_identities_account_id;

COMMIT;
