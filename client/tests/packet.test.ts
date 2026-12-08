import { describe, expect, it } from 'vitest';

import {
    AuthProvider,
    definePacket,
    GuestLogin,
    isValidNickname,
    LoginResult,
    LoginResultPacket,
    makeProtocolVersion,
    maxPacketSize,
    PacketError,
    PacketSplitter,
    readBody,
    serialize,
    SetNicknameResult,
    SetNicknameResultPacket,
    SocialLogin,
    TokenLogin,
    type PacketType,
} from '../src/index.js';

function roundTrip<T>(type: PacketType<T>, value: T): T {
    const bytes = serialize(type, value);
    const size = bytes[0] | (bytes[1] << 8);
    const id = bytes[2] | (bytes[3] << 8);
    expect(size).toBe(bytes.length);
    expect(id).toBe(type.id);
    return readBody(type, bytes.subarray(4));
}

describe('packet format', () => {
    it('matches the server byte layout', () => {
        // size 10, id 3, 문자열 길이 4 + "abcd" (서버의 PacketWriter와 같은 little-endian)
        expect(Array.from(serialize(TokenLogin, { loginToken: 'abcd' }))).toEqual([10, 0, 3, 0, 4, 0, 97, 98, 99, 100]);
        expect(Array.from(serialize(GuestLogin, {}))).toEqual([4, 0, 1, 0]);
        // 방식 번호(u16) + 자격 증명
        expect(Array.from(serialize(SocialLogin, { provider: AuthProvider.Google, credential: 'x' }))).toEqual([
            9, 0, 2, 0, 1, 0, 1, 0, 120,
        ]);
    });

    it('round-trips engine packets', () => {
        const login = {
            result: LoginResult.Ok,
            userId: 0x0102_0304_0506_0708n,
            provider: AuthProvider.Google,
            nickname: '셜록 홈즈',
            loginToken: 'token',
        };
        expect(roundTrip(LoginResultPacket, login)).toEqual(login);

        const big = { ...login, userId: 0xffff_ffff_ffff_ffffn };
        expect(roundTrip(LoginResultPacket, big)).toEqual(big);

        const nickname = { result: SetNicknameResult.NicknameTaken, nickname: '' };
        expect(roundTrip(SetNicknameResultPacket, nickname)).toEqual(nickname);
    });

    it('writes uint64 little-endian', () => {
        const bytes = serialize(LoginResultPacket, {
            result: LoginResult.Ok,
            userId: 1n,
            provider: AuthProvider.Guest,
            nickname: '',
            loginToken: '',
        });
        expect(Array.from(bytes.subarray(6, 14))).toEqual([1, 0, 0, 0, 0, 0, 0, 0]);
    });

    it('rejects short, long and invalid bodies', () => {
        expect(() => readBody(TokenLogin, new Uint8Array([5, 0, 97]))).toThrow(PacketError);
        expect(() => readBody(TokenLogin, new Uint8Array([1, 0, 97, 0]))).toThrow(PacketError);
        // 서버가 모르는 결과 값
        expect(() => readBody(SetNicknameResultPacket, new Uint8Array([9, 0, 0, 0]))).toThrow(PacketError);
        // 잘린 UTF-8
        expect(() => readBody(TokenLogin, new Uint8Array([2, 0, 0xea, 0xb0]))).toThrow(PacketError);
    });

    it('refuses packets larger than the maximum', () => {
        expect(() => serialize(SocialLogin, { provider: AuthProvider.Google, credential: 'x'.repeat(maxPacketSize) })).toThrow(
            RangeError,
        );
    });

    it('refuses packet id 0, which is for control packets', () => {
        expect(() => definePacket<{ a: number }>('Bad', 0, { read: () => ({ a: 0 }), write: () => {} })).toThrow(RangeError);
    });

    it('splits a byte stream into packets wherever the chunks break', () => {
        const a = serialize(TokenLogin, { loginToken: 'first' });
        const b = serialize(TokenLogin, { loginToken: '두 번째' });
        const stream = new Uint8Array([...a, ...b]);

        for (let cut = 0; cut <= stream.length; ++cut) {
            const splitter = new PacketSplitter();
            const tokens: string[] = [];
            const collect = (id: number, body: Uint8Array) => {
                expect(id).toBe(TokenLogin.id);
                tokens.push(readBody(TokenLogin, body).loginToken);
            };
            splitter.push(stream.subarray(0, cut), collect);
            splitter.push(stream.subarray(cut), collect);
            expect(tokens).toEqual(['first', '두 번째']);
        }
    });

    it('rejects an impossible packet size', () => {
        expect(() => new PacketSplitter().push(new Uint8Array([3, 0, 1, 0]), () => {})).toThrow(PacketError);
        expect(() => new PacketSplitter().push(new Uint8Array([0x01, 0x10, 1, 0]), () => {})).toThrow(PacketError);
    });
});

describe('protocol version', () => {
    it('puts the engine version in the high byte', () => {
        expect(makeProtocolVersion(1)).toBe(0x0301);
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
