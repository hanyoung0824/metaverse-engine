// 엔진 패킷. 서버의 protocol/include/metaverse/protocol/EngineProtocol.hpp, EnginePackets.hpp와 같아야 함
//
// 로그인 흐름
//   1. GuestLogin 또는 GoogleLogin → LoginResult (userId, 정해 둔 닉네임, 새 게스트면 게스트 토큰)
//   2. 닉네임이 비어 있으면 SetNickname → SetNicknameResult
//   3. 닉네임이 정해지면 입장해 콘텐츠 패킷을 주고받음
//   로그인한 뒤 게스트라면 LinkGoogle로 구글 계정으로 바꿀 수 있음 (계정 하나에 로그인 수단 하나)

import { definePacket, PacketError } from './packet.js';

// realtime-net의 firstAppPacketId(1)부터
export enum EnginePacketId {
    C2S_GuestLogin = 1,
    C2S_GoogleLogin = 2,
    S2C_LoginResult = 3,
    C2S_LinkGoogle = 4,
    S2C_LinkGoogleResult = 5,
    C2S_SetNickname = 6,
    S2C_SetNicknameResult = 7,
}

// 콘텐츠 패킷 id는 이 값부터 사용
export const firstContentPacketId = 64;

// 엔진 패킷 형식이나 의미를 바꾸면 서버와 함께 올림
export const engineProtocolVersion = 2;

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

export const maxGuestTokenBytes = 64;
export const maxGoogleIdTokenBytes = 3072;

export enum LoginResult {
    Ok = 0,
    InvalidToken = 1, // 모르는 게스트 토큰이거나 검증에 실패한 구글 토큰
    AlreadyLoggedIn = 2, // 이 연결은 이미 로그인함
    AccountInUse = 3, // 같은 계정이 다른 연결로 접속해 있음
    Unavailable = 4, // DB나 구글 로그인 설정이 없거나 잠시 쓸 수 없음
}

export enum LinkGoogleResult {
    Ok = 0,
    InvalidToken = 1,
    NotLoggedIn = 2,
    AlreadyLinked = 3, // 게스트 계정이 아님 (이미 구글 등으로 로그인하는 계정)
    GoogleAccountInUse = 4, // 그 구글 계정으로 이미 다른 계정이 있음
    Unavailable = 5,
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

// 처음이면 guestToken을 비워 보내고, 받은 토큰을 보관해 두었다가 다음에 보냄
export const GuestLogin = definePacket<{ guestToken: string }>('GuestLogin', EnginePacketId.C2S_GuestLogin, {
    read: (reader) => ({ guestToken: reader.readString() }),
    write: (writer, packet) => writer.writeString(packet.guestToken),
});

// 구글 로그인으로 받은 ID 토큰(JWT)으로 로그인. 처음 보는 구글 계정이면 새 계정을 만듦
export const GoogleLogin = definePacket<{ idToken: string }>('GoogleLogin', EnginePacketId.C2S_GoogleLogin, {
    read: (reader) => ({ idToken: reader.readString() }),
    write: (writer, packet) => writer.writeString(packet.idToken),
});

// 게스트 계정을 구글 계정으로 바꿈. 그 뒤로 게스트 토큰은 더 쓸 수 없음
export const LinkGoogle = definePacket<{ idToken: string }>('LinkGoogle', EnginePacketId.C2S_LinkGoogle, {
    read: (reader) => ({ idToken: reader.readString() }),
    write: (writer, packet) => writer.writeString(packet.idToken),
});

// 로그인한 뒤 닉네임이 없을 때 한 번 정함
export const SetNickname = definePacket<{ nickname: string }>('SetNickname', EnginePacketId.C2S_SetNickname, {
    read: (reader) => ({ nickname: reader.readString() }),
    write: (writer, packet) => writer.writeString(packet.nickname),
});

export interface LoginResultPacket {
    result: LoginResult;
    // 아래는 성공했을 때만 채움
    userId: bigint;
    // 정해 둔 닉네임. 비어 있으면 SetNickname으로 정해야 입장함
    nickname: string;
    // 새 게스트일 때만 채움. 다시 받을 수 없으므로 보관해야 함
    guestToken: string;
}

export const LoginResultPacket = definePacket<LoginResultPacket>('LoginResult', EnginePacketId.S2C_LoginResult, {
    read: (reader) => ({
        result: enumValue(reader.readUInt16(), LoginResult.Unavailable, 'login result'),
        userId: reader.readUInt64(),
        nickname: checkLength(reader.readString(), maxNicknameBytes, 'nickname'),
        guestToken: checkLength(reader.readString(), maxGuestTokenBytes, 'guest token'),
    }),
    write: (writer, packet) => {
        writer.writeUInt16(packet.result);
        writer.writeUInt64(packet.userId);
        writer.writeString(packet.nickname);
        writer.writeString(packet.guestToken);
    },
});

export const LinkGoogleResultPacket = definePacket<{ result: LinkGoogleResult }>(
    'LinkGoogleResult',
    EnginePacketId.S2C_LinkGoogleResult,
    {
        read: (reader) => ({ result: enumValue(reader.readUInt16(), LinkGoogleResult.Unavailable, 'link result') }),
        write: (writer, packet) => writer.writeUInt16(packet.result),
    },
);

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
