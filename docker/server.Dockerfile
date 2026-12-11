# syntax=docker/dockerfile:1
# 게임 서버 이미지: 엔진(metaverse_server, libmetaverse_engine.so) 위에 카트리지 하나를 얹음
# 엔진과 카트리지는 따로 된 단계로 빌드함. 카트리지만 바뀌면 엔진 단계는 도커 캐시를 그대로 쓰고 카트리지만 컴파일함
#   engine-build  엔진만 빌드 (엔진 소스가 바뀔 때만 다시 돎)
#   engine        엔진만 담은 실행 이미지 (docker build --target engine 으로 따로 만들 수 있음)
#   cartridge-build  엔진 빌드 결과 위에서 카트리지 .so와 cartridge-config.jsonc만 빌드
#   (마지막)      engine 이미지 + 카트리지 파일
# 빌드 컨텍스트는 이 저장소, 카트리지 폴더는 이름 붙은 컨텍스트 "cartridge"로 넘김
#   docker build -f docker/server.Dockerfile --build-context cartridge=../my-game -t metaverse-server .
# 실행: 엔진 설정을 /app/config/server-config.jsonc에 넣고, 카트리지 이름은 환경 변수 METAVERSE_CARTRIDGE,
#   서비스 DB는 SERVICE_DATABASE_URL, 서비스 이름은 SERVICE_NAME, 입장권 공개 키는 TICKET_PUBLIC_KEYS로 넘김

FROM ubuntu:26.04 AS engine-build

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ninja-build git curl ca-certificates zip unzip tar pkg-config \
        autoconf autoconf-archive automake libtool bison flex python3 linux-libc-dev \
    && rm -rf /var/lib/apt/lists/*

# vcpkg 자체 버전. 개발 PC(~/vcpkg)와 맞춤. 라이브러리 버전은 vcpkg.json의 builtin-baseline이 정함
ARG VCPKG_COMMIT=d7174ea7ca8398c3aa270ce7d8e48470913fd71b
ENV VCPKG_ROOT=/opt/vcpkg VCPKG_DISABLE_METRICS=1
RUN git clone https://github.com/microsoft/vcpkg.git $VCPKG_ROOT \
    && git -C $VCPKG_ROOT checkout $VCPKG_COMMIT \
    && $VCPKG_ROOT/bootstrap-vcpkg.sh -disableMetrics

WORKDIR /src/engine
# 엔진 빌드에 필요한 것만 복사. apps/web-client, apps/login-api, deploy/ 같은 다른 폴더가 바뀌어도 엔진을 다시 빌드하지 않게 함
COPY CMakeLists.txt CMakePresets.json vcpkg.json ./
COPY cmake cmake
COPY external external
COPY packages/game-protocol packages/game-protocol
COPY apps/game-server apps/game-server

# 다시 빌드할 때 vcpkg 라이브러리를 새로 컴파일하지 않도록 바이너리 캐시를 남김
RUN --mount=type=cache,target=/root/.cache/vcpkg \
    cmake --preset linux-release -DMETAVERSE_ENGINE_BUILD_TESTS=OFF \
    && cmake --build --preset linux-release \
    && mkdir -p /out/engine \
    && cp build/linux-release/metaverse_server build/linux-release/libmetaverse_engine.so /out/engine/

FROM ubuntu:26.04 AS engine

RUN useradd --system --no-create-home metaverse
WORKDIR /app
COPY --from=engine-build /out/engine/ /app/
# 실행 파일의 RUNPATH는 빌드 폴더를 가리키므로 엔진 라이브러리 위치를 알려 줌
ENV LD_LIBRARY_PATH=/app
USER metaverse
EXPOSE 12345
ENTRYPOINT ["/app/metaverse_server"]
CMD ["/app/config/server-config.jsonc"]

# 엔진 빌드 폴더를 그대로 이어받아 카트리지를 더함. 엔진 소스는 그대로라 ninja가 카트리지만 컴파일함
FROM engine-build AS cartridge-build

COPY --from=cartridge . /src/cartridge
RUN --mount=type=cache,target=/root/.cache/vcpkg \
    cmake --preset linux-release -DMETAVERSE_ENGINE_BUILD_TESTS=OFF -DMETAVERSE_CARTRIDGE=/src/cartridge \
    && cmake --build --preset linux-release \
    && mkdir -p /out/cartridge \
    && cp -r build/linux-release/cartridges /out/cartridge/

FROM engine

COPY --from=cartridge-build /out/cartridge/ /app/
