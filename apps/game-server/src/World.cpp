#include "metaverse/server/World.hpp"

#include "realtimenet/utility/Log.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

namespace metaverse
{
    World::World(WorldSettings settings) : m_settings(std::move(settings))
    {
        if (!isInBounds(m_settings.spawn.position))
        {
            realtimenet::logWarning("World spawn is outside the bounds, every move will be rejected");
        }
    }

    bool World::add(const std::shared_ptr<User> &user, Clock::time_point now)
    {
        if (m_entities.contains(user->getSessionId()))
        {
            return true;
        }

        const std::optional<EntityId> id = allocateId();

        if (!id)
        {
            realtimenet::logError("World is full, ", user->getNickname(), " cannot enter");
            return false;
        }

        Entity &entity = m_entities[user->getSessionId()];
        entity.user = user;
        entity.id = *id;
        entity.pose = m_settings.spawn;
        entity.lastMoveTime = now;
        entity.moveTokens = m_settings.moveBurst;
        entity.lastRefill = now;
        m_sessionsByEntity.emplace(*id, user->getSessionId());

        sendWorldTo(entity);
        sendToOthers(describe(entity), entity);
        return true;
    }

    void World::resend(const User &user) const
    {
        const auto found = m_entities.find(user.getSessionId());

        if (found != m_entities.end())
        {
            sendWorldTo(found->second);
        }
    }

    void World::remove(const User &user)
    {
        const auto found = m_entities.find(user.getSessionId());

        if (found == m_entities.end())
        {
            return;
        }

        const s2c::PlayerLeft left(found->second.id);
        sendToOthers(left, found->second);
        m_sessionsByEntity.erase(found->second.id);
        m_entities.erase(found);
    }

    void World::handleMove(const User &user, const c2s::Move &packet, Clock::time_point now)
    {
        const auto found = m_entities.find(user.getSessionId());

        if (found == m_entities.end())
        {
            return;
        }

        Entity &entity = found->second;

        // 너무 자주 보내면 버림. 다음 Move가 이어서 오므로 되돌리지 않음
        if (!takeMoveToken(entity, now))
        {
            return;
        }

        const Vec3 &from = entity.pose.position;
        const Vec3 &to = packet.pose.position;
        const float distance = std::hypot(to.x - from.x, to.y - from.y, to.z - from.z);
        const auto elapsed = std::clamp(now - entity.lastMoveTime, Clock::duration::zero(),
                                        std::chrono::duration_cast<Clock::duration>(maxMoveGap));
        const float seconds = std::chrono::duration<float>(elapsed).count();
        const float allowed = m_settings.maxSpeed * seconds * speedTolerance + distanceSlack;
        entity.lastMoveTime = now;

        if (!isInBounds(to) || distance > allowed)
        {
            entity.user->send(s2c::MoveRejected(entity.pose));
            return;
        }

        // 방향은 -π~π로 맞춰 둠. 받는 쪽 보간이 짧은 쪽으로 돌도록
        Pose pose = packet.pose;
        pose.yaw = std::remainder(pose.yaw, 2.0f * std::numbers::pi_v<float>);

        if (pose != entity.pose)
        {
            entity.pose = pose;
            entity.changed = true;
        }
    }

    void World::sendSnapshot(Clock::time_point now)
    {
        std::vector<s2c::WorldSnapshot::Entry> changed;

        for (auto &[sessionId, entity] : m_entities)
        {
            if (entity.changed)
            {
                changed.push_back({entity.id, entity.pose});
                entity.changed = false;
            }
        }

        if (changed.empty())
        {
            return;
        }

        s2c::WorldSnapshot snapshot;
        snapshot.serverTime = static_cast<std::uint64_t>(std::max<std::int64_t>(
            0, std::chrono::duration_cast<std::chrono::milliseconds>(now - m_startTime).count()));

        // 한 패킷에 담기지 않으면 같은 serverTime으로 나눠 보냄
        for (std::size_t begin = 0; begin < changed.size(); begin += s2c::WorldSnapshot::maxEntries)
        {
            const std::size_t end = std::min(changed.size(), begin + s2c::WorldSnapshot::maxEntries);
            snapshot.entries.assign(changed.begin() + static_cast<std::ptrdiff_t>(begin),
                                    changed.begin() + static_cast<std::ptrdiff_t>(end));
            const std::shared_ptr<const realtimenet::PacketBuffer> buffer = snapshot.serialize();

            for (const auto &[sessionId, entity] : m_entities)
            {
                entity.user->send(buffer);
            }
        }
    }

    std::optional<Pose> World::findPose(const User &user) const
    {
        const auto found = m_entities.find(user.getSessionId());
        return found == m_entities.end() ? std::nullopt : std::optional<Pose>(found->second.pose);
    }

    std::optional<EntityId> World::findEntityId(const User &user) const
    {
        const auto found = m_entities.find(user.getSessionId());
        return found == m_entities.end() ? std::nullopt : std::optional<EntityId>(found->second.id);
    }

    std::optional<EntityId> World::allocateId()
    {
        constexpr std::size_t idCount = std::numeric_limits<EntityId>::max();

        if (m_sessionsByEntity.size() >= idCount)
        {
            return std::nullopt;
        }

        // 1부터 차례로 주고 끝에 닿으면 처음부터 비어 있는 것을 찾음. 방금 나간 사람의 id를 바로 다시 주지 않으려고
        while (m_nextId == 0 || m_sessionsByEntity.contains(m_nextId))
        {
            ++m_nextId;
        }

        return m_nextId++;
    }

    bool World::isInBounds(const Vec3 &position) const
    {
        const Vec3 &min = m_settings.boundsMin;
        const Vec3 &max = m_settings.boundsMax;
        return position.x >= min.x && position.x <= max.x && position.y >= min.y && position.y <= max.y &&
               position.z >= min.z && position.z <= max.z;
    }

    bool World::takeMoveToken(Entity &entity, Clock::time_point now) const
    {
        const double seconds = std::chrono::duration<double>(now - entity.lastRefill).count();

        if (seconds > 0)
        {
            entity.moveTokens = std::min(m_settings.moveBurst, entity.moveTokens + seconds * m_settings.movesPerSecond);
            entity.lastRefill = now;
        }

        if (entity.moveTokens < 1.0)
        {
            return false;
        }

        entity.moveTokens -= 1.0;
        return true;
    }

    s2c::PlayerJoined World::describe(const Entity &entity)
    {
        return s2c::PlayerJoined(entity.id, entity.user->getUserId(), entity.user->getNickname(), entity.pose);
    }

    void World::sendWorldTo(const Entity &entity) const
    {
        entity.user->send(s2c::WorldEntered(entity.id, entity.pose));

        for (const auto &[sessionId, other] : m_entities)
        {
            if (&other != &entity)
            {
                entity.user->send(describe(other));
            }
        }
    }

    void World::sendToOthers(const realtimenet::PacketBase &packet, const Entity &except) const
    {
        const std::shared_ptr<const realtimenet::PacketBuffer> buffer = packet.serialize();

        if (!buffer)
        {
            return;
        }

        for (const auto &[sessionId, entity] : m_entities)
        {
            if (&entity != &except)
            {
                entity.user->send(buffer);
            }
        }
    }
} // namespace metaverse
