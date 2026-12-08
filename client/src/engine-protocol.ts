// 엔진 패킷. 서버의 protocol/include/metaverse/protocol/EngineProtocol.hpp, EnginePackets.hpp와 같아야 함
//
// 로그인 흐름
//   1. 처음: GuestLogin(새 게스트) 또는 SocialLogin(구글 등) → LoginResult (userId, 방식, 닉네임, 로그인 토큰)
//      다음부터: 보관한 로그인 토큰으로 TokenLogin → LoginResult (로그인 토큰은 비어 있음, 그대로 계속 씀)
//   2. 닉네임이 비어 있으면 SetNickname → SetNicknameResult
//   3. 닉네임이 정해지면 입장해 콘텐츠 패킷을 주고받음
//   로그인한 뒤 게스트라면 LinkAccount로 소셜 계정으로 바꿀 수 있음 (계정 하나에 로그인 수단 하나)

import { definePacket, PacketError, type PacketReader, type PacketWriter } from './packet.js';

// realtime-net의 firstAppPacketId(1)부터
export enum EnginePacketId {
    C2S_GuestLogin = 1,
    C2S_SocialLogin = 2,
    C2S_TokenLogin = 3,
    S2C_LoginResult = 4,
    C2S_LinkAccount = 5,
    S2C_LinkAccountResult = 6,
    C2S_SetNickname = 7,
    S2C_SetNicknameResult = 8,
}

// 콘텐츠 패킷 id는 이 값부터 사용
export const firstContentPacketId = 64;

// 엔진 패킷 형식이나 의미를 바꾸면 서버와 함께 올림
export const engineProtocolVersion = 3;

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

// 로그인 토큰: 로그인에 성공하면 서버가 주는 비밀 값. 보관했다가 다음에 TokenLogin으로 보냄. 게스트는 이것이 유일한 열쇠
// 소셜 자격 증명: 소셜 로그인으로 받은 값. 구글은 ID 토큰(JWT)
export const maxLoginTokenBytes = 64;
export const maxSocialCredentialBytes = 3072;

export enum LoginResult {
    Ok = 0,
    InvalidToken = 1, // 모르는 로그인 토큰이거나 검증에 실패한 소셜 자격 증명
    AlreadyLoggedIn = 2, // 이 연결은 이미 로그인함
    AccountInUse = 3, // 같은 계정이 다른 연결로 접속해 있음
    Unavailable = 4, // DB나 그 소셜 로그인 설정이 없거나 잠시 쓸 수 없음
}

export enum LinkAccountResult {
    Ok = 0,
    InvalidToken = 1,
    NotLoggedIn = 2,
    NotGuest = 3, // 게스트 계정이 아님 (이미 소셜 계정)
    AccountInUse = 4, // 그 소셜 계정으로 이미 다른 계정이 있음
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

// 새 게스트 계정을 만들어 로그인. 결과의 로그인 토큰을 잃으면 그 게스트 계정에는 다시 들어올 수 없음
export const GuestLogin = definePacket<Record<string, never>>('GuestLogin', EnginePacketId.C2S_GuestLogin, {
    read: () => ({}),
    write: () => {},
});

export interface SocialCredential {
    provider: AuthProvider;
    // 구글은 ID 토큰(JWT)
    credential: string;
}

const socialCredential = {
    read: (reader: PacketReader): SocialCredential => ({
        provider: reader.readUInt16(),
        credential: checkLength(reader.readString(), maxSocialCredentialBytes, 'credential'),
    }),
    write: (writer: PacketWriter, packet: SocialCredential) => {
        writer.writeUInt16(packet.provider);
        writer.writeString(packet.credential);
    },
};

// 소셜 로그인으로 받은 자격 증명으로 로그인. 처음 보는 소셜 계정이면 새 계정을 만듦
export const SocialLogin = definePacket<SocialCredential>('SocialLogin', EnginePacketId.C2S_SocialLogin, socialCredential);

// 전에 받아 보관한 로그인 토큰으로 로그인
export const TokenLogin = definePacket<{ loginToken: string }>('TokenLogin', EnginePacketId.C2S_TokenLogin, {
    read: (reader) => ({ loginToken: checkLength(reader.readString(), maxLoginTokenBytes, 'login token') }),
    write: (writer, packet) => writer.writeString(packet.loginToken),
});

// 게스트 계정을 소셜 계정으로 바꿈. 그 뒤로는 그 소셜 로그인으로 같은 계정에 들어오고, 보관한 로그인 토큰도 그대로 씀
export const LinkAccount = definePacket<SocialCredential>('LinkAccount', EnginePacketId.C2S_LinkAccount, socialCredential);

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
    // GuestLogin, SocialLogin일 때만 새로 줌. 보관해 두었다가 다음에 TokenLogin으로 보냄
    loginToken: string;
}

export const LoginResultPacket = definePacket<LoginResultPacket>('LoginResult', EnginePacketId.S2C_LoginResult, {
    read: (reader) => ({
        result: enumValue(reader.readUInt16(), LoginResult.Unavailable, 'login result'),
        userId: reader.readUInt64(),
        provider: reader.readUInt16(),
        nickname: checkLength(reader.readString(), maxNicknameBytes, 'nickname'),
        loginToken: checkLength(reader.readString(), maxLoginTokenBytes, 'login token'),
    }),
    write: (writer, packet) => {
        writer.writeUInt16(packet.result);
        writer.writeUInt64(packet.userId);
        writer.writeUInt16(packet.provider);
        writer.writeString(packet.nickname);
        writer.writeString(packet.loginToken);
    },
});

export const LinkAccountResultPacket = definePacket<{ result: LinkAccountResult }>(
    'LinkAccountResult',
    EnginePacketId.S2C_LinkAccountResult,
    {
        read: (reader) => ({ result: enumValue(reader.readUInt16(), LinkAccountResult.Unavailable, 'link result') }),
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
