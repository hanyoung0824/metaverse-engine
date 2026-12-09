#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"
#include "realtimenet/packet/Packet.hpp"
#include "realtimenet/packet/PacketReader.hpp"
#include "realtimenet/packet/PacketWriter.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// 월드: 입장한 사용자가 3D 공간에서 움직이는 위치 동기화. 카트리지가 EngineServer::enableWorld()로 켬
// 위치의 주인은 서버. 클라이언트는 자기 위치를 바로 움직이고 서버가 거부하면 서버 위치로 돌아감
//
//   1. 입장하면 WorldEntered(내 엔티티 id, 시작 위치), 이미 있던 사람마다 PlayerJoined
//   2. 클라이언트는 움직이는 동안 초당 10번쯤 Move(자세)
//   3. 서버는 속도와 범위를 검사해 받아들이거나 본인에게 MoveRejected(서버 자세)
//   4. 서버는 정해진 주기로 바뀐 사람만 묶어 WorldSnapshot을 공간 전체에 보냄
//   5. 들어오고 나가면 PlayerJoined, PlayerLeft
//
// 좌표는 미터, Y가 위. 방향(yaw)은 Y축 둘레 라디안
namespace metaverse
{
    // 공간 안에서 사용자를 가리키는 값. 스냅숏마다 uint64 userId를 싣지 않으려고 둠
    using EntityId = std::uint16_t;

    // 아바타가 하는 동작. 클라이언트는 이걸로 애니메이션을 고름
    enum class Motion : std::uint16_t
    {
        Idle = 0,
        Walk = 1,
        Run = 2,
    };

    constexpr Motion lastMotion = Motion::Run;

    // 이보다 먼 좌표는 조작된 패킷으로 봄. 공간의 실제 범위는 서버 설정(WorldSettings)이 따로 검사함
    constexpr float maxCoordinate = 100000.0f;

    struct Vec3
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;

        friend bool operator==(const Vec3 &, const Vec3 &) = default;
    };

    // 위치, 방향, 동작. 18바이트
    struct Pose
    {
        Vec3 position;
        float yaw = 0.0f;
        Motion motion = Motion::Idle;

        friend bool operator==(const Pose &, const Pose &) = default;

        bool read(realtimenet::PacketReader &reader)
        {
            std::uint16_t value = 0;

            if (!reader.readFloat32(position.x) || !reader.readFloat32(position.y) || !reader.readFloat32(position.z) ||
                !reader.readFloat32(yaw) || !reader.readUInt16(value))
            {
                return false;
            }

            motion = static_cast<Motion>(value);
            return true;
        }

        // 숫자가 유한하고 좌표가 maxCoordinate 안이며 아는 동작인지
        bool isValid() const
        {
            const auto inRange = [](float value) { return std::isfinite(value) && std::abs(value) <= maxCoordinate; };

            return inRange(position.x) && inRange(position.y) && inRange(position.z) && std::isfinite(yaw) &&
                   motion <= lastMotion;
        }

        void write(realtimenet::PacketWriter &writer) const
        {
            writer.writeFloat32(position.x);
            writer.writeFloat32(position.y);
            writer.writeFloat32(position.z);
            writer.writeFloat32(yaw);
            writer.writeUInt16(static_cast<std::uint16_t>(motion));
        }
    };

    constexpr std::size_t poseBytes = 18;
} // namespace metaverse

namespace metaverse::c2s
{
    // 내 자세. 움직이는 동안 초당 10번쯤, 멈춰 있으면 바뀔 때만 보냄
    class Move : public realtimenet::Packet<EnginePacketId::C2S_Move>
    {
    public:
        Move() = default;
        explicit Move(Pose pose) : pose(pose) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return pose.read(reader);
        }

        // NaN, 무한대, 터무니없는 좌표는 조작된 패킷으로 보고 연결을 끊음. 속도와 공간 범위는 서버가 따로 검사
        bool validate() const override
        {
            return pose.isValid();
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            pose.write(writer);
        }

    public:
        Pose pose;
    };
} // namespace metaverse::c2s

namespace metaverse::s2c
{
    // 서버가 Move를 받아들이지 않음. 클라이언트는 이 자세로 돌아감
    class MoveRejected : public realtimenet::Packet<EnginePacketId::S2C_MoveRejected>
    {
    public:
        MoveRejected() = default;
        explicit MoveRejected(Pose pose) : pose(pose) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return pose.read(reader);
        }

        bool validate() const override
        {
            return pose.isValid();
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            pose.write(writer);
        }

    public:
        Pose pose;
    };

    // 월드에 들어감. 입장할 때와 세션이 끊겼다 이어질 때 본인에게 보냄
    // 이어서 이미 있던 사람마다 PlayerJoined가 옴
    class WorldEntered : public realtimenet::Packet<EnginePacketId::S2C_WorldEntered>
    {
    public:
        WorldEntered() = default;
        WorldEntered(EntityId entityId, Pose pose) : entityId(entityId), pose(pose) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readUInt16(entityId) && pose.read(reader);
        }

        bool validate() const override
        {
            return pose.isValid();
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(entityId);
            pose.write(writer);
        }

    public:
        EntityId entityId = 0;
        Pose pose;
    };

    // 다른 사람이 들어옴(또는 내가 들어갔을 때 이미 있던 사람)
    class PlayerJoined : public realtimenet::Packet<EnginePacketId::S2C_PlayerJoined>
    {
    public:
        PlayerJoined() = default;
        PlayerJoined(EntityId entityId, UserId userId, std::string nickname, Pose pose)
            : entityId(entityId), userId(userId), nickname(std::move(nickname)), pose(pose)
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readUInt16(entityId) && reader.readUInt64(userId) && reader.readString(nickname) &&
                   pose.read(reader);
        }

        bool validate() const override
        {
            return nickname.size() <= maxNicknameBytes && pose.isValid();
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(entityId);
            writer.writeUInt64(userId);
            writer.writeString(nickname);
            pose.write(writer);
        }

    public:
        EntityId entityId = 0;
        UserId userId = 0;
        std::string nickname;
        Pose pose;
    };

    class PlayerLeft : public realtimenet::Packet<EnginePacketId::S2C_PlayerLeft>
    {
    public:
        PlayerLeft() = default;
        explicit PlayerLeft(EntityId entityId) : entityId(entityId) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readUInt16(entityId);
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(entityId);
        }

    public:
        EntityId entityId = 0;
    };

    // 지난 스냅숏 뒤로 자세가 바뀐 사람들. 받는 쪽은 serverTime으로 보간함
    // 한 패킷에 maxEntries명까지. 더 많으면 서버가 같은 serverTime으로 나눠 보냄
    class WorldSnapshot : public realtimenet::Packet<EnginePacketId::S2C_WorldSnapshot>
    {
    public:
        struct Entry
        {
            EntityId entityId = 0;
            Pose pose;

            friend bool operator==(const Entry &, const Entry &) = default;
        };

        // 헤더 4, serverTime 8, 개수 2를 뺀 나머지를 한 사람 20바이트로 나눔
        static constexpr std::size_t maxEntries = (realtimenet::maxPacketSize - 4 - 8 - 2) / (2 + poseBytes);

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t count = 0;

            if (!reader.readUInt64(serverTime) || !reader.readUInt16(count) || count > maxEntries)
            {
                return false;
            }

            entries.resize(count);

            for (Entry &entry : entries)
            {
                if (!reader.readUInt16(entry.entityId) || !entry.pose.read(reader))
                {
                    return false;
                }
            }

            return true;
        }

        bool validate() const override
        {
            if (entries.size() > maxEntries)
            {
                return false;
            }

            for (const Entry &entry : entries)
            {
                if (!entry.pose.isValid())
                {
                    return false;
                }
            }

            return true;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt64(serverTime);
            writer.writeUInt16(static_cast<std::uint16_t>(entries.size()));

            for (const Entry &entry : entries)
            {
                writer.writeUInt16(entry.entityId);
                entry.pose.write(writer);
            }
        }

    public:
        // 서버가 시작한 뒤 흐른 밀리초
        std::uint64_t serverTime = 0;
        std::vector<Entry> entries;
    };
} // namespace metaverse::s2c
