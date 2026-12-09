#include "metaverse/server/World.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace
{
    int failures = 0;

    void check(bool condition, const char *expression, int line)
    {
        if (!condition)
        {
            std::cerr << "FAILED line " << line << ": " << expression << '\n';
            ++failures;
        }
    }

#define CHECK(expression) check((expression), #expression, __LINE__)

    using namespace std::chrono_literals;
    using metaverse::Motion;
    using metaverse::Pose;
    using Clock = metaverse::World::Clock;

    // 보낸 패킷을 모아 둠
    class FakeConnection : public realtimenet::Connection
    {
    public:
        void send(std::shared_ptr<const Buffer> data) override
        {
            sent.push_back(std::move(data));
        }

        void close() override {}

        void reset() override {}

        bool isClosed() const override
        {
            return false;
        }

        ConnectionId getId() const override
        {
            return 0;
        }

        const std::string &getAddress() const override
        {
            return m_address;
        }

        // 보낸 패킷의 id를 차례로
        std::vector<std::uint16_t> ids() const
        {
            std::vector<std::uint16_t> result;

            for (const auto &buffer : sent)
            {
                result.push_back(static_cast<std::uint16_t>((*buffer)[2] | (*buffer)[3] << 8));
            }

            return result;
        }

        // 마지막으로 보낸 패킷을 T로 읽음
        template <typename T> T last() const
        {
            T packet;

            if (sent.empty())
            {
                ++failures;
                return packet;
            }

            realtimenet::PacketReader reader(std::span<const std::uint8_t>(*sent.back()).subspan(4));
            CHECK(static_cast<std::uint16_t>((*sent.back())[2] | (*sent.back())[3] << 8) == T::id);
            CHECK(packet.read(reader) && reader.isEnd() && packet.validate());
            return packet;
        }

        std::vector<std::shared_ptr<const Buffer>> sent;

    private:
        std::string m_address = "test";
    };

    class FakeSession : public realtimenet::Session
    {
    public:
        explicit FakeSession(SessionId id) : m_id(id) {}

        SessionId getId() const override
        {
            return m_id;
        }

        std::shared_ptr<realtimenet::Connection> getConnection() const override
        {
            return connection;
        }

        void close() override {}

        void reset() override {}

        std::shared_ptr<FakeConnection> connection = std::make_shared<FakeConnection>();

    private:
        SessionId m_id;
    };

    struct Player
    {
        std::shared_ptr<FakeSession> session;
        std::shared_ptr<metaverse::User> user;

        FakeConnection &connection() const
        {
            return *session->connection;
        }
    };

    Player makePlayer(realtimenet::Session::SessionId id, std::string nickname)
    {
        auto session = std::make_shared<FakeSession>(id);
        auto user = std::make_shared<metaverse::User>(session, id * 100, std::move(nickname));
        return {session, user};
    }

    constexpr auto entered = static_cast<std::uint16_t>(metaverse::EnginePacketId::S2C_WorldEntered);
    constexpr auto joined = static_cast<std::uint16_t>(metaverse::EnginePacketId::S2C_PlayerJoined);
    constexpr auto left = static_cast<std::uint16_t>(metaverse::EnginePacketId::S2C_PlayerLeft);
    constexpr auto snapshot = static_cast<std::uint16_t>(metaverse::EnginePacketId::S2C_WorldSnapshot);

    metaverse::WorldSettings settings()
    {
        metaverse::WorldSettings result;
        result.spawn = Pose{{1, 0, 2}, 0, Motion::Idle};
        result.boundsMin = {-10, -1, -10};
        result.boundsMax = {10, 5, 10};
        result.maxSpeed = 4;
        return result;
    }

    metaverse::c2s::Move move(float x, float z, Motion motion = Motion::Walk)
    {
        return metaverse::c2s::Move(Pose{{x, 0, z}, 0, motion});
    }

    void enterAndLeave()
    {
        metaverse::World world(settings());
        const auto now = Clock::now();
        Player holmes = makePlayer(1, "holmes");
        Player watson = makePlayer(2, "watson");

        CHECK(world.add(holmes.user, now));
        CHECK(holmes.connection().ids() == std::vector<std::uint16_t>{entered});
        const auto holmesEntered = holmes.connection().last<metaverse::s2c::WorldEntered>();
        CHECK(holmesEntered.pose == settings().spawn);

        CHECK(world.add(watson.user, now));
        // 왓슨은 자기 입장과 이미 있던 홈즈를, 홈즈는 왓슨이 들어온 것을 받음
        CHECK((watson.connection().ids() == std::vector<std::uint16_t>{entered, joined}));
        CHECK((holmes.connection().ids() == std::vector<std::uint16_t>{entered, joined}));
        const auto watsonJoined = holmes.connection().last<metaverse::s2c::PlayerJoined>();
        CHECK(watsonJoined.nickname == "watson" && watsonJoined.userId == 200);
        CHECK(watsonJoined.entityId != holmesEntered.entityId);
        CHECK(world.size() == 2);

        world.remove(*watson.user);
        world.remove(*watson.user);
        CHECK(world.size() == 1);
        CHECK(holmes.connection().ids().back() == left);
        CHECK(holmes.connection().last<metaverse::s2c::PlayerLeft>().entityId == watsonJoined.entityId);
        CHECK(!world.findPose(*watson.user));
    }

    void movesGoIntoTheSnapshot()
    {
        metaverse::World world(settings());
        const auto start = Clock::now();
        Player holmes = makePlayer(1, "holmes");
        Player watson = makePlayer(2, "watson");
        world.add(holmes.user, start);
        world.add(watson.user, start);
        holmes.connection().sent.clear();
        watson.connection().sent.clear();

        // 0.5초에 1.5m: 최대 4m/s 안
        world.handleMove(*holmes.user, move(1, 3.5f), start + 500ms);
        CHECK(holmes.connection().sent.empty());
        CHECK(world.findPose(*holmes.user)->position.z == 3.5f);

        world.sendSnapshot(start + 600ms);
        const auto received = watson.connection().last<metaverse::s2c::WorldSnapshot>();
        CHECK(received.entries.size() == 1);
        CHECK(received.entries[0].entityId == *world.findEntityId(*holmes.user));
        CHECK(received.entries[0].pose.motion == Motion::Walk);
        // 본인도 받음(서버가 받아들인 자세 확인용)
        CHECK(holmes.connection().ids().back() == snapshot);

        // 바뀐 게 없으면 보내지 않음
        const std::size_t before = watson.connection().sent.size();
        world.sendSnapshot(start + 700ms);
        CHECK(watson.connection().sent.size() == before);
    }

    void rejectsTooFastAndOutOfBounds()
    {
        metaverse::World world(settings());
        const auto start = Clock::now();
        Player holmes = makePlayer(1, "holmes");
        world.add(holmes.user, start);
        holmes.connection().sent.clear();

        // 0.1초에 5m: 4 × 0.1 × 1.5 + 0.5 = 1.1m를 넘음
        world.handleMove(*holmes.user, move(1, 7), start + 100ms);
        CHECK(holmes.connection().last<metaverse::s2c::MoveRejected>().pose == settings().spawn);
        CHECK(world.findPose(*holmes.user) == settings().spawn);

        // 오래 멈춰 있어도 1초만큼만 인정: 4 × 1 × 1.5 + 0.5 = 6.5m
        world.handleMove(*holmes.user, move(1, 8), start + 60s);
        CHECK(holmes.connection().sent.size() == 1);
        world.handleMove(*holmes.user, move(-8, 2), start + 120s);
        CHECK(holmes.connection().sent.size() == 2);

        // 경계 밖
        world.handleMove(*holmes.user, move(1, 11), start + 180s);
        CHECK(holmes.connection().sent.size() == 3);
        CHECK(world.findPose(*holmes.user)->position.z == 8);
    }

    void dropsMovesOverTheRate()
    {
        metaverse::WorldSettings limited = settings();
        limited.movesPerSecond = 10;
        limited.moveBurst = 2;
        metaverse::World world(limited);
        const auto start = Clock::now();
        Player holmes = makePlayer(1, "holmes");
        world.add(holmes.user, start);

        world.handleMove(*holmes.user, move(1, 2.1f), start);
        world.handleMove(*holmes.user, move(1, 2.2f), start);
        // 토큰이 없어 버림. 거부도 하지 않음
        world.handleMove(*holmes.user, move(1, 2.3f), start);
        CHECK(world.findPose(*holmes.user)->position.z == 2.2f);
        // 0.1초 뒤 하나가 채워짐
        world.handleMove(*holmes.user, move(1, 2.4f), start + 100ms);
        CHECK(world.findPose(*holmes.user)->position.z == 2.4f);
    }

    void resendAfterReconnect()
    {
        metaverse::World world(settings());
        const auto now = Clock::now();
        Player holmes = makePlayer(1, "holmes");
        Player watson = makePlayer(2, "watson");
        world.add(holmes.user, now);
        world.add(watson.user, now);
        watson.connection().sent.clear();

        world.resend(*watson.user);
        CHECK((watson.connection().ids() == std::vector<std::uint16_t>{entered, joined}));
    }

    void reusesNoIdInUse()
    {
        metaverse::World world(settings());
        const auto now = Clock::now();
        std::vector<Player> players;

        for (realtimenet::Session::SessionId id = 1; id <= 3; ++id)
        {
            players.push_back(makePlayer(id, "p" + std::to_string(id)));
            world.add(players.back().user, now);
        }

        world.remove(*players[1].user);
        Player late = makePlayer(9, "late");
        world.add(late.user, now);
        CHECK(*world.findEntityId(*late.user) != *world.findEntityId(*players[0].user));
        CHECK(*world.findEntityId(*late.user) != *world.findEntityId(*players[2].user));
        CHECK(*world.findEntityId(*late.user) != 0);
    }
} // namespace

int main()
{
    enterAndLeave();
    movesGoIntoTheSnapshot();
    rejectsTooFastAndOutOfBounds();
    dropsMovesOverTheRate();
    resendAfterReconnect();
    reusesNoIdInUse();

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
