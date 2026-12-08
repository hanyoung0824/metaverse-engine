-- 엔진이 쓰는 테이블. 개발용 DB는 docker compose가 처음 만들 때 이 파일을 실행함
-- 운영 DB에 바꾼 내용을 넣을 때는 따로 마이그레이션을 씀

-- 우리 서비스의 계정. account_id가 사용자를 가리키는 유일한 값
CREATE TABLE IF NOT EXISTS accounts (
    account_id  BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    -- 처음 로그인한 뒤 정하므로 비어 있을 수 있음. 규칙 검사는 서버(isValidNickname)가 함
    nickname    TEXT UNIQUE,
    -- 클라이언트 옵션(음량, 언어 등). 서버는 내용을 해석하지 않음
    options     JSONB NOT NULL DEFAULT '{}'::jsonb,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_login  TIMESTAMPTZ
);

-- 로그인 방식. 새 소셜 로그인을 붙이면 여기와 database/migrations에 한 행 추가
CREATE TABLE IF NOT EXISTS auth_providers (
    provider     TEXT PRIMARY KEY,
    description  TEXT NOT NULL
);

INSERT INTO auth_providers (provider, description) VALUES
    ('guest', '게스트. subject는 게스트 토큰의 SHA-256 (16진수)'),
    ('google', '구글 로그인. subject는 ID 토큰의 sub')
ON CONFLICT (provider) DO NOTHING;

-- 로그인 수단과 우리 계정의 연결. 방식마다 한 행
-- subject는 그 방식 안에서 바뀌지 않는 사용자 id (구글은 sub). 이메일은 바뀔 수 있어 쓰지 않음
-- 같은 수단은 한 계정에만, 한 계정에는 방식마다 하나만 연결됨
CREATE TABLE IF NOT EXISTS auth_identities (
    provider    TEXT NOT NULL REFERENCES auth_providers (provider),
    subject     TEXT NOT NULL,
    account_id  BIGINT NOT NULL REFERENCES accounts (account_id) ON DELETE CASCADE,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (provider, subject),
    UNIQUE (account_id, provider)
);

-- 계정으로 찾기는 UNIQUE (account_id, provider)의 인덱스가 맡음
