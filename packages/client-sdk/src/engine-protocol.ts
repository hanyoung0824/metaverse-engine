// 엔진 패킷. packages/game-protocol/include/metaverse/protocol/EngineProtocol.hpp, EnginePackets.hpp와 같아야 함
//
// 로그인 흐름
//   0. 로그인(게스트, 구글)과 계정 연동은 로그인 API 서버(HTTP, auth.ts의 AuthClient)가 맡음. 거기서 입장권을 받아 옴
//   1. TicketLogin(입장권) → LoginResult (userId, 로그인 방식, 닉네임)
//   2. 닉네임이 비어 있으면 SetNickname → SetNicknameResult
//   3. 닉네임이 정해지면 입장해 콘텐츠 패킷을 주고받음

import { definePacket, PacketError } from './packet.js';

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

// 닉네임 글자 수(유니코드 코드 포인트 기준)
export const minNicknameLength = 1;
export const maxNicknameLength = 12;
// 이보다 길면 서버가 조작된 패킷으로 보고 연결을 끊음
export const maxNicknameBytes = maxNicknameLength * 4;

// 로그인 방식. 서버 DB의 auth_providers 번호와 같음
export enum AuthProvider {
    Guest = 0,
    Google = 1,
}

// 소셜 로그인 방식인지 (게스트가 아니고 아는 번호)
export function isSocialProvider(provider: AuthProvider): boolean {
    return provider === AuthProvider.Google;
}

// 입장권: 로그인 API 서버가 주는, 서비스 하나용 일회용 값(서명한 base64url). 잠깐(기본 1분)만 쓸 수 있음
export const maxTicketBytes = 256;

export enum LoginResult {
    Ok = 0,
    InvalidTicket = 1, // 서명이 틀렸거나, 다른 서비스용이거나, 이미 썼거나, 기한이 지남
    AlreadyLoggedIn = 2, // 이 연결은 이미 로그인함
    AccountInUse = 3, // 같은 계정이 다른 연결로 접속해 있음
    Unavailable = 4, // 서비스 DB나 입장권 키가 없거나 잠시 쓸 수 없음
}

export enum SetNicknameResult {
    Ok = 0,
    InvalidNickname = 1, // 규칙에 맞지 않음 (isValidNickname)
    NicknameTaken = 2,
    NotLoggedIn = 3,
    AlreadySet = 4, // 닉네임은 한 번만 정함
    Unavailable = 5,
}

const encoder = new TextEncoder();

// 서버의 isValidNickname과 같은 규칙
// 글자 수가 범위 안이고, 제어 문자가 없고, 앞뒤에 공백이 없어야 함
export function isValidNickname(nickname: string): boolean {
    if (nickname === '' || nickname.startsWith(' ') || nickname.endsWith(' ')) {
        return false;
    }

    if (encoder.encode(nickname).length > maxNicknameBytes) {
        return false;
    }

    let length = 0;

    for (const char of nickname) {
        const codePoint = char.codePointAt(0)!;

        // 짝이 없는 서로게이트는 UTF-8로 바꿀 수 없음
        if (codePoint >= 0xd800 && codePoint <= 0xdfff) {
            return false;
        }

        // C0, DEL, C1 제어 문자
        if (codePoint < 0x20 || (codePoint >= 0x7f && codePoint < 0xa0)) {
            return false;
        }

        ++length;
    }

    return length >= minNicknameLength && length <= maxNicknameLength;
}

function enumValue<E extends number>(value: number, max: E, name: string): E {
    if (value > max) {
        throw new PacketError(`invalid ${name} ${value}`);
    }

    return value as E;
}

function checkLength(value: string, maxBytes: number, name: string): string {
    if (encoder.encode(value).length > maxBytes) {
        throw new PacketError(`${name} is too long`);
    }

    return value;
}

// 로그인 API 서버에서 받은 입장권으로 로그인
// replaceExisting이 true면 같은 계정의 기존 세션을 끝내고 들어감(그쪽은 Kicked로 끊김)
export const TicketLogin = definePacket<{ ticket: string; replaceExisting: boolean }>(
    'TicketLogin',
    EnginePacketId.C2S_TicketLogin,
    {
        read: (reader) => {
            const ticket = checkLength(reader.readString(), maxTicketBytes, 'ticket');
            const replace = reader.readUInt16();

            if (replace > 1) {
                throw new PacketError('invalid replaceExisting');
            }

            return { ticket, replaceExisting: replace === 1 };
        },
        write: (writer, packet) => {
            writer.writeString(packet.ticket);
            writer.writeUInt16(packet.replaceExisting ? 1 : 0);
        },
    },
);

// 로그인한 뒤 닉네임이 없을 때 한 번 정함
export const SetNickname = definePacket<{ nickname: string }>('SetNickname', EnginePacketId.C2S_SetNickname, {
    read: (reader) => ({ nickname: reader.readString() }),
    write: (writer, packet) => writer.writeString(packet.nickname),
});

export interface LoginResultPacket {
    result: LoginResult;
    // 아래는 성공했을 때만 채움
    userId: bigint;
    // 이 계정의 로그인 방식. 게스트면 계정 연동을 권할 수 있음
    provider: AuthProvider;
    // 정해 둔 닉네임. 비어 있으면 SetNickname으로 정해야 입장함
    nickname: string;
}

export const LoginResultPacket = definePacket<LoginResultPacket>('LoginResult', EnginePacketId.S2C_LoginResult, {
    read: (reader) => ({
        result: enumValue(reader.readUInt16(), LoginResult.Unavailable, 'login result'),
        userId: reader.readUInt64(),
        provider: reader.readUInt16(),
        nickname: checkLength(reader.readString(), maxNicknameBytes, 'nickname'),
    }),
    write: (writer, packet) => {
        writer.writeUInt16(packet.result);
        writer.writeUInt64(packet.userId);
        writer.writeUInt16(packet.provider);
        writer.writeString(packet.nickname);
    },
});

export interface SetNicknameResultPacket {
    result: SetNicknameResult;
    // 성공했을 때만 채움
    nickname: string;
}

export const SetNicknameResultPacket = definePacket<SetNicknameResultPacket>(
    'SetNicknameResult',
    EnginePacketId.S2C_SetNicknameResult,
    {
        read: (reader) => ({
            result: enumValue(reader.readUInt16(), SetNicknameResult.Unavailable, 'nickname result'),
            nickname: checkLength(reader.readString(), maxNicknameBytes, 'nickname'),
        }),
        write: (writer, packet) => {
            writer.writeUInt16(packet.result);
            writer.writeString(packet.nickname);
        },
    },
);
