#!/usr/bin/env bash
# 개발 환경을 한 번에 띄움: 계정 DB와 서비스 DB(도커), 게임 서버 빌드와 실행, 로그인 API 서버, 웹 페이지
# 값은 이 폴더의 .env(.env.example 참고)에서 읽음. Ctrl+C로 서버들을 함께 멈춤(DB 컨테이너는 계속 떠 있음)
#   deploy/dev/start.sh
# 각 서버의 출력은 앞에 [server] [login-api] [web]을 붙여 이 터미널에 보여 줌
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../.." && pwd)

if [[ ! -f "$here/.env" ]]; then
    echo "deploy/dev/.env가 없어요. .env.example을 복사해 값을 채워 주세요." >&2
    exit 1
fi

set -a
# shellcheck disable=SC1091
source "$here/.env"
set +a

: "${CARTRIDGE_NAME:?.env에 CARTRIDGE_NAME을 적어야 함}"
: "${CARTRIDGE_SOURCE_DIR:?.env에 CARTRIDGE_SOURCE_DIR을 적어야 함}"
: "${ACCOUNT_DB_PASSWORD:?.env에 ACCOUNT_DB_PASSWORD를 적어야 함}"
: "${SERVICE_DB_PASSWORD:?.env에 SERVICE_DB_PASSWORD를 적어야 함}"
: "${SERVICE_NAME:?.env에 SERVICE_NAME을 적어야 함}"

# .env의 상대 경로는 이 폴더 기준
cartridge_dir=$(cd "$here" && realpath "$CARTRIDGE_SOURCE_DIR")
export CARTRIDGE_CLIENT_SOURCE_DIR=${CARTRIDGE_CLIENT_SOURCE_DIR:+$(cd "$here" && realpath "$CARTRIDGE_CLIENT_SOURCE_DIR")}
export CARTRIDGE_ASSETS_DIR=${CARTRIDGE_ASSETS_DIR:+$(cd "$here" && realpath "$CARTRIDGE_ASSETS_DIR")}
export METAVERSE_CARTRIDGE=$CARTRIDGE_NAME
export ACCOUNT_DATABASE_URL="postgresql://metaverse:${ACCOUNT_DB_PASSWORD}@127.0.0.1:5432/metaverse_account"
export SERVICE_DATABASE_URL="postgresql://metaverse_service:${SERVICE_DB_PASSWORD}@127.0.0.1:5432/metaverse_service"
export SERVICE_NAME LOGIN_SERVICES=$SERVICE_NAME
export GOOGLE_LOGIN_CLIENT_ID=${GOOGLE_LOGIN_CLIENT_ID:-}

# Node는 nvm으로 깔았으면 그걸 씀
if ! command -v node >/dev/null && [[ -s "$HOME/.nvm/nvm.sh" ]]; then
    # shellcheck disable=SC1091
    source "$HOME/.nvm/nvm.sh"
fi

# Go는 PATH에 없으면 ~/.local/go, /usr/local/go에서 찾음
if ! command -v go >/dev/null; then
    for dir in "$HOME/.local/go/bin" /usr/local/go/bin; do
        [[ -x "$dir/go" ]] && export PATH="$dir:$PATH" && break
    done
fi

echo "DB를 띄우는 중…"
docker compose -f "$here/compose.yaml" up -d --wait postgres

echo "게임 서버를 빌드하는 중… (카트리지 $cartridge_dir)"
cd "$engine"
export VCPKG_ROOT=${VCPKG_ROOT:-$HOME/vcpkg}
cmake --preset linux-debug -DMETAVERSE_CARTRIDGE="$cartridge_dir" >/dev/null
cmake --build --preset linux-debug

echo "로그인 API 서버를 빌드하는 중…"
(cd "$engine/apps/login-api" && go build -o "$engine/build/login-api/login-api" .)

# 입장권 키가 .env에 없으면 실행할 때마다 새로 만듦. 서버들을 함께 다시 띄우므로 문제없음
if [[ -z "${TICKET_SIGNING_KEY:-}" ]]; then
    eval "$("$engine/build/login-api/login-api" keygen)"
fi

export TICKET_SIGNING_KEY TICKET_PUBLIC_KEYS=${TICKET_PUBLIC_KEY:?.env에 TICKET_SIGNING_KEY와 TICKET_PUBLIC_KEY를 함께 적어야 함}

for package in apps/web-client packages/world; do
    if [[ ! -d "$engine/$package/node_modules" ]]; then
        (cd "$engine/$package" && npm install)
    fi
done

# 끝날 때 이 스크립트가 띄운 서버들(같은 프로세스 그룹)을 함께 멈춤
cleanup() {
    trap - EXIT INT TERM
    kill 0 2>/dev/null || true
}
trap cleanup EXIT INT TERM

run() {
    local name=$1
    shift
    ("$@" 2>&1 | sed -u "s/^/[$name] /") &
}

run server "$engine/build/linux-debug/metaverse_server" "$here/server-config.jsonc"
run login-api "$engine/build/login-api/login-api" "$here/login-api-config.jsonc"
run web bash -c "cd '$engine/apps/web-client' && exec npx vite"

echo "웹 페이지: http://${WEB_ADDRESS:-127.0.0.1}:${WEB_PORT:-5173}  (Ctrl+C로 멈춤)"
wait
