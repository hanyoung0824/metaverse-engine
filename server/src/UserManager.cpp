#include "metaverse/server/UserManager.hpp"

#include <utility>

namespace metaverse
{
    std::shared_ptr<User> UserManager::add(const std::shared_ptr<realtimenet::Session> &session, UserId userId,
                                           std::string nickname)
    {
        if (m_users.contains(session->getId()) || isNicknameTaken(nickname))
        {
            return nullptr;
        }

        auto user = std::make_shared<User>(session, userId, std::move(nickname));
        m_users.emplace(user->getSessionId(), user);
        m_idsByNickname.emplace(user->getNickname(), user->getSessionId());
        return user;
    }

    void UserManager::remove(User::SessionId id)
    {
        const auto it = m_users.find(id);

        if (it == m_users.end())
        {
            return;
        }

        m_idsByNickname.erase(it->second->getNickname());
        m_users.erase(it);
    }

    std::shared_ptr<User> UserManager::find(User::SessionId id) const
    {
        const auto it = m_users.find(id);
        return it != m_users.end() ? it->second : nullptr;
    }

    std::shared_ptr<User> UserManager::findByNickname(const std::string &nickname) const
    {
        const auto it = m_idsByNickname.find(nickname);
        return it != m_idsByNickname.end() ? find(it->second) : nullptr;
    }

    void UserManager::forEach(const std::function<void(const std::shared_ptr<User> &)> &visit) const
    {
        for (const auto &[id, user] : m_users)
        {
            visit(user);
        }
    }

    bool UserManager::broadcast(const realtimenet::PacketBase &packet, const User *except) const
    {
        std::shared_ptr<const realtimenet::PacketBuffer> buffer = packet.serialize();

        if (!buffer)
        {
            return false;
        }

        for (const auto &[id, user] : m_users)
        {
            if (user.get() != except)
            {
                user->send(buffer);
            }
        }

        return true;
    }
} // namespace metaverse
