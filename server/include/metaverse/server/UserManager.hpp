#pragma once

#include "metaverse/server/User.hpp"
#include "realtimenet/packet/Packet.hpp"
#include "realtimenet/server/Session.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace metaverse
{
    // 입장한(닉네임을 정한) 사용자 목록. 세션 하나에 사용자 하나. 로그인만 하고 닉네임이 없는 사용자는 없음
    // 네트워크 스레드 하나에서만 쓰므로 잠금 없음
    class UserManager
    {
    public:
        UserManager() = default;

        UserManager(const UserManager &) = delete;
        UserManager &operator=(const UserManager &) = delete;

        // 세션에 이미 사용자가 있거나 닉네임이 쓰이고 있으면 nullptr
        std::shared_ptr<User> add(const std::shared_ptr<realtimenet::Session> &session, UserId userId,
                                  std::string nickname);

        // 없으면 아무것도 하지 않음
        void remove(User::SessionId sessionId);

        std::shared_ptr<User> find(User::SessionId sessionId) const;

        std::shared_ptr<User> findByNickname(const std::string &nickname) const;

        bool isNicknameTaken(const std::string &nickname) const
        {
            return m_idsByNickname.contains(nickname);
        }

        std::size_t size() const
        {
            return m_users.size();
        }

        void forEach(const std::function<void(const std::shared_ptr<User> &)> &visit) const;

        // 한 번만 직렬화해서 모두에게 보냄. 최대 크기를 넘으면 보내지 않고 false
        bool broadcast(const realtimenet::PacketBase &packet, const User *except = nullptr) const;

    private:
        std::unordered_map<User::SessionId, std::shared_ptr<User>> m_users;
        std::unordered_map<std::string, User::SessionId> m_idsByNickname;
    };
} // namespace metaverse
