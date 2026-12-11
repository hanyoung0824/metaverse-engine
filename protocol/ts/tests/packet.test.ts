// 엔진 로그인 패킷과 값 규칙. 패킷 형식 자체의 테스트는 realtime-net(ts/tests/packet.test.ts)에 있음
import { describe, expect, it } from 'vitest';

import { PacketError, readBody, serialize, type PacketType } from '@realtime-net/packet';

import {
    AuthProvider,
    isValidNickname,
    LoginResult,
    LoginResultPacket,
    makeProtocolVersion,
    SetNicknameResult,
    SetNicknameResultPacket,
    TicketLogin,
} from '../src/index.js';

function roundTrip<T>(type: PacketType<T>, value: T): T {
    return readBody(type, serialize(type, value).subarray(4));
}

describe('login packets', () => {
    it('round-trip', () => {
        const login = {
            result: LoginResult.Ok,
            userId: 0x0102_0304_0506_0708n,
            provider: AuthProvider.Google,
            nickname: '셜록 홈즈',
        };
        expect(roundTrip(LoginResultPacket, login)).toEqual(login);

        const big = { ...login, userId: 0xffff_ffff_ffff_ffffn };
        expect(roundTrip(LoginResultPacket, big)).toEqual(big);

        const nickname = { result: SetNicknameResult.NicknameTaken, nickname: '' };
        expect(roundTrip(SetNicknameResultPacket, nickname)).toEqual(nickname);
    });

    it('reject invalid bodies', () => {
        expect(readBody(TicketLogin, new Uint8Array([1, 0, 97, 1, 0]))).toEqual({ ticket: 'a', replaceExisting: true });
        expect(() => readBody(TicketLogin, new Uint8Array([1, 0, 97, 2, 0]))).toThrow(PacketError);
        // 서버가 모르는 결과 값
        expect(() => readBody(SetNicknameResultPacket, new Uint8Array([9, 0, 0, 0]))).toThrow(PacketError);
    });
});

describe('protocol version', () => {
    it('puts the engine version in the high byte', () => {
        expect(makeProtocolVersion(1)).toBe(0x0701);
        expect(() => makeProtocolVersion(256)).toThrow(RangeError);
    });
});

describe('isValidNickname', () => {
    it('follows the server rules', () => {
        expect(isValidNickname('holmes')).toBe(true);
        expect(isValidNickname('셜록 홈즈')).toBe(true);
        expect(isValidNickname('h')).toBe(true);
        expect(isValidNickname('가나다라마바사아자차카타')).toBe(true);
        expect(isValidNickname('🔍탐정')).toBe(true);

        expect(isValidNickname('')).toBe(false);
        expect(isValidNickname(' holmes')).toBe(false);
        expect(isValidNickname('holmes ')).toBe(false);
        expect(isValidNickname('가나다라마바사아자차카타파')).toBe(false);
        expect(isValidNickname('hol\nmes')).toBe(false);
        expect(isValidNickname('hol\0mes')).toBe(false);
        expect(isValidNickname('hol\x7Fmes')).toBe(false);
        expect(isValidNickname('hol\u0085mes')).toBe(false);
        // 짝이 없는 서로게이트
        expect(isValidNickname('a\uD800b')).toBe(false);
    });
});
