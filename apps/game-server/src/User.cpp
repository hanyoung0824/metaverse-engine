#include "metaverse/server/User.hpp"

#include <utility>

namespace metaverse
{
    User::User(std::shared_ptr<realtimenet::Session> session, UserId userId, std::string nickname)
        : m_session(std::move(session)), m_userId(userId), m_nickname(std::move(nickname))
    {
    }

    bool User::send(const realtimenet::PacketBase &packet)
    {
        return m_session->send(packet);
    }

    void User::send(std::shared_ptr<const realtimenet::PacketBuffer> buffer)
    {
        m_session->send(std::move(buffer));
    }
} // namespace metaverse
