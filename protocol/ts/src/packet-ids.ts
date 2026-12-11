// 엔진 패킷 번호와 프로토콜 버전. protocol/include/metaverse/protocol/PacketIds.hpp와 같아야 함
// 패킷 정의는 기능별 파일(login-protocol.ts, world-protocol.ts)

// realtime-net의 firstAppPacketId(1)부터
export enum EnginePacketId {
    C2S_TicketLogin = 1,
    S2C_LoginResult = 2,
    C2S_SetNickname = 3,
    S2C_SetNicknameResult = 4,

    // 월드(위치 동기화). world-protocol.ts
    C2S_Move = 5,
    S2C_MoveRejected = 6,
    S2C_WorldEntered = 7,
    S2C_WorldSnapshot = 8,
    S2C_PlayerJoined = 9,
    S2C_PlayerLeft = 10,
}

// 콘텐츠 패킷 id는 이 값부터 사용
export const firstContentPacketId = 64;

// 엔진 패킷 형식이나 의미를 바꾸면 서버와 함께 올림
export const engineProtocolVersion = 7;

// 서버에 보내는 프로토콜 버전. 상위 바이트가 엔진, 하위 바이트가 콘텐츠
export function makeProtocolVersion(contentProtocolVersion: number): number {
    if (!Number.isInteger(contentProtocolVersion) || contentProtocolVersion < 0 || contentProtocolVersion > 0xff) {
        throw new RangeError('content protocol version must be 0 to 255');
    }

    return (engineProtocolVersion << 8) | contentProtocolVersion;
}
