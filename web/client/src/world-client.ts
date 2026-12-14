// 월드(위치 동기화) 상태. 화면은 없고, 서버가 보낸 월드 패킷을 받아 두고 다른 사람의 자세를 시간에 맞춰 보간해 줌
// EngineClient가 만들어 client.world로 둠. 패킷 핸들러는 접속 전에 등록되므로 카트리지의 enter()가 늦게 불려도 놓치지 않음
//
//   client.world.onEntered = (self) => ...;            // 입장, 재접속할 때. 다른 사람 목록은 비워진 뒤 PlayerJoined로 다시 옴
//   client.world.onPlayerJoined = (player) => ...;
//   client.world.onPlayerLeft = (player) => ...;
//   client.world.onMoveRejected = (pose) => ...;        // 서버가 거부함. 이 자세로 돌아감
//   client.world.sendMove(pose);                        // 내 자세
//   const pose = client.world.samplePose(player);       // 매 프레임 그릴 자세

import type { Client } from '@realtime-net/client';
import {
    Move,
    MoveRejected,
    PlayerJoined,
    PlayerLeft,
    WorldEntered,
    WorldSnapshot,
    type EntityId,
    type PlayerJoinedPacket,
    type Pose,
    type WorldSnapshotPacket,
} from '@metaverse/protocol';

export interface WorldSelf {
    entityId: EntityId;
    // 서버가 정한 시작 자세(재접속이면 서버가 마지막으로 받아들인 자세)
    pose: Pose;
}

// 서버 시각(밀리초)의 자세 하나
interface PoseSample {
    time: number;
    pose: Pose;
}

export class RemotePlayer {
    // 오래된 것부터. 보간에 필요한 만큼만 남김
    readonly samples: PoseSample[] = [];

    constructor(
        readonly entityId: EntityId,
        readonly userId: bigint,
        readonly nickname: string,
        pose: Pose,
        time: number,
    ) {
        this.samples.push({ time, pose });
    }

    // 가장 최근에 받은 자세
    get latestPose(): Pose {
        return this.samples[this.samples.length - 1].pose;
    }
}

export interface WorldClientOptions {
    // 다른 사람을 이만큼 늦게 그림. 스냅숏 주기(기본 50ms)의 두 배쯤 둬야 패킷 하나가 늦어도 두 스냅숏 사이를 보간할 수 있음
    interpolationDelayMs?: number;
    // 서버 스냅숏 주기. 오래 멈춰 있던 사람이 움직이기 시작할 때 미끄러지지 않게 씀
    snapshotIntervalMs?: number;
    // 현재 시각(밀리초). 테스트에서 바꿈
    now?: () => number;
}

export class WorldClient {
    onEntered?: (self: WorldSelf) => void;
    onPlayerJoined?: (player: RemotePlayer) => void;
    onPlayerLeft?: (player: RemotePlayer) => void;
    onMoveRejected?: (pose: Pose) => void;

    private selfValue: WorldSelf | null = null;
    private readonly playersById = new Map<EntityId, RemotePlayer>();
    // 서버 시각 - 내 시각. 첫 스냅숏 전에는 null
    private serverOffset: number | null = null;
    private readonly interpolationDelay: number;
    private readonly snapshotInterval: number;
    private readonly now: () => number;

    constructor(
        private readonly connection: Pick<Client, 'registerHandler' | 'send' | 'isConnected'>,
        options: WorldClientOptions = {},
    ) {
        this.interpolationDelay = options.interpolationDelayMs ?? 100;
        this.snapshotInterval = options.snapshotIntervalMs ?? 50;
        this.now = options.now ?? (() => performance.now());

        connection.registerHandler(WorldEntered, (packet) => this.handleEntered(packet));
        connection.registerHandler(PlayerJoined, (packet) => this.handleJoined(packet));
        connection.registerHandler(PlayerLeft, (packet) => this.handleLeft(packet.entityId));
        connection.registerHandler(WorldSnapshot, (packet) => this.handleSnapshot(packet));
        connection.registerHandler(MoveRejected, (packet) => this.onMoveRejected?.(packet.pose));
    }

    // 월드에 들어가 있으면 내 엔티티. 서버가 월드를 켜지 않았거나 입장 전이면 null
    get self(): WorldSelf | null {
        return this.selfValue;
    }

    get players(): ReadonlyMap<EntityId, RemotePlayer> {
        return this.playersById;
    }

    // 내 자세를 보냄. 몇 번 보낼지는 부르는 쪽이 정함(움직이는 동안 초당 20번쯤, 멈추면 바뀔 때만)
    sendMove(pose: Pose): void {
        if (this.selfValue && this.connection.isConnected) {
            this.connection.send(Move, { pose });
        }
    }

    // 지금 그릴 다른 사람의 자세. interpolationDelay만큼 지난 서버 시각에 맞춰 앞뒤 스냅숏을 보간함
    samplePose(player: RemotePlayer): Pose {
        const samples = player.samples;

        if (this.serverOffset === null || samples.length === 1) {
            return player.latestPose;
        }

        const time = this.now() + this.serverOffset - this.interpolationDelay;

        if (time <= samples[0].time) {
            return samples[0].pose;
        }

        for (let i = 1; i < samples.length; ++i) {
            const next = samples[i];

            if (time <= next.time) {
                const previous = samples[i - 1];
                const t = (time - previous.time) / (next.time - previous.time);
                return interpolate(previous.pose, next.pose, t);
            }
        }

        return player.latestPose;
    }

    // 로그아웃하거나 세션이 끊겼을 때. EngineClient가 부름
    clear(): void {
        this.selfValue = null;
        this.playersById.clear();
        this.serverOffset = null;
    }

    private handleEntered(packet: { entityId: EntityId; pose: Pose }): void {
        // 재접속하면 다시 옴. 끊긴 동안 놓친 입장, 퇴장이 있으므로 목록을 비우고 PlayerJoined로 다시 받음
        for (const player of this.playersById.values()) {
            this.onPlayerLeft?.(player);
        }

        this.playersById.clear();
        this.selfValue = { entityId: packet.entityId, pose: packet.pose };
        this.onEntered?.(this.selfValue);
    }

    private handleJoined(packet: PlayerJoinedPacket): void {
        const previous = this.playersById.get(packet.entityId);

        if (previous) {
            this.onPlayerLeft?.(previous);
        }

        const player = new RemotePlayer(packet.entityId, packet.userId, packet.nickname, packet.pose, this.estimateServerTime());
        this.playersById.set(packet.entityId, player);
        this.onPlayerJoined?.(player);
    }

    private handleLeft(entityId: EntityId): void {
        const player = this.playersById.get(entityId);

        if (player) {
            this.playersById.delete(entityId);
            this.onPlayerLeft?.(player);
        }
    }

    private handleSnapshot(packet: WorldSnapshotPacket): void {
        const serverTime = Number(packet.serverTime);
        this.updateServerOffset(serverTime);

        for (const entry of packet.entries) {
            const player = this.playersById.get(entry.entityId);

            if (!player) {
                continue;
            }

            const samples = player.samples;
            const last = samples[samples.length - 1];

            // 나눠 온 같은 시각의 스냅숏이나 순서가 뒤바뀐 것
            if (serverTime <= last.time) {
                last.pose = entry.pose;
                continue;
            }

            // 멈춰 있던 사람은 스냅숏에 실리지 않음. 다시 움직이기 시작하면 멈춘 자세를 한 주기 앞에 둬서 긴 시간에 걸쳐 미끄러지지 않게 함
            if (serverTime - last.time > this.snapshotInterval * 2) {
                samples.push({ time: serverTime - this.snapshotInterval, pose: last.pose });
            }

            samples.push({ time: serverTime, pose: entry.pose });

            // 보간에 쓰는 것은 지연 시간 안쪽 몇 개뿐
            while (samples.length > 8) {
                samples.shift();
            }
        }
    }

    // 스냅숏이 가장 빨리 도착했을 때를 기준으로 삼음. 늦게 온 것은 천천히만 반영해 지터를 줄임
    private updateServerOffset(serverTime: number): void {
        const offset = serverTime - this.now();

        if (this.serverOffset === null || offset > this.serverOffset) {
            this.serverOffset = offset;
        } else {
            this.serverOffset += (offset - this.serverOffset) * 0.01;
        }
    }

    private estimateServerTime(): number {
        return this.serverOffset === null ? 0 : this.now() + this.serverOffset;
    }
}

// a에서 b로 t(0~1)만큼. 방향은 짧은 쪽으로 돌고, 동작은 가까운 쪽을 씀
export function interpolate(a: Pose, b: Pose, t: number): Pose {
    const lerp = (from: number, to: number) => from + (to - from) * t;
    let turn = (b.yaw - a.yaw) % (Math.PI * 2);

    if (turn > Math.PI) {
        turn -= Math.PI * 2;
    } else if (turn < -Math.PI) {
        turn += Math.PI * 2;
    }

    return {
        position: { x: lerp(a.position.x, b.position.x), y: lerp(a.position.y, b.position.y), z: lerp(a.position.z, b.position.z) },
        yaw: a.yaw + turn * t,
        motion: t < 0.5 ? a.motion : b.motion,
    };
}
