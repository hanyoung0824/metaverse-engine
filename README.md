# metaverse-engine

Claude Code로 구현해 나가는 웹 메타버스 엔진입니다. 브라우저에서 바로 접속하고, 저사양 기기에서도 돌아가는 것을 목표로 합니다.
네트워크는 [realtime-net](https://github.com/hanyoung0824/realtime-net) 위에서 동작합니다.

연결과 세션, 재접속은 realtime-net이 맡고, 이 엔진은 그 위에서 사용자, 공간, 엔티티, 동기화를 맡습니다.
특정 게임을 모르도록 유지합니다. 서버의 `main()`은 엔진이 갖고, 게임 콘텐츠는 카트리지로 끼웁니다.
카트리지는 엔진과 나란히 둔 별도 저장소(예: marmalade-street)에 둡니다.

## 구성

```
external/realtime-net/  네트워크 계층 (git submodule). 연결, 세션, 재접속
protocol/               엔진 패킷 정의 (C++ 헤더, 타깃 metaverse::protocol)
server/                 엔진 서버 (C++, 타깃 metaverse::server)
├── include/metaverse/server/  공개 헤더
├── src/                ServerMain.cpp는 실행 파일의 main() (타깃 metaverse::server_main)
└── tests/
cmake/                  metaverse_add_server()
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

카트리지는 `metaverse::Cartridge`를 구현하고 `metaverse::createCartridge()`를 정의한 라이브러리입니다.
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

std::unique_ptr<metaverse::Cartridge> metaverse::createCartridge()
{
    return std::make_unique<DetectiveCartridge>();
}
```

카트리지는 엔진과 나란히 둔 별도 폴더(저장소)입니다. 엔진을 빌드할 때 그 폴더를 가리키면 서버 실행 파일이 나옵니다.
다른 카트리지를 끼우려면 경로만 바꿉니다.

```
~/projects/metaverse-engine/   이 저장소
~/projects/marmalade-street/   카트리지

cd ~/projects/metaverse-engine
cmake --preset linux-debug -DMETAVERSE_CARTRIDGE=../marmalade-street
cmake --build --preset linux-debug
```

카트리지 폴더의 `CMakeLists.txt`는 엔진이 `add_subdirectory()`로 읽습니다. `project()`는 필요 없고, 라이브러리를 만들어 `metaverse_add_server()`를 부르면 됩니다.

```cmake
add_library(marmalade_cartridge STATIC ...)
target_link_libraries(marmalade_cartridge PUBLIC metaverse::server)
metaverse_add_server(marmalade_server CARTRIDGE marmalade_cartridge CONFIG server-config.jsonc)
```

실행 파일은 `build/<preset>/cartridge/` 아래에 생기고, `CONFIG`로 준 설정 파일이 옆에 복사됩니다.
라이브러리 의존성은 엔진의 `vcpkg.json`에 있는 것만 쓸 수 있습니다.

실행: `marmalade_server [config]`. 설정 파일의 `"database": { "url": ... }`로 DB에 접속하며, 환경 변수 `DATABASE_URL`이 있으면 그 값이 우선합니다.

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
- 지금은 빌드할 때 카트리지를 고름. 나중에 공유 라이브러리로 실행 중 바꿔 끼울 때도 `createCartridge()`가 진입점이 됨

예정: 공간, 엔티티, 틱 루프, AOI, 이동 동기화, 클라이언트의 장면 동기화, 보간, 입력, 카메라, 아바타, 기본 UI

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

CMake(3.25 이상), C++20 컴파일러, vcpkg를 씁니다.

```
export VCPKG_ROOT=<vcpkg 설치 경로>
cmake --preset linux-debug
cmake --build --preset linux-debug
METAVERSE_TEST_DATABASE_URL=postgresql://metaverse:metaverse@127.0.0.1:5432/metaverse ctest --test-dir build/linux-debug
```

`METAVERSE_TEST_DATABASE_URL`이 없으면 DB 테스트는 건너뜁니다.

## 예제 실행

빌드하면 각 실행 파일 옆에 설정 파일이 복사되고, 인자를 주지 않으면 그 파일(포트 12345, WebSocket)을 읽습니다.

```
cd build/linux-debug/examples/hello-cartridge
./hello_server
client/hello_client      # 터미널마다 하나씩 띄워 닉네임을 입력하고 말하기
```

부하 테스트는 TCP, 수신 제한을 높인 설정으로 서버를 띄운 뒤 봇을 붙입니다.

```
./hello_server loadtest/loadtest-server-config.jsonc
loadtest/hello_loadtest --clients 100 --messages 50
```


## 기술

- 서버: C++, realtime-net (WebSocket)
- 클라이언트: TypeScript, Vite, 3D 라이브러리 (Babylon.js 또는 three.js, 미정)
