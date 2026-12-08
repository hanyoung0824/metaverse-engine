-- 2026-12-08-auth-providers.sql 다음에 넣음: 계정 하나에 로그인 수단 하나로 바꿈
-- auth_identities를 없애고 provider(번호), subject를 accounts로 옮김. 구글이 연결된 계정은 구글로 남김
-- psql "$ACCOUNT_DATABASE_URL" -v ON_ERROR_STOP=1 -f database/migrations/2026-12-08-one-login-per-account.sql
BEGIN;

CREATE TABLE auth_providers_new (
    provider  SMALLINT PRIMARY KEY,
    name      TEXT NOT NULL UNIQUE
);

INSERT INTO auth_providers_new (provider, name) VALUES (0, 'guest'), (1, 'google');

CREATE TABLE accounts_new (
    account_id  BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    provider    SMALLINT NOT NULL REFERENCES auth_providers_new (provider),
    subject     TEXT NOT NULL,
    nickname    TEXT UNIQUE,
    options     JSONB NOT NULL DEFAULT '{}'::jsonb,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_login  TIMESTAMPTZ,
    UNIQUE (provider, subject)
);

-- 로그인 수단이 없는 계정은 들어올 방법이 없으므로 옮기지 않음
INSERT INTO accounts_new (account_id, provider, subject, nickname, options, created_at, last_login)
OVERRIDING SYSTEM VALUE
SELECT a.account_id, p.number, i.subject, a.nickname, a.options, a.created_at, a.last_login
FROM accounts a
JOIN LATERAL (
    SELECT i.provider, i.subject FROM auth_identities i
    WHERE i.account_id = a.account_id
    ORDER BY i.provider = 'google' DESC
    LIMIT 1
) i ON true
JOIN (VALUES ('guest', 0::smallint), ('google', 1::smallint)) AS p (name, number) ON p.name = i.provider;

SELECT setval(pg_get_serial_sequence('accounts_new', 'account_id'),
              greatest((SELECT max(account_id) FROM accounts), 1));

DROP TABLE auth_identities;
DROP TABLE auth_providers;
DROP TABLE accounts;

ALTER TABLE auth_providers_new RENAME TO auth_providers;
ALTER TABLE accounts_new RENAME TO accounts;
ALTER TABLE auth_providers RENAME CONSTRAINT auth_providers_new_pkey TO auth_providers_pkey;
ALTER TABLE auth_providers RENAME CONSTRAINT auth_providers_new_name_key TO auth_providers_name_key;
ALTER TABLE accounts RENAME CONSTRAINT accounts_new_pkey TO accounts_pkey;
ALTER TABLE accounts RENAME CONSTRAINT accounts_new_provider_fkey TO accounts_provider_fkey;
ALTER TABLE accounts RENAME CONSTRAINT accounts_new_nickname_key TO accounts_nickname_key;
ALTER TABLE accounts RENAME CONSTRAINT accounts_new_provider_subject_key TO accounts_provider_subject_key;
ALTER SEQUENCE accounts_new_account_id_seq RENAME TO accounts_account_id_seq;

COMMIT;
