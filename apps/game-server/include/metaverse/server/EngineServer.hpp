#pragma once

#include "metaverse/protocol/EnginePackets.hpp"
#include "metaverse/server/Cartridge.hpp"
#include "metaverse/server/Database.hpp"
#include "metaverse/server/User.hpp"
#include "metaverse/server/UserManager.hpp"
#include "metaverse/server/World.hpp"
#include "realtimenet/server/Server.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace metaverse
{
    namespace tickets
    {
        class Verifier;
    }

    // 엔진 서버. 로그인 API 서버(apps/login-api)가 서명한 입장권으로 로그인을 받아 세션을 시작하고, 닉네임이 정해지면
    // User를 만들어 입장시킴. 세션이 끝나면 User를 지움
    // 로그인하려면 run() 전에 setLogin()(서비스 이름, 입장권 공개 키)과 startDatabase()(서비스 DB)가 필요함
    // 게임 서버는 공용 계정 DB에 닿지 않음. 닉네임 같은 서비스별 정보는 서비스 DB(database/service.sql)에 있음
    // 게임 규칙은 끼운 Cartridge에 맡김. 콘텐츠는 이걸 상속하지 않고 Cartridge를 구현함. 핸들러와 훅은 모두
    // 네트워크 스레드에서 호출
    class EngineServer final : public realtimenet::Server
    {
    public:
        // 로그인한 계정
        struct LoggedInAccount
        {
            UserId userId = 0;
            AuthProvider provider = AuthProvider::Guest;
            std::string nickname;
        };

        // configPath는 엔진 설정 파일 경로. 비어 있으면 실행 파일 옆의 server-config.jsonc
        // cartridgeConfig는 카트리지 설정(cartridge-config.jsonc). 카트리지가 getCartridgeConfig()로 읽음
        // 카트리지의 onLoad()를 여기서 부름
        EngineServer(std::string configPath, std::unique_ptr<Cartridge> cartridge,
                     nlohmann::json cartridgeConfig = nlohmann::json::object());

        ~EngineServer() override;

        // 이 서버가 받는 입장권. service는 이 서비스의 이름(로그인 API 서버 설정의 services 중 하나),
        // publicKeys는 로그인 API 서버 서명 키의 공개 키들(base64url). 키를 바꾸는 동안에는 새 키와 옛 키를 함께 넣음
        // run() 전에 한 번 부름. 틀린 이름이나 키가 있으면 이유를 표준 오류로 출력하고 false
        bool setLogin(std::string service, const std::vector<std::string> &publicKeys);

        // 서비스 DB(이 서비스만 씀, database/service.sql). 로그인하려면 run() 전에 호출
        // 접속을 확인하고 DB 스레드를 시작함. 실패하면 이유를 표준 오류로 출력하고 false
        // 접속 문자열 예: postgresql://user:pass@host:5432/metaverse_service
        bool startDatabase(std::string connectionString)
        {
            return m_database.start(std::move(connectionString));
        }

        // 입장한(닉네임을 정한) 사용자에게서만 받는 패킷. Cartridge::onLoad()에서 등록함
        // handler(const std::shared_ptr<User>&, const T&)
        template <typename T, typename Handler> bool registerUserHandler(Handler handler)
        {
            static_assert(T::id >= firstContentPacketId, "content packet id must be firstContentPacketId or greater");

            return registerHandler<T>(
                [this, handler = std::move(handler)](const std::shared_ptr<realtimenet::Session> &session,
                                                     const T &packet) mutable {
                    if (std::shared_ptr<User> user = m_users.find(session->getId()))
                    {
                        handler(user, packet);
                    }
                });
        }

        // 3D 월드(위치 동기화)를 켬. Cartridge::onLoad()에서 한 번 부름. 부르지 않으면 월드 패킷을 받지 않음
        // 켜면 입장한 사용자는 모두 월드에 들어가고, 재접속하면 월드를 다시 받고, 나가면 월드에서 빠짐
        // 이미 켰거나 서버가 돌기 시작했으면 false
        bool enableWorld(WorldSettings settings);

        // 월드를 켜지 않았으면 nullptr. 네트워크 스레드에서만 씀
        World *getWorld()
        {
            return m_world.get();
        }

        const World *getWorld() const
        {
            return m_world.get();
        }

        // 카트리지 설정(JSON 객체). 엔진은 내용을 보지 않고 그대로 넘김. 게임 DB 접속 같은 콘텐츠 설정을 둠
        const nlohmann::json &getCartridgeConfig() const
        {
            return m_cartridgeConfig;
        }

        // 서비스 DB. 카트리지의 게임 데이터 테이블도 여기에 둠(엔진 테이블 players, used_tickets와 이름이 겹치지 않게)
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

        // 로그인 요청을 받아 둠. 이미 로그인했거나 처리 중이면 결과를 보내고 false
        bool beginLogin(const std::shared_ptr<realtimenet::Connection> &connection);

        void handleTicketLogin(const std::shared_ptr<realtimenet::Connection> &connection,
                               const c2s::TicketLogin &packet);

        // DB 작업이 끝난 뒤. result가 Ok가 아니면 실패를 알림
        // replaceExisting이면 같은 계정의 기존 세션을 끝내고 들어감
        void finishLogin(const std::shared_ptr<realtimenet::Connection> &connection, LoginResult result,
                         LoggedInAccount account, bool replaceExisting = false);

        void handleSetNickname(const std::shared_ptr<realtimenet::Session> &session, const c2s::SetNickname &packet);

        // 닉네임이 정해진 계정을 User로 만들어 입장시킴
        void enter(const std::shared_ptr<realtimenet::Session> &session, UserId userId, std::string nickname);

    private:
        std::string m_service;
        // 입장권 공개 키. setLogin() 전에는 비어 있음
        std::unique_ptr<tickets::Verifier> m_tickets;

        // 로그인한 세션 (입장 전 포함)
        struct Account
        {
            UserId userId = 0;
            bool entered = false;
            bool nicknamePending = false;
        };

        // 카트리지가 onLoad()에서 읽으므로 카트리지보다 먼저 만듦
        const nlohmann::json m_cartridgeConfig;
        // DB 작업과 핸들러가 카트리지를 쓰므로 다른 멤버보다 먼저 만들고 나중에 없앰
        const std::unique_ptr<Cartridge> m_cartridge;
        UserManager m_users;
        // enableWorld()로 켬. User를 잡고 있으므로 m_users보다 먼저 없앰
        std::unique_ptr<World> m_world;
        // onStart()부터 true. 그 뒤로는 enableWorld()를 받지 않음
        bool m_started = false;
        std::unordered_map<User::SessionId, Account> m_accounts;
        // 접속 중인 계정과 그 세션. 같은 계정으로 두 번 로그인하지 못하게 하고, 원하면 기존 세션을 끝낼 때 씀
        std::unordered_map<UserId, std::weak_ptr<realtimenet::Session>> m_onlineSessions;
        // DB를 기다리는 로그인. 결과가 올 때까지 연결을 붙잡아 둠
        std::unordered_set<std::shared_ptr<realtimenet::Connection>> m_pendingLogins;
        Database m_database{[this](std::function<void()> task) { post(std::move(task)); }};
    };
} // namespace metaverse
