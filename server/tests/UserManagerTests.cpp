#include "metaverse/server/UserManager.hpp"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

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

    class FakeConnection : public realtimenet::Connection
    {
    public:
        void send(std::shared_ptr<const Buffer>) override
        {
            ++sentCount;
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

        int sentCount = 0;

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

    class Notice : public realtimenet::Packet<1>
    {
    public:
        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readString(text);
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeString(text);
        }

        std::string text;
    };

    void addAndFind()
    {
        metaverse::UserManager users;
        auto session = std::make_shared<FakeSession>(7);

        auto user = users.add(session, 111, "holmes");
        CHECK(user != nullptr);
        CHECK(user->getSessionId() == 7);
        CHECK(user->getUserId() == 111);
        CHECK(users.size() == 1);
        CHECK(users.find(7) == user);
        CHECK(users.findByNickname("holmes") == user);
        CHECK(users.isNicknameTaken("holmes"));
        CHECK(users.find(8) == nullptr);
        CHECK(users.findByNickname("watson") == nullptr);
    }

    void rejectDuplicates()
    {
        metaverse::UserManager users;
        auto session = std::make_shared<FakeSession>(1);

        CHECK(users.add(session, 111, "holmes") != nullptr);
        CHECK(users.add(session, 117, "watson") == nullptr);
        CHECK(users.add(std::make_shared<FakeSession>(2), 111, "holmes") == nullptr);
        CHECK(users.size() == 1);
    }

    void removeFreesNickname()
    {
        metaverse::UserManager users;
        users.add(std::make_shared<FakeSession>(1), 111, "holmes");

        users.remove(1);
        users.remove(1);
        CHECK(users.size() == 0);
        CHECK(!users.isNicknameTaken("holmes"));
        CHECK(users.add(std::make_shared<FakeSession>(2), 111, "holmes") != nullptr);
    }

    void broadcastSkipsExcept()
    {
        metaverse::UserManager users;
        auto first = std::make_shared<FakeSession>(1);
        auto second = std::make_shared<FakeSession>(2);
        auto sender = users.add(first, 111, "holmes");
        users.add(second, 117, "watson");

        Notice notice;
        notice.text = "The game is afoot";
        CHECK(users.broadcast(notice, sender.get()));
        CHECK(first->connection->sentCount == 0);
        CHECK(second->connection->sentCount == 1);

        CHECK(users.broadcast(notice));
        CHECK(first->connection->sentCount == 1);
        CHECK(second->connection->sentCount == 2);
    }

    void broadcastRejectsOversizedPacket()
    {
        metaverse::UserManager users;
        auto session = std::make_shared<FakeSession>(1);
        users.add(session, 111, "holmes");

        Notice notice;
        notice.text = std::string(realtimenet::maxPacketSize, 'x');
        CHECK(!users.broadcast(notice));
        CHECK(session->connection->sentCount == 0);
    }

    void detachedUserDropsSends()
    {
        metaverse::UserManager users;
        auto session = std::make_shared<FakeSession>(1);
        auto user = users.add(session, 111, "holmes");
        session->connection = nullptr;

        Notice notice;
        CHECK(!user->isConnected());
        CHECK(user->send(notice));
    }
} // namespace

int main()
{
    addAndFind();
    rejectDuplicates();
    removeFreesNickname();
    broadcastSkipsExcept();
    broadcastRejectsOversizedPacket();
    detachedUserDropsSends();

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
