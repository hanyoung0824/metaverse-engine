// realtime-net 엔진 제어 패킷(id 0). 본문 첫 uint16이 ControlType
// 서버의 realtime-net network/internal/realtimenet/network/PacketHeader.hpp와 같아야 함

import { controlPacketId, PacketWriter } from '@realtime-net/packet';

export enum ControlType {
    ServerHello = 1, // 서버 → 클라. 접속 직후 한 번. 본문: 하트비트 interval(uint16 초), timeout(uint16 초)
    Ping = 2, // 클라 → 서버
    Pong = 3, // 서버 → 클라
    SessionStarted = 4, // 서버 → 클라. 본문: 재접속 토큰(string)
    Resume = 5, // 클라 → 서버. 본문: 재접속 토큰(string). 재접속 직후 보냄
    SessionResumed = 6, // 서버 → 클라
    ResumeFailed = 7, // 서버 → 클라. 클라이언트는 로그인부터 다시 함
    ClientHello = 8, // 클라 → 서버. 접속 직후 가장 먼저. 본문: 엔진 버전(uint16), 응용 버전(uint16)
    Disconnect = 9, // 서버 → 클라. 끊기 직전. 본문: DisconnectReason(uint16)
    Logout = 10, // 클라 → 서버. 스스로 나갈 때. 세션을 재접속 대기 없이 바로 끝냄
}

// realtime-net 제어 패킷 형식의 버전. 다르면 서버가 VersionMismatch로 끊음
export const networkProtocolVersion = 1;

// 재접속 토큰 길이 (16바이트를 16진수 문자열로)
export const sessionTokenLength = 32;

// 서버가 연결을 끊기 전에 알려 주는 이유
export enum DisconnectReason {
    ServerShutdown = 1, // 서버 종료
    Kicked = 2, // 응용이 세션을 끝냄 (강퇴 등)
    LoginTimeout = 3, // 접속 후 정해진 시간 안에 로그인하지 않음
    VersionMismatch = 4, // 프로토콜 버전이 다름
    Replaced = 5, // 같은 세션으로 다른 연결이 재접속함
    ServerFull = 6, // 최대 접속 수에 도달
}

// 같은 서버에 다시 접속해 볼 만한 이유인지. 강퇴나 버전 불일치는 다시 접속해도 같은 결과
export function canReconnectAfter(reason: DisconnectReason): boolean {
    return reason === DisconnectReason.ServerShutdown || reason === DisconnectReason.ServerFull;
}

export function makeControl(type: ControlType, write?: (writer: PacketWriter) => void): Uint8Array<ArrayBuffer> {
    const writer = new PacketWriter(controlPacketId);
    writer.writeUInt16(type);
    write?.(writer);
    return writer.finish();
}
