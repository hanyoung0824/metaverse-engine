import { describe, expect, it } from 'vitest';

import { maxPacketSize, PacketError, readBody, serialize, type PacketType } from '@realtime-net/packet';
import {
    maxCoordinate,
    maxSnapshotEntries,
    Motion,
    Move,
    MoveRejected,
    PlayerJoined,
    PlayerLeft,
    WorldEntered,
    WorldSnapshot,
    type Pose,
} from '../src/index.js';

function roundTrip<T>(type: PacketType<T>, value: T): T {
    return readBody(type, serialize(type, value).subarray(4));
}

// float32로 정확히 나타나는 값만 씀
const pose: Pose = { position: { x: 1.5, y: -0.25, z: 300 }, yaw: 0.5, motion: Motion.Walk };

describe('world packets', () => {
    it('round-trips every packet', () => {
        expect(roundTrip(Move, { pose })).toEqual({ pose });
        expect(roundTrip(MoveRejected, { pose })).toEqual({ pose });
        expect(roundTrip(WorldEntered, { entityId: 7, pose })).toEqual({ entityId: 7, pose });
        const joined = { entityId: 65535, userId: 42n, nickname: '왓슨', pose };
        expect(roundTrip(PlayerJoined, joined)).toEqual(joined);
        expect(roundTrip(PlayerLeft, { entityId: 9 })).toEqual({ entityId: 9 });
    });

    it('matches the server byte layout', () => {
        const bytes = serialize(Move, { pose });
        expect(bytes.length).toBe(4 + 18);
        // x 1.5 = 0x3fc00000, little-endian
        expect(Array.from(bytes.subarray(4, 8))).toEqual([0x00, 0x00, 0xc0, 0x3f]);
        // motion Walk
        expect(Array.from(bytes.subarray(20, 22))).toEqual([1, 0]);
    });

    it('fits the largest snapshot in one packet', () => {
        const snapshot = {
            serverTime: 123456789n,
            entries: Array.from({ length: maxSnapshotEntries }, (_, i) => ({ entityId: i, pose })),
        };
        const bytes = serialize(WorldSnapshot, snapshot);
        expect(bytes.length).toBeLessThanOrEqual(maxPacketSize);
        expect(readBody(WorldSnapshot, bytes.subarray(4))).toEqual(snapshot);
    });

    it('refuses to send coordinates the server would reject', () => {
        const far = { ...pose, position: { x: maxCoordinate * 2, y: 0, z: 0 } };
        expect(() => serialize(Move, { pose: far })).toThrow(RangeError);
        const nan = { ...pose, yaw: Number.NaN };
        expect(() => serialize(Move, { pose: nan })).toThrow(RangeError);
    });

    it('rejects invalid values from the server', () => {
        const body = serialize(MoveRejected, { pose }).subarray(4);

        const badMotion = body.slice();
        badMotion[16] = 3;
        expect(() => readBody(MoveRejected, badMotion)).toThrow(PacketError);

        // x를 NaN(0x7fc00000)으로
        const nan = body.slice();
        nan.set([0x00, 0x00, 0xc0, 0x7f], 0);
        expect(() => readBody(MoveRejected, nan)).toThrow(PacketError);

        // 개수가 최대보다 많은 스냅숏
        expect(() => readBody(WorldSnapshot, new Uint8Array([0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff]))).toThrow(
            PacketError,
        );
    });
});
