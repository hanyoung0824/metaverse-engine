# syntax=docker/dockerfile:1
# 웹 이미지: 엔진 웹 페이지(apps/web-client)에 클라이언트 카트리지를 붙여 빌드하고 Caddy로 내보냄
# /auth는 로그인 API 서버(login-api:8080), /ws는 게임 서버(server:12345)로 넘김(docker/Caddyfile)
# 빌드 컨텍스트는 이 저장소, 클라이언트 카트리지 폴더(src/index.ts가 있는 곳)는 이름 붙은 컨텍스트 "cartridge-client"로 넘김
#   docker build -f docker/web.Dockerfile --build-context cartridge-client=<카트리지>/client --build-arg GOOGLE_LOGIN_CLIENT_ID=... .
# GOOGLE_LOGIN_CLIENT_ID는 페이지 JS에 그대로 들어가는 공개 값

FROM node:26.14.0-slim AS build

WORKDIR /src/engine
COPY packages/client-sdk/package.json packages/client-sdk/tsconfig.json packages/client-sdk/
COPY packages/client-sdk/src packages/client-sdk/src
COPY apps/web-client/package.json apps/web-client/package-lock.json apps/web-client/
RUN cd apps/web-client && npm ci
COPY apps/web-client apps/web-client
COPY --from=cartridge-client src /src/cartridge-client/src

ARG GOOGLE_LOGIN_CLIENT_ID=
ENV CARTRIDGE_CLIENT_SOURCE_DIR=/src/cartridge-client GOOGLE_LOGIN_CLIENT_ID=$GOOGLE_LOGIN_CLIENT_ID
RUN cd apps/web-client && npm run build

FROM caddy:2.10.2-alpine
COPY docker/Caddyfile /etc/caddy/Caddyfile
COPY --from=build /src/engine/apps/web-client/dist /srv
