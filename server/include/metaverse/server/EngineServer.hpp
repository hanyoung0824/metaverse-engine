#pragma once

#include "metaverse/protocol/EnginePackets.hpp"
#include "metaverse/server/Cartridge.hpp"
#include "metaverse/server/Database.hpp"
#include "metaverse/server/User.hpp"
#include "metaverse/server/UserManager.hpp"
#include "realtimenet/server/Server.hpp"

#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace metaverse
{
    // 엔진 서버. 로그인을 받아 세션을 시작하고 User를 만들며, 세션이 끝나면 User를 지움
    // 게임 규칙은 끼운 Cartridge에 맡김. 콘텐츠는 이걸 상속하지 않고 Cartridge를 구현함
    // 핸들러와 훅은 모두 네트워크 스레드에서 호출
    class EngineServer final : public realtimenet::Server
    {
    public:
        // configPath는 설정 파일 경로. 비어 있으면 실행 파일 옆의 server-config.jsonc
        // 카트리지의 onLoad()를 여기서 부름
        EngineServer(std::string configPath, std::unique_ptr<Cartridge> cartridge);

        // DB를 쓰면 run() 전에 호출. 접속을 확인하고 DB 스레드를 시작함
        // 실패하면 이유를 표준 오류로 출력하고 false. 접속 문자열 예: postgresql://user:pass@host:5432/db
        bool startDatabase(std::string connectionString)
        {
            return m_database.start(std::move(connectionString));
        }

        // 로그인한 사용자에게서만 받는 패킷. Cartridge::onLoad()에서 등록함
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

        // 네트워크 스레드에서만 씀
        UserManager &getUsers()
        {
            return m_users;
        }

        const UserManager &getUsers() const
        {
            return m_users;
        }

        const Cartridge &getCartridge() const
        {
            return *m_cartridge;
        }

    private:
        void onStart() override;

        // DB 작업이 카트리지를 쓸 수 있으므로 카트리지가 사라지기 전에 DB 스레드를 멈춤
        void onStop() override;

        void onSessionResumed(const std::shared_ptr<realtimenet::Session> &session) override;

        void onSessionDetached(const std::shared_ptr<realtimenet::Session> &session) override;

        void onSessionEnded(const std::shared_ptr<realtimenet::Session> &session,
                            realtimenet::SessionEndReason reason) override;

        void handleLogin(const std::shared_ptr<realtimenet::Connection> &connection, const c2s::Login &packet);

    private:
        // DB 작업과 핸들러가 카트리지를 쓰므로 가장 먼저 만들고 가장 나중에 없앰
        const std::unique_ptr<Cartridge> m_cartridge;
        UserManager m_users;
        Database m_database{[this](std::function<void()> task) { post(std::move(task)); }};
    };
} // namespace metaverse
