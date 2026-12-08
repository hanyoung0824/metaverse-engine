# metaverse-engine

Claude Code로 구현해 나가는 웹 메타버스 엔진입니다. 브라우저에서 바로 접속하고, 저사양 기기에서도 돌아가는 것을 목표로 합니다.
네트워크는 [realtime-net](https://github.com/hanyoung0824/realtime-net) 위에서 동작합니다.

연결과 세션, 재접속은 realtime-net이 맡고, 이 엔진은 그 위에서 사용자, 공간, 엔티티, 동기화를 맡습니다.
특정 게임을 모르도록 유지하며, 게임 콘텐츠는 이 저장소를 서브모듈로 가져가는 쪽(예: marmalade-street)에 둡니다.

## 구성

```
external/realtime-net/  네트워크 계층 (git submodule). 연결, 세션, 재접속
protocol/               엔진 패킷 정의 (C++ 헤더, 타깃 metaverse::protocol)
server/                 엔진 서버 (C++, 타깃 metaverse::server)
database/schema.sql     엔진 DB 스키마 (계정, 소셜 로그인 연결)
compose.yaml            개발용 PostgreSQL
├── include/metaverse/server/  공개 헤더
├── src/
└── tests/
client/                 엔진 클라이언트 (TypeScript, 예정)
```

현재 서버에 있는 것:
- `EngineServer`: 로그인(`c2s::Login`)을 받아 세션과 `User`를 만들고, 세션이 끝나면 지움. 콘텐츠 서버는 이걸 상속함
- `Database`: PostgreSQL 작업을 DB 스레드에서 차례로 실행하고, 콜백은 네트워크 스레드에서 실행함
- `User`(세션에 묶인 입장 사용자), `UserManager`(사용자 목록, 닉네임 중복 확인, 브로드캐스트)

## 콘텐츠 서버 만들기

```cpp
class DetectiveServer : public metaverse::EngineServer
{
public:
    explicit DetectiveServer(std::string configPath) : EngineServer(std::move(configPath), contentProtocolVersion)
    {
        registerUserHandler<c2s::Chat>([this](const auto &user, const c2s::Chat &packet) { ... });
    }

protected:
    void onUserEntered(const std::shared_ptr<metaverse::User> &user) override { ... }
    void onUserLeft(const std::shared_ptr<metaverse::User> &user, realtimenet::SessionEndReason) override { ... }
};
```

- 콘텐츠 패킷 id는 `metaverse::firstContentPacketId`부터 씀. 엔진 패킷과 겹치지 않음
- 프로토콜 버전은 엔진과 콘텐츠를 합친 값(`makeProtocolVersion`). 클라이언트도 같은 값을 써야 접속됨
- 닉네임 규칙(`isValidNickname`): 1~12글자, 제어 문자 없음, 앞뒤 공백 없음
- DB: `main`에서 `run()` 전에 `startDatabase(접속 문자열)`을 부르고, 핸들러에서 `getDatabase().execute(job, callback)`을 씀

```cpp
getDatabase().execute(
    [id](pqxx::work &work) { return work.query_value<std::string>("SELECT options FROM accounts WHERE account_id = $1", pqxx::params{id}); },
    [user](std::optional<std::string> options) { /* 네트워크 스레드. 실패하면 nullopt */ });
```

  job은 DB 스레드에서 트랜잭션 안에서 실행되므로 User 같은 서버 객체를 만지지 않고, 필요한 값은 복사해 넘김
- 서버가 멈출 때 남은 DB 작업을 끝낸 뒤 `onServerStopped()`가 불림 (`onStop`은 엔진이 씀)
- 훅: `onUserEntered`, `onUserDisconnected`(재접속 대기), `onUserReconnected`, `onUserLeft`(목록에서 지운 뒤)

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

콘텐츠 쪽에서는 `add_subdirectory()`로 가져가 서버가 `metaverse::server`를 링크합니다. 이때 테스트는 기본으로 꺼집니다.
콘텐츠 저장소의 `vcpkg.json`에도 이 저장소의 의존성(`libpqxx` 포함)이 있어야 합니다.

## 기술

- 서버: C++, realtime-net (WebSocket)
- 클라이언트: TypeScript, Vite, 3D 라이브러리 (Babylon.js 또는 three.js, 미정)
