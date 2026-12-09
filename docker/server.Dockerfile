# syntax=docker/dockerfile:1
# 게임 서버 이미지: 엔진(metaverse_server)과 카트리지 하나를 릴리스로 빌드해 담음
# 빌드 컨텍스트는 이 저장소, 카트리지 폴더는 이름 붙은 컨텍스트 "cartridge"로 넘김
#   docker build -f docker/server.Dockerfile --build-context cartridge=../hello-cartridge -t metaverse-server .
# 실행: 엔진 설정을 /app/config/server-config.jsonc에 넣고, 카트리지 이름은 환경 변수 METAVERSE_CARTRIDGE,
#   계정 DB는 환경 변수 ACCOUNT_DATABASE_URL로 넘김. 카트리지 설정(cartridge-config.jsonc)은 빌드할 때 함께 들어감

FROM ubuntu:26.04 AS build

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
COPY . .
COPY --from=cartridge . /src/cartridge

# 다시 빌드할 때 vcpkg 라이브러리를 새로 컴파일하지 않도록 바이너리 캐시를 남김
RUN --mount=type=cache,target=/root/.cache/vcpkg \
    cmake --preset linux-release -DMETAVERSE_CARTRIDGE=/src/cartridge -DMETAVERSE_ENGINE_BUILD_TESTS=OFF \
    && cmake --build --preset linux-release \
    && mkdir /out \
    && cp build/linux-release/metaverse_server build/linux-release/libmetaverse_engine.so /out/ \
    && cp -r build/linux-release/cartridges /out/

FROM ubuntu:26.04

RUN useradd --system --no-create-home metaverse
WORKDIR /app
COPY --from=build /out/ /app/
# 실행 파일의 RUNPATH는 빌드 폴더를 가리키므로 엔진 라이브러리 위치를 알려 줌
ENV LD_LIBRARY_PATH=/app
USER metaverse
EXPOSE 12345
ENTRYPOINT ["/app/metaverse_server"]
CMD ["/app/config/server-config.jsonc"]
