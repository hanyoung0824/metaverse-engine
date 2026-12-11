# 엔진 프로토콜

게임 서버와 브라우저가 주고받는 엔진 패킷(로그인, 닉네임, 월드)입니다. 패킷 id 1~63을 쓰고, 64(`firstContentPacketId`)부터는 카트리지의 콘텐츠 패킷입니다.

| 위치 | 내용 |
|---|---|
| `include/metaverse/protocol/` | C++ 정의. CMake 타깃 `metaverse::protocol` (헤더만). `PacketIds.hpp`(패킷 번호, 버전), `LoginPackets.hpp`(로그인, 닉네임), `WorldPackets.hpp`(위치 동기화) |
| `ts/src/` | TS 정의 (`@metaverse/protocol`). `packet-ids.ts`, `login-protocol.ts`, `world-protocol.ts`. 패킷 형식(크기, id, little-endian)은 realtime-net의 `ts/src/packet.ts` (`@realtime-net/client`) |
| `ts/tests/` | TS 테스트. `golden.test.ts`가 골든 바이트를 확인 |
| `vectors/engine-packets.json` | 골든 바이트. 패킷마다 값(`fields`)과 그 값을 쓴 바이트(`bytes`) |
| `tests/` | C++ 테스트. `GoldenTests.cpp`가 골든 바이트를 확인 |

## 패킷을 바꿀 때

1. C++ 정의와 TS 정의를 같은 커밋에서 함께 고칩니다
2. 형식이나 의미가 바뀌면 `engineProtocolVersion`을 올립니다(C++ `PacketIds.hpp`, TS `packet-ids.ts`, `vectors/engine-packets.json`의 `engineProtocolVersion`). 버전이 다른 서버와 클라이언트는 접속할 때 끊깁니다
3. `vectors/engine-packets.json`에 새 패킷이나 바뀐 값을 넣습니다. `bytes`를 비워 두고 C++ 테스트를 돌리면 만든 바이트를 출력하니, 그 값이 맞는지 확인하고 넣습니다
4. 두 쪽 테스트를 돌립니다
   - C++: `ctest --test-dir build/<preset> -R metaverse_protocol`
   - TS: `cd protocol/ts && npm install && npm test`

두 쪽 구현은 서로 따로 짜여 있어서, 같은 바이트를 만들고 읽으면 형식이 맞다는 뜻입니다. 모든 엔진 패킷이 적어도 하나씩 들어 있어야 합니다(TS 테스트가 확인).
