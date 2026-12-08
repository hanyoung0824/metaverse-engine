# metaverse-engine

Claude Code로 구현해 나가는 웹 메타버스 엔진입니다. 브라우저에서 바로 접속하고, 저사양 기기에서도 돌아가는 것을 목표로 합니다.
네트워크는 [realtime-net](https://github.com/hanyoung0824/realtime-net) 위에서 동작합니다.

연결과 세션, 재접속은 realtime-net이 맡고, 이 엔진은 그 위에서 사용자, 공간, 엔티티, 동기화를 맡습니다.
특정 게임을 모르도록 유지합니다. 서버 실행 파일 `metaverse_server`는 엔진이 갖고, 게임 콘텐츠는 카트리지(공유 라이브러리)로 만들어 실행할 때 불러옵니다.
카트리지는 엔진과 나란히 둔 별도 저장소(예: marmalade-street)에 둡니다.

## 구성

```
external/realtime-net/  네트워크 계층 (git submodule). 연결, 세션, 재접속
protocol/               엔진 패킷 정의 (C++ 헤더, 타깃 metaverse::protocol)
server/                 엔진 서버 (C++, 공유 라이브러리 metaverse::server, 실행 파일 metaverse_server)
├── include/metaverse/server/  공개 헤더
├── src/                ServerMain.cpp, CartridgeLibrary.cpp는 실행 파일 쪽 (설정 읽기, 카트리지 불러오기)
└── tests/
cmake/                  metaverse_add_cartridge()
examples/hello-cartridge/  가장 작은 카트리지 예제와 콘솔 클라이언트(client/), 부하 테스트(loadtest/)
database/schema.sql     엔진 DB 스키마 (계정, 소셜 로그인 연결)
compose.yaml            개발용 PostgreSQL
client/                 엔진 클라이언트 (TypeScript, 예정)
```

현재 서버에 있는 것:
- `EngineServer`: 로그인(`c2s::Login`)을 받아 세션과 `User`를 만들고, 세션이 끝나면 지움. 게임 규칙은 끼운 `Cartridge`에 맡김
- `Cartridge`: 콘텐츠가 구현하는 인터페이스. 패킷 등록과 입장, 퇴장 훅
- `Database`: PostgreSQL 작업을 DB 스레드에서 차례로 실행하고, 콜백은 네트워크 스레드에서 실행함
- `User`(세션에 묶인 입장 사용자), `UserManager`(사용자 목록, 닉네임 중복 확인, 브로드캐스트)

## 카트리지 만들기

카트리지는 `metaverse::Cartridge`를 구현하고 `METAVERSE_CARTRIDGE(클래스)`로 진입점을 둔 공유 라이브러리입니다.
`examples/hello-cartridge/`가 전체 예제입니다.

```cpp
class DetectiveCartridge : public metaverse::Cartridge
{
public:
    std::string_view getName() const override { return "marmalade-street"; }
    std::uint8_t getProtocolVersion() const override { return 1; }

    void onLoad(metaverse::EngineServer &engine) override
    {
        m_engine = &engine;
        engine.registerUserHandler<c2s::Chat>([this](const auto &user, const c2s::Chat &packet) { ... });
    }

    void onUserEntered(const std::shared_ptr<metaverse::User> &user) override { ... }
    void onUserLeft(const std::shared_ptr<metaverse::User> &user, realtimenet::SessionEndReason) override { ... }

private:
    metaverse::EngineServer *m_engine = nullptr;
};

METAVERSE_CARTRIDGE(DetectiveCartridge)
```

카트리지는 엔진과 나란히 둔 별도 폴더(저장소)입니다. 엔진을 빌드할 때 그 폴더를 넘기면 함께 빌드됩니다.

```
~/projects/metaverse-engine/   이 저장소
~/projects/marmalade-street/   카트리지

cd ~/projects/metaverse-engine
cmake --preset linux-debug -DMETAVERSE_CARTRIDGE=../marmalade-street
cmake --build --preset linux-debug
```

카트리지 폴더의 `CMakeLists.txt`는 엔진이 `add_subdirectory()`로 읽습니다. `project()`는 필요 없고, `metaverse_add_cartridge()`를 부르면 됩니다.

```cmake
metaverse_add_cartridge(marmalade_cartridge NAME marmalade-street SOURCES MarmaladeCartridge.cpp CONFIG server-config.jsonc)
```

빌드하면 `build/<preset>/cartridges/<NAME>/`에 `<NAME>.so`(Windows는 `.dll`)와 `CONFIG`로 준 설정 파일이 생깁니다.
라이브러리 의존성은 엔진의 `vcpkg.json`에 있는 것만 쓸 수 있습니다.

서버는 설정 파일을 보고 카트리지를 고릅니다. 실행 파일을 다시 빌드하지 않고 설정만 바꿔 다른 카트리지를 띄울 수 있습니다.

```
build/linux-debug/metaverse_server build/linux-debug/cartridges/marmalade-street/server-config.jsonc
```

설정 파일 항목은 아래 "설정 파일"을 봅니다.

- 콘텐츠 패킷 id는 `metaverse::firstContentPacketId`부터 씀. 엔진 패킷과 겹치지 않음
- 프로토콜 버전은 엔진과 카트리지를 합친 값(`makeProtocolVersion`). 클라이언트도 같은 값을 써야 접속됨
- 닉네임 규칙(`isValidNickname`): 1~12글자, 제어 문자 없음, 앞뒤 공백 없음
- DB: 핸들러에서 `engine.getDatabase().execute(job, callback)`을 씀

```cpp
m_engine->getDatabase().execute(
    [id](pqxx::work &work) { return work.query_value<std::string>("SELECT options FROM accounts WHERE account_id = $1", pqxx::params{id}); },
    [user](std::optional<std::string> options) { /* 네트워크 스레드. 실패하면 nullopt */ });
```

  job은 DB 스레드에서 트랜잭션 안에서 실행되므로 User 같은 서버 객체를 만지지 않고, 필요한 값은 복사해 넘김
- 훅: `onUserEntered`, `onUserDisconnected`(재접속 대기), `onUserReconnected`, `onUserLeft`(목록에서 지운 뒤), `onServerStopped`(남은 DB 작업까지 끝난 뒤)
- 엔진과 카트리지는 같은 컴파일러, 같은 엔진 버전으로 빌드함. `Cartridge` 인터페이스가 바뀌면 `cartridgeApiVersion`이 올라가고, 예전 카트리지는 불러올 때 거부됨
- Windows에서 카트리지 DLL을 불러오는 것은 아직 확인하지 않음

예정: 공간, 엔티티, 틱 루프, AOI, 이동 동기화, 클라이언트의 장면 동기화, 보간, 입력, 카메라, 아바타, 기본 UI

## 설정 파일

서버 설정 파일은 카트리지마다 하나씩, 카트리지 폴더에 `server-config.jsonc`로 둡니다. 빌드하면 `cartridges/<이름>/`로 복사됩니다.
모든 항목에 기본값이 있어 바꿀 값만 적으면 되고, 모르는 키가 있으면 오타로 보고 시작하지 않습니다.

```jsonc
{
	// 필수. 이름이면 실행 파일 옆의 cartridges/<이름>/<이름>.so, 그 밖에는 이 파일 기준 경로 (예: "../my/foo.so")
	"cartridge": "marmalade-street",
	// 빼면 DB 없이 실행. 환경 변수 DATABASE_URL이 있으면 그 값이 우선 (운영 서버 비밀번호는 환경 변수로)
	"database": { "url": "postgresql://metaverse:metaverse@127.0.0.1:5432/metaverse" },
	// 연결 설정. 기본은 TCP, 포트 12345. 브라우저가 붙으려면 websocket
	"network": { "transport": "websocket" },
	// 빼면 콘솔에 info부터. "network"는 realtime-net, "app"은 엔진과 카트리지 로그
	"log": { "app": { "console": { "level": "debug" } } }
}
```

`"network"`, `"log"`의 전체 항목과 기본값은 [realtime-net README](https://github.com/hanyoung0824/realtime-net#설정-파일)에 있습니다.

| 파일 | 쓰는 곳 |
|---|---|
| `examples/hello-cartridge/server-config.jsonc` | hello 서버 |
| `examples/hello-cartridge/loadtest/loadtest-server-config.jsonc` | 부하 테스트용 hello 서버 (TCP, 수신 제한 높임) |
| `examples/hello-cartridge/client/client-config.jsonc` | hello 콘솔 클라이언트 |
| `marmalade-street/server/server-config.jsonc` | 마멀레이드 거리 서버 (개발용 DB 연결) |

## 받기

realtime-net을 서브모듈로 포함하므로 `--recursive`로 클론합니다.

```
git clone --recursive https://github.com/hanyoung0824/metaverse-engine.git
```

## 개발용 DB

Docker로 PostgreSQL을 띄웁니다. 처음 만들 때 `database/schema.sql`이 들어갑니다.

```
docker compose up -d
# postgresql://metaverse:metaverse@127.0.0.1:5432/metaverse
```

## 빌드

CMake(3.27 이상), C++20 컴파일러, vcpkg를 씁니다.

```
export VCPKG_ROOT=<vcpkg 설치 경로>
cmake --preset linux-debug
cmake --build --preset linux-debug
METAVERSE_TEST_DATABASE_URL=postgresql://metaverse:metaverse@127.0.0.1:5432/metaverse ctest --test-dir build/linux-debug
```

`METAVERSE_TEST_DATABASE_URL`이 없으면 DB 테스트는 건너뜁니다.

## 예제 실행

hello 서버는 포트 12345, WebSocket으로 뜹니다.

```
cd build/linux-debug
./metaverse_server cartridges/hello/server-config.jsonc
examples/hello-cartridge/client/hello_client      # 터미널마다 하나씩 띄워 닉네임을 입력하고 말하기
```

부하 테스트는 TCP, 수신 제한을 높인 설정으로 서버를 띄운 뒤 봇을 붙입니다.

```
./metaverse_server cartridges/hello/loadtest-server-config.jsonc
examples/hello-cartridge/loadtest/hello_loadtest --clients 100 --messages 50
```

## 기술

- 서버: C++, realtime-net (WebSocket)
- 클라이언트: TypeScript, Vite, 3D 라이브러리 (Babylon.js 또는 three.js, 미정)
