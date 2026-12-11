import { describe, expect, it } from 'vitest';

import {
    AuthProvider,
    definePacket,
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
    TicketLogin,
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
        // size 10, id 1, 문자열 길이 4 + "abcd" (서버의 PacketWriter와 같은 little-endian)
        expect(Array.from(serialize(TicketLogin, { ticket: 'abcd', replaceExisting: false }))).toEqual([
            12, 0, 1, 0, 4, 0, 97, 98, 99, 100, 0, 0,
        ]);
        expect(readBody(TicketLogin, new Uint8Array([1, 0, 97, 1, 0]))).toEqual({ ticket: 'a', replaceExisting: true });
        expect(() => readBody(TicketLogin, new Uint8Array([1, 0, 97, 2, 0]))).toThrow(PacketError);
    });

    it('round-trips engine packets', () => {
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

    it('writes uint64 little-endian', () => {
        const bytes = serialize(LoginResultPacket, {
            result: LoginResult.Ok,
            userId: 1n,
            provider: AuthProvider.Guest,
            nickname: '',
        });
        expect(Array.from(bytes.subarray(6, 14))).toEqual([1, 0, 0, 0, 0, 0, 0, 0]);
    });

    it('writes int32 and float32 little-endian and reads them back', () => {
        const Numbers = definePacket<{ i: number; f: number }>('Numbers', 100, {
            read: (reader) => ({ i: reader.readInt32(), f: reader.readFloat32() }),
            write: (writer, value) => {
                writer.writeInt32(value.i);
                writer.writeFloat32(value.f);
            },
        });

        const bytes = serialize(Numbers, { i: -2, f: 1.5 });
        // -2 = 0xfffffffe, 1.5 = 0x3fc00000
        expect(Array.from(bytes.subarray(4))).toEqual([0xfe, 0xff, 0xff, 0xff, 0x00, 0x00, 0xc0, 0x3f]);

        expect(roundTrip(Numbers, { i: -0x8000_0000, f: -12.25 })).toEqual({ i: -0x8000_0000, f: -12.25 });
        expect(roundTrip(Numbers, { i: 0x7fff_ffff, f: 0 })).toEqual({ i: 0x7fff_ffff, f: 0 });
        // float32로 반올림됨
        expect(roundTrip(Numbers, { i: 0, f: 0.1 }).f).toBe(Math.fround(0.1));

        expect(() => serialize(Numbers, { i: 0x8000_0000, f: 0 })).toThrow(RangeError);
        expect(() => serialize(Numbers, { i: 1.5, f: 0 })).toThrow(RangeError);
        expect(() => serialize(Numbers, { i: 0, f: Number.NaN })).toThrow(RangeError);
        expect(() => serialize(Numbers, { i: 0, f: Number.POSITIVE_INFINITY })).toThrow(RangeError);
        expect(() => readBody(Numbers, new Uint8Array([0, 0, 0, 0, 0, 0, 0]))).toThrow(PacketError);
    });

    it('rejects short, long and invalid bodies', () => {
        expect(() => readBody(TicketLogin, new Uint8Array([5, 0, 97]))).toThrow(PacketError);
        expect(() => readBody(TicketLogin, new Uint8Array([1, 0, 97, 0]))).toThrow(PacketError);
        expect(() => readBody(TicketLogin, new Uint8Array([1, 0, 97, 0, 0, 0]))).toThrow(PacketError);
        // 서버가 모르는 결과 값
        expect(() => readBody(SetNicknameResultPacket, new Uint8Array([9, 0, 0, 0]))).toThrow(PacketError);
        // 잘린 UTF-8
        expect(() => readBody(TicketLogin, new Uint8Array([2, 0, 0xea, 0xb0]))).toThrow(PacketError);
    });

    it('refuses packets larger than the maximum', () => {
        expect(() => serialize(TicketLogin, { ticket: 'x'.repeat(maxPacketSize), replaceExisting: false })).toThrow(RangeError);
    });

    it('refuses packet id 0, which is for control packets', () => {
        expect(() => definePacket<{ a: number }>('Bad', 0, { read: () => ({ a: 0 }), write: () => {} })).toThrow(RangeError);
    });

    it('splits a byte stream into packets wherever the chunks break', () => {
        const a = serialize(TicketLogin, { ticket: 'first', replaceExisting: false });
        const b = serialize(TicketLogin, { ticket: '두 번째', replaceExisting: true });
        const stream = new Uint8Array([...a, ...b]);

        for (let cut = 0; cut <= stream.length; ++cut) {
            const splitter = new PacketSplitter();
            const tokens: string[] = [];
            const collect = (id: number, body: Uint8Array) => {
                expect(id).toBe(TicketLogin.id);
                tokens.push(readBody(TicketLogin, body).ticket);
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
