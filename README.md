# metaverse-engine

Claude Code로 구현해 나가는 웹 메타버스 엔진입니다. 브라우저에서 바로 접속하고, 저사양 기기에서도 돌아가는 것을 목표로 합니다.
네트워크는 [realtime-net](https://github.com/hanyoung0824/realtime-net) 위에서 동작합니다.

연결과 세션, 재접속은 realtime-net이 맡고, 이 엔진은 그 위에서 사용자, 공간, 엔티티, 동기화를 맡습니다.
특정 게임을 모르도록 유지하며, 게임 콘텐츠는 이 저장소를 서브모듈로 가져가는 쪽(예: marmalade-street)에 둡니다.

## 구성

```
external/realtime-net/  네트워크 계층 (git submodule). 연결, 세션, 재접속
server/                 엔진 서버 (C++, 타깃 metaverse::server)
├── include/metaverse/server/  공개 헤더
├── src/
└── tests/
client/                 엔진 클라이언트 (TypeScript, 예정)
```

현재 서버에 있는 것: `User`(세션에 묶인 입장 사용자), `UserManager`(사용자 목록, 닉네임 중복 확인, 브로드캐스트)

예정: 공간, 엔티티, 틱 루프, AOI, 이동 동기화, 클라이언트의 장면 동기화, 보간, 입력, 카메라, 아바타, 기본 UI

## 받기

realtime-net을 서브모듈로 포함하므로 `--recursive`로 클론합니다.

```
git clone --recursive https://github.com/hanyoung0824/metaverse-engine.git
```

## 빌드

CMake(3.25 이상), C++20 컴파일러, vcpkg를 씁니다.

```
export VCPKG_ROOT=<vcpkg 설치 경로>
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --test-dir build/linux-debug
```

콘텐츠 쪽에서는 `add_subdirectory()`로 가져가 서버가 `metaverse::server`를 링크합니다. 이때 테스트는 기본으로 꺼집니다.

## 기술

- 서버: C++, realtime-net (WebSocket, WebTransport 예정)
- 클라이언트: TypeScript, Vite, 3D 라이브러리 (Babylon.js 또는 three.js, 미정)
