#pragma once

#include "metaverse/protocol/WorldPackets.hpp"
#include "metaverse/server/User.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>

namespace metaverse
{
    // 월드 설정. 카트리지가 EngineServer::enableWorld()로 넘김. 좌표는 미터, Y가 위
    struct WorldSettings
    {
        // 입장한 사람이 처음 서는 자세
        Pose spawn;

        // 움직일 수 있는 범위(경계 상자). 밖으로 가는 Move는 거부함
        Vec3 boundsMin{-100.0f, -10.0f, -100.0f};
        Vec3 boundsMax{100.0f, 50.0f, 100.0f};

        // 초당 최대 이동 거리. 달리기를 포함한 가장 빠른 속도로 둠
        float maxSpeed = 7.0f;

        // 이 주기마다 바뀐 자세를 묶어 보냄(기본 50ms, 20Hz)
        std::chrono::milliseconds snapshotInterval{50};

        // 한 사람이 보낼 수 있는 Move. 초당 movesPerSecond개, 몰아서 moveBurst개까지. 넘친 것은 버림
        // 클라는 움직이는 동안 초당 20번쯤 보내고 동작이 바뀌면 더 보내므로 여유를 둠
        double movesPerSecond = 30.0;
        double moveBurst = 60.0;
    };

    // 입장한 사용자들이 함께 있는 3D 공간 하나. 지금은 서버 전체가 한 공간
    // 위치의 주인은 서버. Move를 검사해 받아들이고, 바뀐 자세를 sendSnapshot()에서 묶어 보냄
    // EngineServer가 입장, 재접속, 퇴장에 맞춰 부름. 네트워크 스레드에서만 사용
    class World
    {
    public:
        using Clock = std::chrono::steady_clock;

        // 거리 검사에서 속도 × 시간에 곱하고 더하는 여유. 네트워크 지연으로 Move가 몰려 와도 거부하지 않도록
        static constexpr float speedTolerance = 1.5f;
        static constexpr float distanceSlack = 0.5f;

        // 마지막으로 받은 뒤 이보다 오래 지나도 이만큼만 움직였다고 봄. 오래 멈춰 있다가 순간 이동하지 못하게
        static constexpr std::chrono::milliseconds maxMoveGap{1000};

        explicit World(WorldSettings settings);

        World(const World &) = delete;
        World &operator=(const World &) = delete;

        const WorldSettings &getSettings() const
        {
            return m_settings;
        }

        // 입장. 엔티티를 주고 본인에게 WorldEntered와 다른 사람들을, 다른 사람들에게 PlayerJoined를 보냄
        // 엔티티 id가 모두 쓰이고 있으면 false
        bool add(const std::shared_ptr<User> &user, Clock::time_point now = Clock::now());

        // 재접속. 끊긴 동안 놓친 것이 있으므로 본인에게 WorldEntered와 다른 사람들을 다시 보냄. 자세는 그대로
        void resend(const User &user) const;

        // 퇴장. 다른 사람들에게 PlayerLeft를 보냄. 월드에 없으면 아무것도 하지 않음
        void remove(const User &user);

        // 받아들이면 다음 스냅숏에 실림. 범위 밖이거나 너무 빠르면 본인에게 MoveRejected
        void handleMove(const User &user, const c2s::Move &packet, Clock::time_point now = Clock::now());

        // 지난번 뒤로 자세가 바뀐 사람들을 모두에게 보냄. 바뀐 사람이 없으면 보내지 않음
        void sendSnapshot(Clock::time_point now = Clock::now());

        // 월드에 없으면 nullopt
        std::optional<Pose> findPose(const User &user) const;

        std::optional<EntityId> findEntityId(const User &user) const;

        std::size_t size() const
        {
            return m_entities.size();
        }

    private:
        struct Entity
        {
            std::shared_ptr<User> user;
            EntityId id = 0;
            Pose pose;
            // 마지막으로 받아들이거나 거부한 Move. 다음 Move의 거리 검사 기준
            Clock::time_point lastMoveTime;
            double moveTokens = 0.0;
            Clock::time_point lastRefill;
            // 다음 스냅숏에 실을지
            bool changed = false;
        };

        std::optional<EntityId> allocateId();

        bool isInBounds(const Vec3 &position) const;

        bool takeMoveToken(Entity &entity, Clock::time_point now) const;

        // 다른 사람이 보는 이 엔티티
        static s2c::PlayerJoined describe(const Entity &entity);

        void sendWorldTo(const Entity &entity) const;

        void sendToOthers(const realtimenet::PacketBase &packet, const Entity &except) const;

    private:
        const WorldSettings m_settings;
        const Clock::time_point m_startTime = Clock::now();
        std::unordered_map<User::SessionId, Entity> m_entities;
        std::unordered_map<EntityId, User::SessionId> m_sessionsByEntity;
        EntityId m_nextId = 1;
    };
} // namespace metaverse
