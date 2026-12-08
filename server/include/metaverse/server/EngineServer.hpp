#pragma once

#include "metaverse/protocol/EnginePackets.hpp"
#include "metaverse/server/Database.hpp"
#include "metaverse/server/User.hpp"
#include "metaverse/server/UserManager.hpp"
#include "realtimenet/server/Server.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace metaverse
{
    // 엔진 서버. 로그인을 받아 세션을 시작하고 User를 만들며, 세션이 끝나면 User를 지움
    // 콘텐츠 서버는 이걸 상속해 registerUserHandler()로 패킷을 받고 onUser*() 훅에서 게임 규칙만 씀
    // 핸들러와 훅은 모두 네트워크 스레드에서 호출
    class EngineServer : public realtimenet::Server
    {
    public:
        // DB를 쓰면 run() 전에 호출. 접속을 확인하고 DB 스레드를 시작함
        // 실패하면 이유를 표준 오류로 출력하고 false. 접속 문자열 예: postgresql://user:pass@host:5432/db
        bool startDatabase(std::string connectionString)
        {
            return m_database.start(std::move(connectionString));
        }

    protected:
        // configPath는 설정 파일 경로. 비어 있으면 실행 파일 옆의 server-config.jsonc
        // contentProtocolVersion은 콘텐츠 패킷 형식이나 의미를 바꿀 때 올림
        EngineServer(std::string configPath, std::uint8_t contentProtocolVersion);

        // 로그인한 사용자에게서만 받는 패킷
        // handler(const std::shared_ptr<User>&, const T&)
        template <typename T, typename Handler> bool registerUserHandler(Handler handler)
        {
            static_assert(T::id >= firstContentPacketId, "content packet id must be firstContentPacketId or greater");

            return registerHandler<T>([this, handler = std::move(handler)](
                                          const std::shared_ptr<realtimenet::Session> &session, const T &packet) mutable {
                if (std::shared_ptr<User> user = m_users.find(session->getId()))
                {
                    handler(user, packet);
                }
            });
        }

        // startDatabase()를 부르지 않았으면 execute()한 작업은 버려짐
        Database &getDatabase()
        {
            return m_database;
        }

        UserManager &getUsers()
        {
            return m_users;
        }

        const UserManager &getUsers() const
        {
            return m_users;
        }

        // 로그인에 성공해 목록에 들어간 직후. 본인에게는 LoginResult를 보낸 뒤
        virtual void onUserEntered(const std::shared_ptr<User> &) {}

        // 연결이 끊겨 재접속을 기다리기 시작함. 아직 목록에 있음
        virtual void onUserDisconnected(const std::shared_ptr<User> &) {}

        // 재접속해 이전 세션을 이어 감
        virtual void onUserReconnected(const std::shared_ptr<User> &) {}

        // 세션이 끝나 목록에서 지운 직후. 이 사용자를 뺀 나머지에게 알리면 됨
        virtual void onUserLeft(const std::shared_ptr<User> &, realtimenet::SessionEndReason) {}

        // 네트워크 스레드가 멈춘 뒤, DB에 남은 작업까지 끝낸 다음에 불림 (onStop 대신 씀)
        virtual void onServerStopped() {}

        // DB 작업이 콘텐츠 객체를 쓸 수 있으므로 객체가 사라지기 전에 DB 스레드를 멈춤
        void onStop() final;

        // 세션 훅은 엔진이 User로 바꿔 onUser*()로 넘기므로 막음
        void onSessionResumed(const std::shared_ptr<realtimenet::Session> &session) final;

        void onSessionDetached(const std::shared_ptr<realtimenet::Session> &session) final;

        void onSessionEnded(const std::shared_ptr<realtimenet::Session> &session,
                            realtimenet::SessionEndReason reason) final;

    private:
        void handleLogin(const std::shared_ptr<realtimenet::Connection> &connection, const c2s::Login &packet);

    private:
        UserManager m_users;
        Database m_database{[this](std::function<void()> task) { post(std::move(task)); }};
    };
} // namespace metaverse
