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

-- 소셜 로그인 계정과 우리 계정의 연결. 제공자마다 한 행
-- subject는 제공자가 주는 바뀌지 않는 사용자 id (구글은 sub). 이메일은 바뀔 수 있어 쓰지 않음
CREATE TABLE IF NOT EXISTS auth_identities (
    provider    TEXT NOT NULL,
    subject     TEXT NOT NULL,
    account_id  BIGINT NOT NULL REFERENCES accounts (account_id) ON DELETE CASCADE,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (provider, subject)
);

CREATE INDEX IF NOT EXISTS auth_identities_account_id ON auth_identities (account_id);
