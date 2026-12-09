-- 엔진이 쓰는 테이블. 개발용 DB는 docker compose가 처음 만들 때 이 파일을 실행함
-- 이미 있는 DB에 바꾼 내용을 넣을 때는 database/migrations의 SQL을 씀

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

-- 우리 서비스의 계정. 모든 게임이 같이 씀. account_id가 사용자를 가리키는 유일한 값
-- 계정 하나에 로그인 수단 하나. 게스트가 구글을 연결하면 provider와 subject가 구글 것으로 바뀜
CREATE TABLE IF NOT EXISTS accounts (
    account_id  BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    provider    SMALLINT NOT NULL REFERENCES auth_providers (provider),
    -- 그 방식 안에서 바뀌지 않는 사용자 id. 게스트는 처음 준 로그인 토큰의 SHA-256(16진수), 구글은 ID 토큰의 sub
    -- 이메일은 바뀔 수 있어 쓰지 않음
    subject     TEXT NOT NULL,
    -- 처음 로그인한 뒤 정하므로 비어 있을 수 있음. 규칙 검사는 서버(isValidNickname)가 함
    nickname    TEXT UNIQUE,
    -- 클라이언트 옵션(음량, 언어 등). 서버는 내용을 해석하지 않음
    options     JSONB NOT NULL DEFAULT '{}'::jsonb,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_login  TIMESTAMPTZ,
    UNIQUE (provider, subject)
);

-- 로그인 토큰. 로그인 API 서버가 로그인에 성공한 브라우저에 쿠키로 심고, 다음에 그 쿠키로 바로 로그인함
-- 기기(브라우저)마다 하나씩 생김. 토큰 자체는 저장하지 않으므로 DB가 새어도 이것으로 들어올 수 없음
CREATE TABLE IF NOT EXISTS login_tokens (
    token_hash  TEXT PRIMARY KEY, -- SHA-256(16진수)
    account_id  BIGINT NOT NULL REFERENCES accounts (account_id) ON DELETE CASCADE,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_used   TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE INDEX IF NOT EXISTS login_tokens_account_id ON login_tokens (account_id);

-- 게임 서버 입장권. 로그인 API 서버가 만들고 게임 서버가 한 번 쓰고 지움. 잠깐만 쓸 수 있음
CREATE TABLE IF NOT EXISTS login_tickets (
    ticket_hash  TEXT PRIMARY KEY, -- SHA-256(16진수)
    account_id   BIGINT NOT NULL REFERENCES accounts (account_id) ON DELETE CASCADE,
    expires_at   TIMESTAMPTZ NOT NULL
);
