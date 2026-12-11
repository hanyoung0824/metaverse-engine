# syntax=docker/dockerfile:1
# 웹 이미지: 엔진 웹 페이지(apps/web-client)에 클라이언트 카트리지를 붙여 빌드하고 Caddy로 내보냄
# /auth는 로그인 API 서버(login-api:8080), /ws는 게임 서버(server:12345)로 넘김(docker/Caddyfile)
# 빌드 컨텍스트는 이 저장소, 클라이언트 카트리지 폴더(src/index.ts가 있는 곳)는 이름 붙은 컨텍스트 "cartridge-client"로,
# 카트리지 리소스 폴더(맵, 캐릭터, 소리)는 "cartridge-assets"로 넘김. 리소스가 없는 카트리지는 docker/no-cartridge-assets를 넘김
#   docker build -f docker/web.Dockerfile --build-context cartridge-client=<카트리지>/client \
#       --build-context cartridge-assets=<카트리지>/assets --build-arg GOOGLE_LOGIN_CLIENT_ID=... --build-arg SERVICE_NAME=... .
# GOOGLE_LOGIN_CLIENT_ID와 SERVICE_NAME(이 페이지가 입장권을 받을 서비스)은 페이지 JS에 그대로 들어가는 공개 값

FROM node:26.14.0-slim AS build

WORKDIR /src/engine
COPY packages/client-sdk/package.json packages/client-sdk/tsconfig.json packages/client-sdk/
COPY packages/client-sdk/src packages/client-sdk/src
COPY packages/world/package.json packages/world/package-lock.json packages/world/
RUN cd packages/world && npm ci
COPY packages/world/tsconfig.json packages/world/
COPY packages/world/src packages/world/src
COPY apps/web-client/package.json apps/web-client/package-lock.json apps/web-client/
RUN cd apps/web-client && npm ci
COPY apps/web-client apps/web-client
COPY --from=cartridge-client src /src/cartridge-client/src
COPY --from=cartridge-assets . /src/cartridge-assets

ARG GOOGLE_LOGIN_CLIENT_ID=
ARG SERVICE_NAME=
ENV CARTRIDGE_CLIENT_SOURCE_DIR=/src/cartridge-client CARTRIDGE_ASSETS_DIR=/src/cartridge-assets \
    GOOGLE_LOGIN_CLIENT_ID=$GOOGLE_LOGIN_CLIENT_ID SERVICE_NAME=$SERVICE_NAME
RUN cd apps/web-client && npm run build

FROM caddy:2.10.2-alpine
COPY docker/Caddyfile /etc/caddy/Caddyfile
COPY --from=build /src/engine/apps/web-client/dist /srv
