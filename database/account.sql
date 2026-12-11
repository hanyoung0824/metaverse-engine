-- 공용 계정 DB(metaverse_account). 로그인 API 서버(apps/login-api)만 씀. 계정을 공유하는 모든 서비스(게임)가 같이 씀
-- 게임 서버는 이 DB에 닿지 않음. 입장권은 서명해서 주고, 서비스별 정보(닉네임 등)는 각 서비스 DB(database/service.sql)에 둠
-- 개발용, 스테이징 DB는 docker compose가 처음 만들 때 이 파일을 실행함
-- 이미 있는 DB에 바꾼 내용을 넣을 때는 database/migrations의 파일을 씀

-- 로그인 방식. 새 소셜 로그인을 붙이면 여기와 database/migrations에 한 행 추가
-- 번호는 엔진 프로토콜(packages/game-protocol/include/metaverse/protocol/EngineProtocol.hpp의 AuthProvider)과 같아야 함
CREATE TABLE IF NOT EXISTS auth_providers (
    provider  SMALLINT PRIMARY KEY,
    name      TEXT NOT NULL UNIQUE
);

INSERT INTO auth_providers (provider, name) VALUES
    (0, 'guest'),
    (1, 'google')
ON CONFLICT (provider) DO NOTHING;

CREATE TABLE IF NOT EXISTS accounts (
    account_id  BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    provider    SMALLINT NOT NULL REFERENCES auth_providers (provider),
    -- 그 방식 안에서 바뀌지 않는 사용자 id. 게스트는 처음 준 로그인 토큰의 SHA-256(16진수), 구글은 ID 토큰의 sub
    -- 이메일은 바뀔 수 있어 쓰지 않음
    subject     TEXT NOT NULL,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_login  TIMESTAMPTZ,
    UNIQUE (provider, subject)
);

CREATE TABLE IF NOT EXISTS login_tokens (
    token_hash  TEXT PRIMARY KEY, -- SHA-256(16진수)
    account_id  BIGINT NOT NULL REFERENCES accounts (account_id) ON DELETE CASCADE,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_used   TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE INDEX IF NOT EXISTS login_tokens_account_id ON login_tokens (account_id);
