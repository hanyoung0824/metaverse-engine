import { describe, expect, it } from 'vitest';

import {
    interpolate,
    Motion,
    MoveRejected,
    PlayerJoined,
    PlayerLeft,
    WorldClient,
    WorldEntered,
    WorldSnapshot,
    type PacketType,
    type Pose,
} from '../src/index.js';

// 받은 패킷을 직접 넣는 연결
class FakeClient {
    isConnected = true;
    readonly sent: unknown[] = [];
    private readonly handlers = new Map<number, (packet: unknown) => void>();

    registerHandler<T>(type: PacketType<T>, handler: (packet: T) => void): void {
        this.handlers.set(type.id, handler as (packet: unknown) => void);
    }

    send<T>(_type: PacketType<T>, value: T): void {
        this.sent.push(value);
    }

    receive<T>(type: PacketType<T>, value: T): void {
        this.handlers.get(type.id)!(value);
    }
}

function pose(x: number, yaw = 0, motion = Motion.Walk): Pose {
    return { position: { x, y: 0, z: 0 }, yaw, motion };
}

function setUp() {
    const connection = new FakeClient();
    let now = 0;
    const world = new WorldClient(connection, { interpolationDelayMs: 100, snapshotIntervalMs: 100, now: () => now });
    return { connection, world, setNow: (value: number) => (now = value) };
}

describe('WorldClient', () => {
    it('tracks entering, joining and leaving', () => {
        const { connection, world } = setUp();
        const left: number[] = [];
        world.onPlayerLeft = (player) => left.push(player.entityId);

        expect(world.self).toBeNull();
        world.sendMove(pose(1));
        expect(connection.sent).toHaveLength(0);

        connection.receive(WorldEntered, { entityId: 1, pose: pose(0) });
        connection.receive(PlayerJoined, { entityId: 2, userId: 20n, nickname: '왓슨', pose: pose(5) });
        expect(world.self?.entityId).toBe(1);
        expect(world.players.get(2)?.nickname).toBe('왓슨');

        world.sendMove(pose(1));
        expect(connection.sent).toEqual([{ pose: pose(1) }]);

        // 재접속하면 목록을 비우고 다시 받음
        connection.receive(WorldEntered, { entityId: 1, pose: pose(1) });
        expect(world.players.size).toBe(0);
        expect(left).toEqual([2]);

        connection.receive(PlayerJoined, { entityId: 3, userId: 30n, nickname: '홈즈', pose: pose(0) });
        connection.receive(PlayerLeft, { entityId: 3 });
        expect(world.players.size).toBe(0);
        expect(left).toEqual([2, 3]);
    });

    it('interpolates other players a little in the past', () => {
        const { connection, world, setNow } = setUp();
        connection.receive(WorldEntered, { entityId: 1, pose: pose(0) });
        connection.receive(PlayerJoined, { entityId: 2, userId: 20n, nickname: '왓슨', pose: pose(0) });
        const watson = world.players.get(2)!;

        setNow(1000);
        connection.receive(WorldSnapshot, { serverTime: 5000n, entries: [{ entityId: 2, pose: pose(1) }] });
        setNow(1100);
        connection.receive(WorldSnapshot, { serverTime: 5100n, entries: [{ entityId: 2, pose: pose(2) }] });

        // 서버 시각 5100 - 100(지연) = 5000 → x 1
        expect(world.samplePose(watson).position.x).toBeCloseTo(1);
        setNow(1150);
        expect(world.samplePose(watson).position.x).toBeCloseTo(1.5);
        // 마지막 스냅숏을 지나면 마지막 자세에 멈춤
        setNow(2000);
        expect(world.samplePose(watson).position.x).toBe(2);
    });

    it('does not slide when a still player starts moving', () => {
        const { connection, world, setNow } = setUp();
        connection.receive(WorldEntered, { entityId: 1, pose: pose(0) });
        connection.receive(PlayerJoined, { entityId: 2, userId: 20n, nickname: '왓슨', pose: pose(0) });
        const watson = world.players.get(2)!;

        setNow(1000);
        connection.receive(WorldSnapshot, { serverTime: 5000n, entries: [{ entityId: 2, pose: pose(0, 0, Motion.Idle) }] });
        // 10초 멈춰 있다가 움직임
        setNow(11000);
        connection.receive(WorldSnapshot, { serverTime: 15000n, entries: [{ entityId: 2, pose: pose(1) }] });

        // 서버 시각 14900에는 아직 멈춘 자리
        expect(world.samplePose(watson).position.x).toBe(0);
        setNow(11050);
        expect(world.samplePose(watson).position.x).toBeCloseTo(0.5);
    });

    it('passes on rejected moves', () => {
        const { connection, world } = setUp();
        let rejected: Pose | null = null;
        world.onMoveRejected = (value) => (rejected = value);
        connection.receive(MoveRejected, { pose: pose(3) });
        expect(rejected).toEqual(pose(3));
    });

    it('turns the short way', () => {
        const a = pose(0, Math.PI - 0.1);
        const b = pose(0, -Math.PI + 0.1);
        const middle = interpolate(a, b, 0.5).yaw;
        expect(Math.abs(Math.abs(middle) - Math.PI)).toBeLessThan(1e-9);
        expect(interpolate(pose(0, 0, Motion.Idle), pose(1, 0, Motion.Run), 0.25).motion).toBe(Motion.Idle);
    });
});
