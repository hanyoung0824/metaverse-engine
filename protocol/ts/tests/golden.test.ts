// 엔진 패킷 골든 바이트 (protocol/vectors/engine-packets.json). C++ 쪽은 protocol/tests/GoldenTests.cpp
// 패킷마다 fields로 패킷을 만들어 bytes와 같은지, bytes를 읽으면 fields가 나오는지 확인함
import { readFileSync } from 'node:fs';

import { describe, expect, it } from 'vitest';

import { readBody, serialize, type PacketType } from '@realtime-net/client';
import {
    engineProtocolVersion,
    LoginResultPacket,
    Move,
    MoveRejected,
    PlayerJoined,
    PlayerLeft,
    SetNickname,
    SetNicknameResultPacket,
    TicketLogin,
    WorldEntered,
    WorldSnapshot,
} from '../src/index.js';

interface Vector {
    name: string;
    fields: Record<string, unknown>;
    bytes: string;
}

const vectors = JSON.parse(readFileSync(new URL('../../vectors/engine-packets.json', import.meta.url), 'utf8')) as {
    engineProtocolVersion: number;
    packets: Vector[];
};

// 패킷마다 값 타입이 달라 unknown으로 묶음. 값은 아래에서 바이트와 맞춰 봄
const types = {
    TicketLogin,
    LoginResult: LoginResultPacket,
    SetNickname,
    SetNicknameResult: SetNicknameResultPacket,
    Move,
    MoveRejected,
    WorldEntered,
    WorldSnapshot,
    PlayerJoined,
    PlayerLeft,
} as unknown as Record<string, PacketType<unknown>>;

// JSON에서 문자열로 적은 64비트 정수를 bigint로
const bigintFields = new Set(['userId', 'serverTime']);

function toPacket(fields: Record<string, unknown>): unknown {
    return Object.fromEntries(
        Object.entries(fields).map(([key, value]) => [key, bigintFields.has(key) ? BigInt(value as string) : value]),
    );
}

function toHex(bytes: Uint8Array): string {
    return Array.from(bytes, (byte) => byte.toString(16).padStart(2, '0')).join('');
}

function fromHex(text: string): Uint8Array {
    return new Uint8Array(text.match(/../g)!.map((pair) => parseInt(pair, 16)));
}

describe('golden bytes', () => {
    it('are for this protocol version', () => {
        expect(vectors.engineProtocolVersion).toBe(engineProtocolVersion);
    });

    it.each(vectors.packets.map((vector, index) => [`${index} ${vector.name}`, vector] as const))('%s', (_, vector) => {
        const type = types[vector.name];
        expect(type, `unknown packet ${vector.name}`).toBeDefined();

        const packet = toPacket(vector.fields);
        expect(toHex(serialize(type, packet))).toBe(vector.bytes);
        expect(readBody(type, fromHex(vector.bytes).subarray(4))).toEqual(packet);
    });

    it('cover every engine packet', () => {
        expect(new Set(vectors.packets.map((vector) => vector.name))).toEqual(new Set(Object.keys(types)));
    });
});
