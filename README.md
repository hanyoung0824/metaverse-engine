# metaverse-engine

Claude Code로 구현해 나가는 웹 메타버스 엔진입니다. 브라우저에서 바로 접속하고, 저사양 기기에서도 돌아가는 것을 목표로 합니다.
네트워크는 [realtime-net](https://github.com/hanyoung0824/realtime-net) 위에서 동작합니다.

연결과 세션, 재접속은 realtime-net이 맡고, 이 엔진은 그 위에서 사용자, 공간, 엔티티, 동기화를 맡습니다.
특정 게임을 모르도록 유지합니다. 게임 서버, 로그인 API 서버, 웹 페이지, 계정 DB, 도커 이미지와 개발 환경은 엔진이 갖고,
게임 콘텐츠는 카트리지로 만들어 끼웁니다. 서버 카트리지(공유 라이브러리)는 실행할 때 불러오고, 클라이언트 카트리지(TS 모듈)는 웹 페이지를 빌드할 때 붙입니다.
게임(서비스)마다 저장소를 하나 두고, 그 저장소가 카트리지와 배포(스테이징, 라이브)를 갖고 이 엔진을 서브모듈로 고정해 씁니다("서비스 저장소").

## 구성

```
server/                 게임 서버 (C++, 공유 라이브러리 metaverse::server, 실행 파일 metaverse_server)
├── include/metaverse/server/  공개 헤더
├── src/                main.cpp, CartridgeLibrary.cpp는 실행 파일 쪽 (설정 읽기, 카트리지 불러오기)
└── tests/
login-api/              로그인 API 서버 (Go, 모듈 하나). 게스트, 구글 로그인, 계정 연동, 입장권, 로그인 토큰 기한
web/                    브라우저 쪽 (TypeScript)
├── app/                웹 페이지 (Vite). 접속, 로그인, 닉네임, 환영 인사. 게임 화면은 클라이언트 카트리지
├── client/             클라이언트 부품 (@metaverse/client). 게임 서버 접속, 로그인 API 호출, 위치 동기화 상태. 엔진 패킷과 패킷 형식도 다시 내보냄. 화면 없음
└── world/              3D 월드 (Babylon.js, @metaverse/world). 맵, 아바타, 애니메이션, 이동, 카메라, 소리
protocol/               엔진 패킷 (protocol/README.md)
├── include/            C++ 정의 (헤더만, 타깃 metaverse::protocol)
├── ts/                 TS 정의 (@metaverse/protocol). 패킷 형식은 realtime-net의 ts/ (@realtime-net/client)
└── vectors/            골든 바이트. C++과 TS 테스트가 같은 파일로 확인
examples/hello-cartridge/  가장 작은 서버 카트리지 (월드만 켬). 엔진만 받아 띄워 볼 때, 새 카트리지의 출발점
external/realtime-net/  네트워크 계층 (git submodule). 연결, 세션, 재접속
cmake/                  metaverse_add_cartridge()
database/account.sql    공용 계정 DB 스키마 (계정, 로그인 방식, 로그인 토큰). 로그인 API 서버만 씀
database/service.sql    서비스 DB 스키마 (플레이어 닉네임과 옵션, 쓴 입장권). 서비스마다 하나, 게임 서버만 씀
database/docker/        도커 postgres가 처음 뜰 때 서비스 DB와 그 사용자를 만드는 스크립트
docker/                 이미지 만드는 법: 게임 서버, 로그인 API 서버, 웹 클라이언트 (Dockerfile, Caddyfile). 서비스 저장소의 배포가 씀
deploy/dev/             개발 환경 (DB compose, 서버 설정, start.sh). 실제 값은 .env
```

현재 서버에 있는 것:
- `EngineServer`: 로그인 API 서버가 준 입장권으로 로그인을 받아 세션을 시작하고, 닉네임이 정해지면 `User`를 만들어 입장시킴. 게임 규칙은 끼운 `Cartridge`에 맡김
- `Cartridge`: 콘텐츠가 구현하는 인터페이스. 패킷 등록과 입장, 퇴장 훅
- `Database`: PostgreSQL 작업을 DB 스레드에서 차례로 실행하고, 콜백은 네트워크 스레드에서 실행함
- `User`(세션에 묶인 입장 사용자, 계정 id `getUserId()`), `UserManager`(입장한 사용자 목록, 닉네임 중복 확인, 브로드캐스트)
- `World`: 3D 위치 동기화. 카트리지가 `onLoad()`에서 `engine.enableWorld(WorldSettings)`로 켬. 입장한 사용자에게 엔티티를 주고, `Move`를 속도(`maxSpeed`), 범위(`boundsMin`, `boundsMax`), 횟수로 검사해 받아들이고, 바뀐 자세를 `snapshotInterval`(기본 50ms, 20Hz)마다 묶어 `WorldSnapshot`으로 보냄. 서버 전체가 한 공간

## 로그인

계정은 여러 서비스(게임)가 같이 씁니다. 한 번 로그인하면 계정 하나로 모든 서비스에 들어가고, 닉네임 같은 서비스별 정보는 서비스마다 따로 둡니다.

- 로그인 API 서버 `login-api/` (Go, HTTP): 공용 계정 DB(`metaverse_account`)를 혼자 씀. 게스트, 구글 로그인과 계정 연동. 성공하면 로그인 토큰을 쿠키로 심고, 게임에 들어갈 때 그 서비스용 입장권을 서명해 줌
- 게임 서버 `metaverse_server` (WebSocket): 자기 서비스 DB(`metaverse_service`)만 씀. 입장권을 공개 키로 확인하고 닉네임, 입장을 처리함. 계정 DB, 쿠키, 구글은 모름
- 사용자 ID는 계정 DB의 `account_id`이고 모든 서비스에서 같습니다. 닉네임은 서비스마다 정합니다

```
브라우저 ──POST /auth/guest, /auth/social──▶ 로그인 API 서버   쿠키(로그인 토큰) 받음
브라우저 ──POST /auth/ticket { service } (쿠키)▶ 로그인 API 서버   그 서비스용 입장권(1분, 한 번, 서명) 받음
브라우저 ──TicketLogin(입장권)─────────────▶ 게임 서버     서명, 서비스, 기한 확인 → LoginResult(userId, 방식, 닉네임)
```

로그인 API (`login-api/internal/api/api.go`). 본문은 JSON이고 POST는 `Content-Type: application/json`이어야 합니다.

| 요청 | 하는 일 | 응답 |
|---|---|---|
| `GET /auth/options` | 이 서버가 받는 로그인 방식 | `{ guest, google }` |
| `GET /auth/me` | 쿠키의 계정 | `{ account }`, 없으면 401 `NotLoggedIn` |
| `POST /auth/guest` | 새 게스트 계정 | `{ account }` + 쿠키, 게스트를 받지 않으면 403 `GuestLoginDisabled` |
| `POST /auth/social` `{ provider, credential }` | 소셜 로그인. 처음 보는 계정이면 만듦 | `{ account }` + 쿠키, 401 `InvalidCredential` |
| `POST /auth/link` `{ provider, credential }` | 게스트 계정을 소셜 계정으로 바꿈 | `{ account }`, 409 `NotGuest`, `AccountInUse` |
| `POST /auth/ticket` `{ service }` | 그 서비스의 게임 서버 입장권 | `{ ticket, account }`, 모르는 서비스면 400 `UnknownService`, 게스트를 받지 않는 서버의 게스트 계정이면 403 `GuestLoginDisabled` |
| `POST /auth/logout` | 쿠키의 로그인 토큰을 지움 | `{}` |

`account`는 `{ "userId": "123", "provider": 0 }`입니다(provider 0 게스트, 1 구글). 닉네임은 서비스마다 달라서 게임 서버가 `LoginResult`로 알려 줍니다.

게임 서버 패킷:

| 순서 | 클라이언트 → 서버 | 서버 → 클라이언트 |
|---|---|---|
| 1 | `TicketLogin(입장권)` | `LoginResult(결과, userId, 방식, 닉네임)` |
| 2 | 닉네임이 비어 있으면 `SetNickname(닉네임)` | `SetNicknameResult`. 성공하면 입장 (`onUserEntered`) |

월드를 켠 카트리지에서 입장한 뒤 오가는 패킷 (`WorldPackets.hpp`, `world-protocol.ts`). 좌표는 미터, Y가 위, 방향은 Y축 둘레 라디안:

| 클라이언트 → 서버 | 서버 → 클라이언트 |
|---|---|
| | 입장, 재접속하면 `WorldEntered(내 엔티티 id, 자세)`, 이미 있던 사람마다 `PlayerJoined(엔티티 id, userId, 닉네임, 자세)` |
| `Move(자세)` 움직이는 동안 초당 20번쯤 | 거부하면 본인에게 `MoveRejected(서버 자세)` |
| | 주기마다 `WorldSnapshot(서버 시각, [엔티티 id, 자세]…)`, 나가면 `PlayerLeft(엔티티 id)` |

- 로그인 토큰: 쿠키 `metaverse_login`에 `HttpOnly; SameSite=Strict; Path=/auth`로 둡니다. 페이지의 JS는 읽지 못합니다. 브라우저마다 하나씩 생기고, DB(`login_tokens`)에는 SHA-256만 둡니다. HTTPS로 서비스하면 설정의 `cookie.secure`를 켭니다
- 로그인 토큰 기한: 마지막으로 쓴 뒤 30일(`loginTokenIdleSeconds`)이 지나거나 만든 뒤 1년(`loginTokenLifetimeSeconds`)이 지나면 서버가 받지 않습니다(401 `NotLoggedIn`, 쿠키도 지움). 쓸 때마다(`/auth/me`, `/auth/ticket`, `/auth/link`) 마지막 사용 시각이 갱신되므로, 자주 들어오는 사람은 1년까지 다시 로그인하지 않습니다. 쿠키 수명(`Max-Age`)은 `loginTokenLifetimeSeconds`입니다. 기한이 지난 토큰 행은 게스트를 만들 때와 소셜 로그인으로 토큰을 줄 때 같은 트랜잭션에서 DB에서 지웁니다
- 입장권: 로그인 API 서버가 Ed25519 서명 키(`TICKET_SIGNING_KEY`)로 (계정 id, 로그인 방식, 서비스 이름, 만료 시각, 무작위 nonce)에 서명한 값입니다. 형식은 `login-api/internal/ticket/ticket.go` 맨 위에 있습니다. 게임 서버는 공개 키(`TICKET_PUBLIC_KEYS`)로 서명을 확인하고, 자기 서비스 이름과 같은지, 1분(`ticketLifetimeSeconds`) 안인지 봅니다(두 서버 시계 차이로 30초까지 더 받음). 한 번만 쓰게 하려고 쓴 입장권의 nonce를 서비스 DB(`used_tickets`)에 남깁니다. 다른 서비스용 입장권으로는 들어올 수 없습니다
- 입장권 키: `login-api keygen`으로 한 쌍을 만듭니다. 서명 키는 로그인 API 서버만 갖고, 공개 키는 모든 게임 서버에 넣습니다. 키를 바꿀 때는 게임 서버에 새 공개 키와 옛 공개 키를 함께 넣고(`TICKET_PUBLIC_KEYS`는 쉼표로 여러 개), 로그인 API 서버의 서명 키를 바꾼 뒤, 옛 공개 키를 뺍니다
- 서비스 이름: 소문자, 숫자, `-`만 씁니다(예: `marmalade-street`). 로그인 API 서버는 설정 `services`(또는 `LOGIN_SERVICES`)에 있는 서비스에만 입장권을 주고, 게임 서버(`SERVICE_NAME`)와 웹 페이지(빌드할 때 `SERVICE_NAME`)는 같은 이름을 씁니다
- 게스트: 로그인 토큰이 유일한 열쇠라 쿠키를 지우면 그 계정에는 다시 들어올 수 없습니다
- 게스트 허용: 로그인 API 서버 설정 `"auth": { "guest": { "enabled": false } }`로 끕니다(없으면 켜짐). 끄면 새 게스트 계정을 만들지 않고, 이미 있는 게스트 계정에도 입장권을 주지 않습니다. 그 계정은 구글과 연동하면 다시 들어옵니다. 웹 페이지는 `/auth/options`를 보고 게스트 버튼을 숨깁니다. dev는 켜고 스테이징은 끕니다
- 구글: 클라이언트가 구글 로그인으로 받은 ID 토큰을 보내면, 로그인 API 서버가 구글 공개 키로 서명, 발급자, 대상(client ID), 만료를 확인합니다. 처음 보는 구글 계정이면 구글 계정 id(`sub`)로 새 계정을 만듭니다. ID 토큰 자체는 저장하지 않습니다
- 연동: 계정 하나에 로그인 수단은 하나입니다. 게스트 계정을 연동하면 소셜 계정으로 바뀌고, 그 뒤로는 그 소셜 로그인으로도 같은 계정에 들어옵니다. 쿠키는 그대로 씁니다
- CSRF: 쿠키가 `SameSite=Strict`이고 POST는 JSON만 받으므로 다른 사이트에서 요청을 보낼 수 없습니다
- 같은 계정은 한 번에 한 연결만 (`AccountInUse`). `TicketLogin`의 `replaceExisting`을 켜고 새 입장권으로 다시 보내면 기존 세션을 끝내고(그쪽은 `Kicked`) 들어갑니다. 웹 클라이언트는 예/아니오로 먼저 묻습니다. 닉네임은 한 번 정하면 바꾸지 않고, 그 서비스 안에서 유일합니다
- 닉네임을 정하기 전에는 입장하지 않으므로 카트리지 패킷과 훅이 오지 않습니다
- 페이지와 로그인 API 서버는 같은 출처여야 쿠키가 따라갑니다. 개발 중에는 Vite가 `/auth`를 로그인 API 서버로, `/ws`를 게임 서버로 넘기고, 스테이징에서는 웹 이미지의 Caddy가 같은 일을 합니다

## 클라이언트 라이브러리

`web/client/`는 웹 클라이언트(`web/app/`)와 클라이언트 카트리지가 가져다 쓰는 TypeScript 라이브러리입니다. 화면은 없습니다.
npm에 올리지 않고 TS 소스를 그대로 씁니다. 웹 페이지는 빌드할 때 이 소스를 직접 가리키고, 카트리지는 타입 확인용으로 `"@metaverse/client": "file:../external/metaverse/web/client"`를 둡니다.
엔진 패킷 정의(`protocol/ts`, `@metaverse/protocol`)와 realtime-net 브라우저 클라이언트(`external/realtime-net/client/ts`, `@realtime-net/client`: 패킷 형식, 접속, 하트비트, 재접속)를 가져다 쓰고 함께 다시 내보내므로, 쓰는 쪽은 `@metaverse/client` 하나만 가져옵니다. 두 패키지는 경로 별칭으로 찾으므로, `@metaverse/client`를 타입 확인하는 tsconfig와 빌드하는 vite 설정에 같은 별칭이 있어야 합니다(`web/app/tsconfig.json`, `web/app/vite.config.ts` 참고).

- `AuthClient`: 로그인 API. 게스트, 구글 로그인, 계정 연동, 로그아웃, 입장권. 쿠키는 브라우저가 들고 다님
- `EngineClient`: 게임 서버 접속, 입장권 로그인, 닉네임. 콘텐츠 패킷은 `on()`과 `send()`로 주고받음
- `Client` (realtime-net에서 다시 내보냄, `EngineClient.connection`): ClientHello, 하트비트, 끊기면 다시 접속하고 세션을 이어 감
- `definePacket()`: 콘텐츠 패킷 형식 정의. 서버 C++ 패킷과 같은 순서로 읽고 씀 (uint16, int32, float32, uint64는 bigint, 문자열은 UTF-8)
- `renderGoogleButton()`: 구글 로그인 버튼을 그리고 ID 토큰을 넘김
- `ClientCartridge`: 클라이언트 카트리지가 내보내는 모양 (제목, 콘텐츠 프로토콜 버전, 입장 뒤 게임 화면을 그리는 `enter()`)

```ts
const auth = new AuthClient(); // 같은 출처의 /auth
const client = new EngineClient({ url: 'ws://127.0.0.1:12345', contentProtocolVersion: 1 });
client.onEntered = (user) => console.log(`${user.nickname} 입장`);
await client.connect();
if (!(await auth.me())) await auth.loginAsGuest(); // 또는 auth.loginWithGoogle(idToken)
const login = await client.loginWithTicket(await auth.ticket('my-game')); // 서비스 이름
if (!login.nickname) await client.setNickname('셜록');
```

엔진 패킷을 바꾸면 `protocol/`(C++과 TS)을, 패킷 형식을 바꾸면 realtime-net(`packet/`과 `ts/`)을, 접속 인사, 하트비트, 재접속 규칙을 바꾸면 realtime-net(C++ `network/`, `server/`, `client/`와 TS `ts/`)을 같이 바꿉니다. 테스트는 Node 22 이상에서 돌립니다.

```
cd web/client
npm install
npm run check
npm test
# 실제 서버로 로그인 흐름까지 (DB가 켜진 게임 서버와 로그인 API 서버를 띄운 뒤)
METAVERSE_TEST_SERVER_URL=ws://127.0.0.1:12345 METAVERSE_TEST_LOGIN_URL=http://127.0.0.1:8080 npm test
```

## 3D 월드

서버 카트리지가 `onLoad()`에서 월드를 켜면, 입장한 사용자는 모두 한 공간에 들어가 위치를 주고받습니다. 위치의 주인은 서버입니다.

```cpp
metaverse::WorldSettings world;
world.spawn = {{0, 0, 0}, 0, metaverse::Motion::Idle};
world.boundsMin = {-24.75f, -1, -24.75f};
world.boundsMax = {24.75f, 5, 24.75f};
world.maxSpeed = 7; // 달리기를 포함한 가장 빠른 속도(m/s)
engine.enableWorld(world);
```

클라이언트에서는 `client.world`(`WorldClient`)가 접속할 때부터 월드 패킷을 받아 두고, 다른 사람의 자세를 서버 시각 기준으로 100ms 늦게 보간합니다.
`web/world`(`@metaverse/world`)는 그걸 Babylon.js로 그립니다. 클라이언트 카트리지의 `enter()`에서 부릅니다.

```ts
import { createWorld } from '@metaverse/world';

async enter({ client, user, root }) {
    await createWorld({
        client, user, root,
        map: '/cartridge/assets/maps/town.glb',
        avatar: { url: '/cartridge/assets/characters/hero.glb' }, // 클립 Idle, Walk, Run
        sounds: { footsteps: ['/cartridge/assets/audio/step-1.mp3'], bgm: '/cartridge/assets/audio/theme.mp3' },
        walkSpeed: 2,
        runSpeed: 5, // 서버 maxSpeed보다 작게
    });
}
```

- 리소스는 glTF 2.0 바이너리(`.glb`), Y-up, 1단위 1m, 앞쪽 +Z입니다. 장면도 오른손 좌표계라 glTF 좌표와 서버 좌표가 같습니다
- 맵에서 이름이 `collider`로 시작하는 메시는 충돌에만 쓰고 숨깁니다. 없으면 보이는 메시로 충돌합니다. 맵이나 아바타를 주지 않으면 바닥 판과 캡슐을 그립니다
- 조작: WASD 또는 방향키, Shift로 달리기, 마우스 끌기로 카메라 회전, 휠로 거리
- 소리는 브라우저 규칙 때문에 페이지를 처음 누르거나 키를 누른 뒤에 납니다
- 카트리지 리소스 폴더는 `.env`의 `CARTRIDGE_ASSETS_DIR`이고, 웹 페이지가 `/cartridge/assets/...`로 내보냅니다
- `createWorld()`가 돌려주는 `WorldView`는 `engine`, `scene`, `camera`를 열어 두고, 서버 없이 아바타를 붙이는 `addAvatar()`가 있습니다(시험, 성능 측정용)

## 웹 페이지

`web/app/`는 브라우저로 여는 게임 페이지입니다. 접속, 로그인(게스트, 구글, 저장된 로그인, 계정 연동), 닉네임, "~님 환영합니다"까지 엔진이 맡고,
입장한 뒤의 게임 화면은 클라이언트 카트리지가 `#game` 자리에 그립니다. 어떤 카트리지를 붙일지는 `.env`의 `CARTRIDGE_CLIENT_SOURCE_DIR`가 정합니다.
없으면 빈 카트리지(`web/app/src/default-cartridge.ts`)로 접속과 로그인만 확인할 수 있습니다.

```ts
// <카트리지>/client/src/index.ts
import type { ClientCartridge } from '@metaverse/client';

const cartridge: ClientCartridge = {
    title: 'My Game',
    contentProtocolVersion: 1, // 서버 카트리지의 getProtocolVersion()과 같게
    enter({ client, user, root }) {
        root.textContent = `${user.nickname}의 방`; // 패킷은 client.on(), client.send()
    },
};
export default cartridge;
```

개발 중에는 `deploy/dev/start.sh`가 Vite 개발 서버로 띄우고(`/auth`는 로그인 API 서버, `/ws`는 게임 서버로 넘김), 스테이징에서는 빌드한 파일을 Caddy가 내보냅니다.

`.env`의 값 중 웹 페이지에 들어가는 것(`GOOGLE_LOGIN_CLIENT_ID`, `SERVER_URL`)은 빌드한 JS에 그대로 실려 누구나 볼 수 있습니다. 비밀 값은 넣지 않습니다.
구글 로그인은 페이지 주소가 구글 콘솔의 "승인된 JavaScript 원본"에 있어야 동작합니다.

## 카트리지 만들기

카트리지는 `metaverse::Cartridge`를 구현하고 `METAVERSE_CARTRIDGE(클래스)`로 진입점을 둔 공유 라이브러리입니다.
가장 작은 예제는 `examples/hello-cartridge/`입니다(월드만 켬). dev 환경의 기본 카트리지이기도 합니다.

```cpp
class DetectiveCartridge : public metaverse::Cartridge
{
public:
    std::string_view getName() const override { return "detective"; }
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

카트리지는 서비스 저장소에 둡니다. 서비스 저장소는 이 엔진을 `external/metaverse` 서브모듈로 특정 태그에 고정하고, 엔진을 빌드할 때 카트리지 폴더를 넘겨 함께 빌드합니다.
엔진을 고쳐도 서비스는 서브모듈을 올리기 전까지 고정한 버전으로 빌드됩니다.

```
my-game/                     서비스 저장소 (비공개여도 됨)
├── CMakeLists.txt           서버 카트리지 (아래 metaverse_add_cartridge)
├── server/                  서버 카트리지 소스
├── client/                  클라이언트 카트리지 (src/index.ts)
├── assets/                  맵, 캐릭터, 소리
├── deploy/staging/          스테이징 compose (엔진의 docker/, database/를 씀)
└── external/metaverse/      이 저장소 (git submodule, 태그 고정)

cd my-game/external/metaverse
cmake --preset linux-debug -DMETAVERSE_CARTRIDGE=../..
cmake --build --preset linux-debug
```

여러 카트리지는 `;`로 구분해 한 번에 빌드합니다(`-DMETAVERSE_CARTRIDGE="../my-game;../other-game"`). 상대 경로는 엔진 폴더 기준입니다. 카트리지 없이 빌드하면 엔진과 테스트만 나옵니다.

카트리지 폴더의 `CMakeLists.txt`는 엔진이 `add_subdirectory()`로 읽습니다. `project()`는 필요 없고, `metaverse_add_cartridge()`를 부르면 됩니다.

```cmake
metaverse_add_cartridge(detective_cartridge NAME detective SOURCES DetectiveCartridge.cpp CONFIG cartridge-config.jsonc)
```

빌드하면 `build/<preset>/cartridges/<NAME>/`에 `<NAME>.so`(Windows는 `.dll`)와 `CONFIG`로 준 카트리지 설정(`cartridge-config.jsonc`)이 생깁니다.
라이브러리 의존성은 엔진의 `vcpkg.json`에 있는 것만 쓸 수 있습니다.

서버는 엔진 설정의 `"cartridge"`나 환경 변수 `METAVERSE_CARTRIDGE`를 보고 카트리지를 고릅니다. 실행 파일을 다시 빌드하지 않고 다른 카트리지를 띄울 수 있습니다.

```
METAVERSE_CARTRIDGE=detective build/linux-debug/metaverse_server deploy/dev/server-config.jsonc
```

보통은 `deploy/dev/start.sh`가 `.env`의 `CARTRIDGE_NAME`로 이렇게 띄웁니다.

설정 파일 항목은 아래 "설정 파일"을 봅니다.

- 콘텐츠 패킷 id는 `metaverse::firstContentPacketId`부터 씀. 엔진 패킷과 겹치지 않음. 서버 카트리지와 클라이언트 카트리지가 같은 서비스 저장소에 있으면 콘텐츠 패킷을 커밋 하나로 함께 고칠 수 있음
- 프로토콜 버전은 엔진과 카트리지를 합친 값(`makeProtocolVersion`). 클라이언트도 같은 값을 써야 접속됨
- 닉네임 규칙(`isValidNickname`): 1~12글자, 제어 문자 없음, 앞뒤 공백 없음
- 서비스 DB: 핸들러에서 `engine.getDatabase().execute(job, callback)`을 씀. 이 서비스만 쓰는 DB라 게임 데이터 테이블도 여기에 둠(엔진 테이블 `players`, `used_tickets`와 이름이 겹치지 않게). 공용 계정 DB에는 닿지 않음

```cpp
m_engine->getDatabase().execute(
    [id](pqxx::work &work) { return work.query_value<std::string>("SELECT options FROM players WHERE account_id = $1", pqxx::params{id}); },
    [user](std::optional<std::string> options) { /* 네트워크 스레드. 실패하면 nullopt */ });
```

  job은 DB 스레드에서 트랜잭션 안에서 실행되므로 User 같은 서버 객체를 만지지 않고, 필요한 값은 복사해 넘김
- 훅: `onUserEntered`, `onUserDisconnected`(재접속 대기), `onUserReconnected`, `onUserLeft`(목록에서 지운 뒤), `onServerStopped`(남은 DB 작업까지 끝난 뒤)
- 카트리지 설정: `engine.getCartridgeConfig()`(JSON 객체). 게임 DB 접속 같은 콘텐츠 설정을 `cartridge-config.jsonc`에 둠. 엔진은 내용을 보지 않음
- 엔진과 카트리지는 같은 컴파일러, 같은 엔진 버전으로 빌드함. `Cartridge` 인터페이스가 바뀌면 `cartridgeApiVersion`이 올라가고, 예전 카트리지는 불러올 때 거부됨
- Windows에서 카트리지 DLL을 불러오는 것은 아직 확인하지 않음

예정: 공간, 엔티티, 틱 루프, AOI, 이동 동기화, 클라이언트의 장면 동기화, 보간, 입력, 카메라, 아바타, 기본 UI

## 설정 파일

서버 설정은 엔진 설정과 카트리지 설정 둘로 나뉩니다.

- 엔진 설정 `server-config.jsonc`: 네트워크, 로그. 엔진이 환경(dev, 스테이징)마다 하나씩 가짐
- 카트리지 설정 `cartridge-config.jsonc`: 게임 DB 같은 콘텐츠 설정. 카트리지 폴더에 두고, 빌드하면 `cartridges/<이름>/`로 복사됨

엔진 설정은 모든 항목에 기본값이 있어 바꿀 값만 적으면 되고, 모르는 키가 있으면 오타로 보고 시작하지 않습니다.
카트리지, 서비스 DB, 서비스 이름, 입장권 공개 키는 보통 파일에 적지 않고 환경 변수로 넘깁니다(아래 "실행 환경").

```jsonc
{
	// 불러올 카트리지. 이름이면 실행 파일 옆의 cartridges/<이름>/<이름>.so, 그 밖에는 이 파일 기준 경로
	// 환경 변수 METAVERSE_CARTRIDGE가 있으면 그 값이 우선. 둘 다 없으면 시작하지 않음
	"cartridge": "my-game",
	// 서비스 DB. 이 서비스만 씀. 빼면 DB 없이 실행(로그인 불가). 환경 변수 SERVICE_DATABASE_URL이 있으면 그 값이 우선
	"database": { "service": "postgresql://metaverse_service:<비밀번호>@127.0.0.1:5432/metaverse_service" },
	// 이 서비스의 이름과 입장권 공개 키들(login-api keygen의 둘째 줄). 빼면 로그인을 받지 않음
	// 환경 변수 SERVICE_NAME, TICKET_PUBLIC_KEYS(쉼표로 구분)가 있으면 그 값이 우선
	"login": { "service": "my-game", "ticketKeys": ["<공개 키>"] },
	// 연결 설정. 기본은 TCP, 포트 12345. 브라우저가 붙으려면 websocket
	"network": { "transport": "websocket" },
	// 빼면 콘솔에 info부터. "network"는 realtime-net, "app"은 엔진과 카트리지 로그
	"log": { "app": { "console": { "level": "debug" } } }
}
```

`"network"`, `"log"`의 전체 항목과 기본값은 [realtime-net README](https://github.com/hanyoung0824/realtime-net#설정-파일)에 있습니다.
로그인 API 서버 설정 항목은 `login-api/main.go` 맨 위에 있습니다.

## 실행 환경 (dev, 스테이징)

dev는 이 저장소의 `deploy/dev`에, 스테이징(과 라이브)은 서비스 저장소의 `deploy/`에 둡니다. 둘 다 같은 모양의 폴더이고, 저장소에는 틀만 두고 실제 값은 각 폴더의 `.env`(저장소에 올리지 않음)에만 둡니다.

```
deploy/dev/                    compose.yaml (DB)     server-config.jsonc  login-api-config.jsonc  .env.example  start.sh
<서비스 저장소>/deploy/staging/  compose.yaml (전부)   server-config.jsonc  login-api-config.jsonc  .env.example
```

| | dev | 스테이징 |
|---|---|---|
| 실행 | `deploy/dev/start.sh`. DB만 도커, 서버와 웹은 이 PC에서 직접 | 서비스 저장소의 `deploy/staging`에서 `docker compose up -d --build`. 전부 도커 |
| 게임 서버 | `cmake` 디버그 빌드 | 릴리스 이미지 (`docker/server.Dockerfile`) |
| 로그인 API 서버 | `go build`로 `build/login-api/login-api`를 만들어 실행 | 이미지 (`docker/login-api.Dockerfile`, Go 빌드 단계 + distroless 실행 단계) |
| 웹 페이지 | Vite 개발 서버 | 빌드한 파일 + Caddy (`docker/web.Dockerfile`, `docker/Caddyfile`) |
| DB (postgres 하나) | `127.0.0.1:5432` | `127.0.0.1:5433` (Tailscale로 넘겨 다른 기기에서 봄) |
| 계정 DB / 사용자 | `metaverse_account` / `metaverse` | 같음 |
| 서비스 DB / 사용자 | `metaverse_service` / `metaverse_service` (계정 DB에는 접속 못 함) | 같음 |
| 로그인 API 서버 주소, 쿠키 | `127.0.0.1:8080`, Secure 끔 | 컨테이너 안 `0.0.0.0:8080`, Secure 켬 (HTTPS) |

두 `.env`는 같은 이름을 씁니다. 경로는 그 `.env`가 있는 폴더 기준입니다. 카트리지 네 줄은 dev에만 있고, 스테이징은 서비스 저장소 안의 카트리지를 compose가 직접 가리킵니다.

| 이름 | 뜻 |
|---|---|
| `CARTRIDGE_SOURCE_DIR` | (dev) 띄울 카트리지 폴더 (`CMakeLists.txt`가 있는 곳). 기본은 `examples/hello-cartridge` |
| `CARTRIDGE_NAME` | (dev) 서버가 불러올 카트리지 이름 |
| `CARTRIDGE_CLIENT_SOURCE_DIR` | (dev) 웹 페이지에 붙일 클라이언트 카트리지 폴더. 비우면 빈 카트리지 |
| `CARTRIDGE_ASSETS_DIR` | (dev) 카트리지 리소스 폴더(맵, 캐릭터, 소리). 웹 페이지가 `/cartridge/assets/...`로 내보냄. 없으면 내보내지 않음 |
| `GOOGLE_LOGIN_CLIENT_ID` | 구글 로그인 웹 클라이언트 ID (공개 값) |
| `SERVICE_NAME` | 이 서비스의 이름 (소문자, 숫자, `-`). 로그인 API 서버, 게임 서버, 웹 페이지가 같이 씀 |
| `ACCOUNT_DB_PASSWORD` | 계정 DB 비밀번호 |
| `SERVICE_DB_PASSWORD` | 서비스 DB 비밀번호. 계정 DB와 다르게 둠 |
| `TICKET_SIGNING_KEY`, `TICKET_PUBLIC_KEY` | 입장권 키 한 쌍 (`login-api keygen`). 서명 키는 비밀. dev는 비우면 `start.sh`가 실행할 때마다 만듦 |
| `WEB_ADDRESS`, `WEB_PORT` | 웹 페이지를 열 주소와 포트 (dev 기본 127.0.0.1:5173, 스테이징 기본 127.0.0.1:8088) |

`start.sh`와 스테이징 compose는 이 값으로 환경 변수를 만들어 서버에 넘깁니다. 로그인 API 서버에는 `ACCOUNT_DATABASE_URL`, `GOOGLE_LOGIN_CLIENT_ID`, `TICKET_SIGNING_KEY`, `LOGIN_SERVICES`, 게임 서버에는 `METAVERSE_CARTRIDGE`, `SERVICE_DATABASE_URL`, `SERVICE_NAME`, `TICKET_PUBLIC_KEYS`, 웹 페이지 빌드에는 `GOOGLE_LOGIN_CLIENT_ID`, `SERVICE_NAME`입니다. 그래서 설정 파일에는 비밀 값이 들어가지 않습니다.

### dev

```
cp deploy/dev/.env.example deploy/dev/.env   # 처음 한 번. 값을 채움
deploy/dev/start.sh                          # DB를 띄우고, 게임 서버를 빌드하고, 서버 셋을 띄움. Ctrl+C로 멈춤
```

웹 페이지는 http://127.0.0.1:5173 입니다. DB는 아래 "DB 보기"를 참고합니다.

### 스테이징

```
인터넷 → 앞단 리버스 프록시(HTTPS, WebSocket 머리글) → web (Caddy: 웹 페이지, /auth → login-api, /ws → server) → postgres
```

```
cd <서비스 저장소>/deploy/staging
cp .env.example .env          # 처음 한 번. 값을 채움
docker compose up -d --build  # 바뀐 것만 다시 빌드해 교체. DB는 볼륨에 남음
docker compose logs -f server
docker compose down           # 내리기. DB까지 지우려면 down -v
```

서비스 저장소의 compose는 엔진 서브모듈(`external/metaverse`)의 `docker/*.Dockerfile`로 이미지를 빌드하고, `database/`의 스키마와 스크립트를 postgres에 끼웁니다. 카트리지는 이름 붙은 빌드 컨텍스트로 넘깁니다(게임 서버 `cartridge`, 웹 `cartridge-client`, `cartridge-assets`). 각 Dockerfile 맨 위에 넘기는 법이 있습니다.

이미지에는 설정도 비밀번호도 들어가지 않습니다. 설정 파일은 실행할 때 컨테이너에 끼워 넣고, 값은 환경 변수로 넘깁니다.

게임 서버 이미지는 엔진과 카트리지를 따로 된 단계로 빌드합니다(`docker/server.Dockerfile`). 엔진 이미지(`metaverse_server`, 엔진 라이브러리) 위에 카트리지 폴더(`cartridges/<이름>/`)만 얹는 구조라, 카트리지만 바뀌면 엔진은 도커 캐시를 그대로 쓰고 카트리지만 컴파일합니다. 카트리지만 바꿀 때는 `docker compose up -d --build server web`으로 두 컨테이너만 갈아 끼웁니다. 로그인 API 서버와 DB는 그대로 떠 있습니다.

로그인 API 서버 이미지(`docker/login-api.Dockerfile`)는 Go로 빌드한 실행 파일 하나를 distroless 이미지(구글 공개 키를 받을 CA 인증서 포함, nonroot 사용자)에 넣습니다. 로그인 API 서버만 바꿀 때는 `docker compose up -d --build login-api`로 그 컨테이너만 갈아 끼웁니다. 되돌릴 일이 생길 수 있으면 먼저 지금 이미지에 태그를 붙여 둡니다(`docker tag metaverse-staging/login-api metaverse-staging/login-api:rollback`). 되돌릴 때는 그 태그를 다시 `metaverse-staging/login-api`로 붙이고 `docker compose up -d --no-build login-api`를 합니다.

### DB 보기

pgAdmin 같은 DB 프로그램으로 붙습니다. dev DB는 `127.0.0.1:5432`, 스테이징 DB는 `127.0.0.1:5433`에 열려 있고(이 PC 안), 다른 기기에서 보려면 VPN 같은 사설 망으로만 이 포트를 넘깁니다. 인터넷에는 열지 않습니다.

```
tailscale serve --bg --tcp 5432 tcp://127.0.0.1:5432   # 예: Tailscale에 붙은 기기에서만 닿게 함
tailscale serve --bg --tcp 5433 tcp://127.0.0.1:5433
```

계정 DB는 `metaverse_account`(사용자 `metaverse`, 비밀번호 `.env`의 `ACCOUNT_DB_PASSWORD`), 서비스 DB는 `metaverse_service`(사용자 `metaverse_service`, 비밀번호 `SERVICE_DB_PASSWORD`)입니다. `metaverse`는 관리자라 두 DB 모두 볼 수 있습니다.

### DB 스키마

postgres 컨테이너를 처음 만들 때 계정 DB에 `database/account.sql`이 들어가고, `database/docker/002-service-database.sh`가 서비스 DB와 그 사용자를 만들어 `database/service.sql`을 넣습니다. 스키마를 바꾸면 그 파일과 함께 `database/migrations/`에 이미 만든 DB용 파일을 두고, 각 폴더에서 적용합니다. migrations 폴더는 컨테이너 안 `/migrations`에 있습니다.

```
docker compose exec postgres psql -v ON_ERROR_STOP=1 -U metaverse -d metaverse_account -f /migrations/<파일>.sql
docker compose exec postgres bash /migrations/<파일>.sh
```

계정 DB: 로그인 방식은 `auth_providers`에 번호로 한 행씩 있고(0 게스트, 1 구글), `accounts`가 계정마다 (방식 번호, 그 방식의 사용자 id) 하나를 가집니다. 번호는 엔진 프로토콜의 `AuthProvider`와 같아야 합니다. `login_tokens`는 브라우저마다 받은 로그인 토큰의 해시입니다.

서비스 DB: `players`는 이 서비스에 들어온 계정마다 한 행(닉네임, 옵션, 마지막 로그인), `used_tickets`는 이미 쓴 입장권의 nonce입니다. 계정 DB와는 외래 키 없이 `account_id`로만 이어집니다.

#### 2026-12-11 서비스 DB 분리 (이미 띄운 dev, 스테이징 DB)

계정 DB에 있던 닉네임과 옵션을 서비스 DB로 옮기고, 계정 DB의 `nickname`, `options`, `login_tickets`를 지웁니다.

1. `.env`에 `SERVICE_NAME`, `SERVICE_DB_PASSWORD`, `TICKET_SIGNING_KEY`, `TICKET_PUBLIC_KEY`를 더합니다(`.env.example` 참고)
2. `docker compose up -d postgres`로 postgres만 새 설정으로 다시 띄웁니다(데이터는 볼륨에 남음)
3. `docker compose exec postgres bash /migrations/2026-12-11-service-database.sh`
4. 스테이징은 `docker compose up -d --build`로 나머지를 다시 빌드해 띄웁니다. dev는 `start.sh`를 다시 실행합니다

## 받기

realtime-net을 서브모듈로 포함하므로 `--recursive`로 클론합니다.

```
git clone --recursive https://github.com/hanyoung0824/metaverse-engine.git
```

## 빌드와 테스트

CMake(3.27 이상), C++20 컴파일러, vcpkg, Node 22.18 이상(웹 클라이언트), Go 1.27 이상(로그인 API 서버)을 씁니다. `start.sh`는 `go`가 PATH에 없으면 `~/.local/go/bin`, `/usr/local/go/bin`에서 찾습니다. `start.sh`가 빌드까지 하지만, 따로 할 때는 이렇게 합니다.

```
export VCPKG_ROOT=<vcpkg 설치 경로>
cmake --preset linux-debug -DMETAVERSE_CARTRIDGE=examples/hello-cartridge
cmake --build --preset linux-debug
METAVERSE_TEST_SERVICE_DATABASE_URL=postgresql://metaverse_service:<SERVICE_DB_PASSWORD>@127.0.0.1:5432/metaverse_service ctest --test-dir build/linux-debug
cd login-api && go vet ./... && METAVERSE_TEST_ACCOUNT_DATABASE_URL=postgresql://metaverse:<ACCOUNT_DB_PASSWORD>@127.0.0.1:5432/metaverse_account go test ./...
# 로그인 API 서버만 띄우기 (설정 파일을 빼면 deploy/dev/login-api-config.jsonc)
cd login-api && eval "$(go run . keygen)" && TICKET_SIGNING_KEY=$TICKET_SIGNING_KEY LOGIN_SERVICES=my-game ACCOUNT_DATABASE_URL=... go run . ../deploy/dev/login-api-config.jsonc
```

DB URL이 없으면 DB 테스트는 건너뜁니다. 게임 서버 테스트는 서비스 DB에 시험용 플레이어를 만들고, 로그인 API 서버 테스트는 계정 DB에 시험용 계정을 만들고 실제 서버와 같은 기한(30일, 1년)으로 기한이 지난 로그인 토큰을 지웁니다. 개발 DB를 건드리기 싫으면 `database/service.sql`, `database/account.sql`을 넣은 빈 PostgreSQL을 따로 띄워 가리킵니다.

입장권 형식이 C++과 Go에서 같은지는 두 쪽 테스트가 같은 골든 입장권으로 확인합니다(`server/tests/TicketTests.cpp`, `login-api/internal/ticket/ticket_test.go`). 형식을 바꾸면 둘 다 바꿉니다.

엔진 패킷도 같은 방식입니다. C++(`protocol/tests/GoldenTests.cpp`, ctest)과 TS(`protocol/ts/tests/golden.test.ts`, `cd protocol/ts && npm test`)가 `protocol/vectors/engine-packets.json`의 바이트와 맞춰 봅니다. 자세한 규칙은 `protocol/README.md`에 있습니다.

로그인 API 서버(`login-api/`)는 Go 모듈 하나입니다. `main.go`(설정, 실행), `internal/api`(HTTP 처리), `internal/accounts`(계정 DB 작업), `internal/ticket`(입장권 서명), `internal/google`(구글 ID 토큰 검증)은 로그인 전용이고, `internal/config`(JSONC 설정, 환경 변수)와 `internal/pgdb`(PostgreSQL 접속 풀, 트랜잭션)는 로그인에 묶이지 않아 나중에 다른 Go 서비스(예: WebTransport 게이트웨이)와 같이 쓸 곳으로 옮길 수 있게 나눠 두었습니다.

## 기술

- 서버: C++, realtime-net (WebSocket). 로그인 API 서버는 Go (net/http, pgx, 구글 ID 토큰은 표준 라이브러리로 직접 검증)
- 클라이언트: TypeScript, Vite, 3D 라이브러리 (Babylon.js 또는 three.js, 미정)
- 배포: Docker Compose, Caddy
