#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"
#include "realtimenet/packet/Packet.hpp"
#include "realtimenet/server/Session.hpp"

#include <memory>
#include <string>

namespace metaverse
{
    // 로그인하고 닉네임을 정해 입장한 사용자. 세션에 묶이므로 재접속해도 유지됨
    // 연결과 재접속은 realtime-net의 Session이 맡고, User는 그 위의 사용자 정보만 가짐
    // 모든 함수는 네트워크 스레드에서만 호출
    class User
    {
    public:
        using SessionId = realtimenet::Session::SessionId;

    public:
        User(std::shared_ptr<realtimenet::Session> session, UserId userId, std::string nickname);

        User(const User &) = delete;
        User &operator=(const User &) = delete;

        // 계정 id (DB의 account_id). 다시 로그인해도 같음
        UserId getUserId() const
        {
            return m_userId;
        }

        // 이번 접속의 세션 id. 다시 로그인하면 바뀜
        SessionId getSessionId() const
        {
            return m_session->getId();
        }

        const std::string &getNickname() const
        {
            return m_nickname;
        }

        const std::shared_ptr<realtimenet::Session> &getSession() const
        {
            return m_session;
        }

        // 재접속을 기다리는 중이면 false
        bool isConnected() const
        {
            return m_session->isConnected();
        }

        // 직렬화해서 보냄. 최대 크기를 넘으면 보내지 않고 false
        bool send(const realtimenet::PacketBase &packet);

        // 재접속을 기다리는 동안 보낸 것은 버림
        void send(std::shared_ptr<const realtimenet::PacketBuffer> buffer);

    private:
        const std::shared_ptr<realtimenet::Session> m_session;
        const UserId m_userId;
        const std::string m_nickname;
    };
} // namespace metaverse
