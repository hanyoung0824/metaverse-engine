// 월드 패킷(위치 동기화). protocol/include/metaverse/protocol/WorldPackets.hpp와 같아야 함
//
//   1. 입장하면 WorldEntered(내 엔티티 id, 시작 위치), 이미 있던 사람마다 PlayerJoined
//   2. 클라이언트는 움직이는 동안 초당 10번쯤 Move(자세)
//   3. 서버는 속도와 범위를 검사해 받아들이거나 본인에게 MoveRejected(서버 자세)
//   4. 서버는 정해진 주기로 바뀐 사람만 묶어 WorldSnapshot을 공간 전체에 보냄
//   5. 들어오고 나가면 PlayerJoined, PlayerLeft
//
// 좌표는 미터, Y가 위. 방향(yaw)은 Y축 둘레 라디안

import { maxNicknameBytes } from './login-protocol.js';
import { EnginePacketId } from './packet-ids.js';
import { definePacket, maxPacketSize, PacketError, type PacketReader, type PacketWriter } from '@realtime-net/client';

// 공간 안에서 사용자를 가리키는 값(uint16)
export type EntityId = number;

// 아바타가 하는 동작. 이걸로 애니메이션을 고름
export enum Motion {
    Idle = 0,
    Walk = 1,
    Run = 2,
}

const lastMotion = Motion.Run;

// 이보다 먼 좌표는 서버가 조작된 패킷으로 보고 연결을 끊음
export const maxCoordinate = 100000;

export interface Vec3 {
    x: number;
    y: number;
    z: number;
}

export interface Pose {
    position: Vec3;
    yaw: number;
    motion: Motion;
}

export const poseBytes = 18;

function readCoordinate(reader: PacketReader): number {
    const value = reader.readFloat32();

    if (!Number.isFinite(value) || Math.abs(value) > maxCoordinate) {
        throw new PacketError(`invalid coordinate ${value}`);
    }

    return value;
}

function readPose(reader: PacketReader): Pose {
    const position = { x: readCoordinate(reader), y: readCoordinate(reader), z: readCoordinate(reader) };
    const yaw = reader.readFloat32();
    const motion = reader.readUInt16();

    if (!Number.isFinite(yaw)) {
        throw new PacketError('invalid yaw');
    }

    if (motion > lastMotion) {
        throw new PacketError(`invalid motion ${motion}`);
    }

    return { position, yaw, motion };
}

// 범위를 넘는 좌표는 보내기 전에 막음. 보내면 서버가 연결을 끊음
function writePose(writer: PacketWriter, pose: Pose): void {
    for (const value of [pose.position.x, pose.position.y, pose.position.z]) {
        if (Math.abs(value) > maxCoordinate) {
            throw new RangeError(`coordinate ${value} is out of range`);
        }

        writer.writeFloat32(value);
    }

    writer.writeFloat32(pose.yaw);
    writer.writeUInt16(pose.motion);
}

const poseFormat = {
    read: (reader: PacketReader) => ({ pose: readPose(reader) }),
    write: (writer: PacketWriter, packet: { pose: Pose }) => writePose(writer, packet.pose),
};

// 내 자세. 움직이는 동안 초당 10번쯤, 멈춰 있으면 바뀔 때만 보냄
export const Move = definePacket<{ pose: Pose }>('Move', EnginePacketId.C2S_Move, poseFormat);

// 서버가 Move를 받아들이지 않음. 이 자세로 돌아감
export const MoveRejected = definePacket<{ pose: Pose }>('MoveRejected', EnginePacketId.S2C_MoveRejected, poseFormat);

// 월드에 들어감. 입장할 때와 세션이 이어질 때 옴. 이어서 이미 있던 사람마다 PlayerJoined가 옴
export const WorldEntered = definePacket<{ entityId: EntityId; pose: Pose }>(
    'WorldEntered',
    EnginePacketId.S2C_WorldEntered,
    {
        read: (reader) => ({ entityId: reader.readUInt16(), pose: readPose(reader) }),
        write: (writer, packet) => {
            writer.writeUInt16(packet.entityId);
            writePose(writer, packet.pose);
        },
    },
);

export interface PlayerJoinedPacket {
    entityId: EntityId;
    userId: bigint;
    nickname: string;
    pose: Pose;
}

// 다른 사람이 들어옴(또는 내가 들어갔을 때 이미 있던 사람)
export const PlayerJoined = definePacket<PlayerJoinedPacket>('PlayerJoined', EnginePacketId.S2C_PlayerJoined, {
    read: (reader) => {
        const entityId = reader.readUInt16();
        const userId = reader.readUInt64();
        const nickname = reader.readString();

        if (new TextEncoder().encode(nickname).length > maxNicknameBytes) {
            throw new PacketError('nickname is too long');
        }

        return { entityId, userId, nickname, pose: readPose(reader) };
    },
    write: (writer, packet) => {
        writer.writeUInt16(packet.entityId);
        writer.writeUInt64(packet.userId);
        writer.writeString(packet.nickname);
        writePose(writer, packet.pose);
    },
});

export const PlayerLeft = definePacket<{ entityId: EntityId }>('PlayerLeft', EnginePacketId.S2C_PlayerLeft, {
    read: (reader) => ({ entityId: reader.readUInt16() }),
    write: (writer, packet) => writer.writeUInt16(packet.entityId),
});

export interface WorldSnapshotPacket {
    // 서버가 시작한 뒤 흐른 밀리초
    serverTime: bigint;
    entries: { entityId: EntityId; pose: Pose }[];
}

// 한 스냅숏에 담기는 최대 인원. 더 많으면 서버가 같은 serverTime으로 나눠 보냄
export const maxSnapshotEntries = Math.floor((maxPacketSize - 4 - 8 - 2) / (2 + poseBytes));

// 지난 스냅숏 뒤로 자세가 바뀐 사람들. serverTime으로 보간함
export const WorldSnapshot = definePacket<WorldSnapshotPacket>('WorldSnapshot', EnginePacketId.S2C_WorldSnapshot, {
    read: (reader) => {
        const serverTime = reader.readUInt64();
        const count = reader.readUInt16();

        if (count > maxSnapshotEntries) {
            throw new PacketError(`too many snapshot entries: ${count}`);
        }

        const entries = [];

        for (let i = 0; i < count; ++i) {
            entries.push({ entityId: reader.readUInt16(), pose: readPose(reader) });
        }

        return { serverTime, entries };
    },
    write: (writer, packet) => {
        writer.writeUInt64(packet.serverTime);
        writer.writeUInt16(packet.entries.length);

        for (const entry of packet.entries) {
            writer.writeUInt16(entry.entityId);
            writePose(writer, entry.pose);
        }
    },
});
